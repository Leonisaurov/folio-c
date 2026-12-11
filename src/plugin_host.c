/* folio-plugin-host: isolated process for native C plugins.
 *
 * The main process sends one framed request over a socketpair, this process
 * applies its sandbox, loads the plugin, runs a single render or event, and
 * answers. It never touches GTK or the vault.
 *
 * Sandbox layers: cleared environment, closed descriptors, resource limits,
 * no_new_privs, and Landlock (filesystem read-only allowlist + network denial
 * unless the manifest grants it). Namespaces are not used because this
 * environment forbids unprivileged namespace creation. */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include <cairo.h>
#include <pango/pangocairo.h>
#include <glib.h>
#include <gmodule.h>
#include <json-c/json.h>

#include "folio/plugin.h"

/* UAPI bits added by kernel ABI v5/v7; older distro headers (e.g. Ubuntu
 * 24.04) may not define them. The values are stable kernel UAPI, and every
 * use below is gated on the runtime ABI version, so defining them here is
 * safe on old headers and old kernels alike. */
#ifndef LANDLOCK_ACCESS_FS_IOCTL_DEV
#define LANDLOCK_ACCESS_FS_IOCTL_DEV (1ULL << 15)
#endif
#ifndef LANDLOCK_ACCESS_FS_RESOLVE_UNIX
#define LANDLOCK_ACCESS_FS_RESOLVE_UNIX (1ULL << 16)
#endif

#define MAX_FRAME (64u * 1024u * 1024u)

static gboolean read_full(int fd, void *buffer, size_t length) {
  unsigned char *bytes = buffer;
  while (length > 0) {
    ssize_t got = read(fd, bytes, length);
    if (got <= 0) {
      return FALSE;
    }
    bytes += got;
    length -= (size_t)got;
  }
  return TRUE;
}

static gboolean write_full(int fd, const void *buffer, size_t length) {
  const unsigned char *bytes = buffer;
  while (length > 0) {
    ssize_t written = write(fd, bytes, length);
    if (written <= 0) {
      return FALSE;
    }
    bytes += written;
    length -= (size_t)written;
  }
  return TRUE;
}

static guint32 read_u32(const unsigned char *bytes) {
  return ((guint32)bytes[0] << 24) | ((guint32)bytes[1] << 16) |
         ((guint32)bytes[2] << 8) | (guint32)bytes[3];
}

static void write_u32(unsigned char *bytes, guint32 value) {
  bytes[0] = (unsigned char)(value >> 24);
  bytes[1] = (unsigned char)(value >> 16);
  bytes[2] = (unsigned char)(value >> 8);
  bytes[3] = (unsigned char)value;
}

/* Frame: [u32 json_len][u32 blob_len][json][blob]. */
static gboolean read_frame(int fd, char **json_out, unsigned char **blob_out,
                           gsize *blob_length_out) {
  unsigned char header[8];
  if (!read_full(fd, header, sizeof header)) {
    return FALSE;
  }
  guint32 json_length = read_u32(header);
  guint32 blob_length = read_u32(header + 4);
  if (json_length == 0 || json_length > MAX_FRAME || blob_length > MAX_FRAME) {
    return FALSE;
  }
  char *json = g_malloc(json_length + 1);
  if (!read_full(fd, json, json_length)) {
    g_free(json);
    return FALSE;
  }
  json[json_length] = '\0';
  unsigned char *blob = NULL;
  if (blob_length > 0) {
    blob = g_malloc(blob_length);
    if (!read_full(fd, blob, blob_length)) {
      g_free(json);
      g_free(blob);
      return FALSE;
    }
  }
  *json_out = json;
  if (blob_out != NULL) {
    *blob_out = blob;
  } else {
    g_free(blob);
  }
  if (blob_length_out != NULL) {
    *blob_length_out = blob_length;
  }
  return TRUE;
}

static gboolean write_frame(int fd, const char *json, const void *blob,
                            gsize blob_length) {
  gsize json_length = strlen(json);
  unsigned char header[8];
  write_u32(header, (guint32)json_length);
  write_u32(header + 4, (guint32)blob_length);
  return write_full(fd, header, sizeof header) &&
         write_full(fd, json, json_length) &&
         (blob_length == 0 || write_full(fd, blob, blob_length));
}

static const char *string_field(json_object *object, const char *field,
                                const char *fallback) {
  json_object *value = NULL;
  if (json_object_object_get_ex(object, field, &value) && value != NULL &&
      json_object_is_type(value, json_type_string)) {
    return json_object_get_string(value);
  }
  return fallback;
}

static double number_field(json_object *object, const char *field,
                           double fallback) {
  json_object *value = NULL;
  if (json_object_object_get_ex(object, field, &value) && value != NULL) {
    return json_object_get_double(value);
  }
  return fallback;
}

static gboolean bool_field(json_object *object, const char *field,
                           gboolean fallback) {
  json_object *value = NULL;
  if (json_object_object_get_ex(object, field, &value) && value != NULL) {
    return json_object_get_boolean(value) != 0;
  }
  return fallback;
}

/* ---------------------------------------------------------------- sandbox */

static void close_extra_fds(int keep) {
#ifdef SYS_close_range
  bool range_ok = true;
  if (keep > 3) {
    range_ok = syscall(SYS_close_range, 3, keep - 1, 0) == 0;
  }
  if (range_ok && syscall(SYS_close_range, keep + 1, ~0U, 0) == 0) {
    return;
  }
#endif
  struct rlimit limit;
  int maximum = 65536;
  if (getrlimit(RLIMIT_NOFILE, &limit) == 0 &&
      limit.rlim_cur != RLIM_INFINITY && limit.rlim_cur < (rlim_t)maximum) {
    maximum = (int)limit.rlim_cur;
  }
  for (int fd = 3; fd < maximum; fd++) {
    if (fd != keep) {
      close(fd);
    }
  }
}

static void apply_limits(void) {
  struct rlimit value;
#if defined(__SANITIZE_ADDRESS__)
  /* An ASan build cannot live under a 256 MB address-space cap: its shadow
   * reservation alone exceeds it and the allocator dies with ENOMEM. The
   * cap is a production sandbox layer; sanitizer builds keep the other
   * limits (and are never shipped). */
#else
  value.rlim_cur = value.rlim_max = 256u * 1024u * 1024u;
  setrlimit(RLIMIT_AS, &value);
#endif
  /* Backstop only: the worker is persistent, so a 2 s CPU limit would kill
   * healthy plugins after a long session. The per-request budget is measured
   * and enforced by the parent (isolate.c). */
  value.rlim_cur = value.rlim_max = 3600;
  setrlimit(RLIMIT_CPU, &value);
  value.rlim_cur = value.rlim_max = 32;
  setrlimit(RLIMIT_NOFILE, &value);
  value.rlim_cur = value.rlim_max = 16;
  setrlimit(RLIMIT_NPROC, &value);
  value.rlim_cur = value.rlim_max = 8u * 1024u * 1024u;
  setrlimit(RLIMIT_FSIZE, &value);
  value.rlim_cur = value.rlim_max = 0;
  setrlimit(RLIMIT_CORE, &value);
}

/* No hereda manejadores, máscaras de señal ni un volcado depurable del padre. */
static void harden_process(void) {
  for (int sig = 1; sig < NSIG; sig++) {
    signal(sig, SIG_DFL);
  }
  sigset_t empty;
  sigemptyset(&empty);
  sigprocmask(SIG_SETMASK, &empty, NULL);
  prctl(PR_SET_DUMPABLE, 0);
  umask(0077);
}

/* Vacía el conjunto de capacidades aunque el proceso corra como UID 0. Si ya
 * es un usuario sin privilegios, las llamadas fallan sin efecto. */
static void drop_capabilities(void) {
  struct __user_cap_header_struct header;
  struct __user_cap_data_struct data[2];
  memset(&header, 0, sizeof header);
  memset(data, 0, sizeof data);
  header.version = _LINUX_CAPABILITY_VERSION_3;
  header.pid = 0;
  syscall(SYS_capset, &header, data);
  for (int cap = 0; cap < 64; cap++) {
    prctl(PR_CAPBSET_DROP, cap, 0, 0, 0);
  }
}

#if defined(__linux__) && defined(__x86_64__)
#define FOLIO_SECCOMP_SUPPORTED 1

typedef struct {
  int nr;
  int error;
} SeccompRule;

#define DENY(syscall_name) \
  { __NR_##syscall_name, EPERM }

/* Llamadas que un plugin no necesita y que permiten escapar del aislamiento,
 * manipular a otros procesos, cargar código privilegiado o abrir canales que
 * Landlock no cubre (señales, sockets abstractos, io_uring). */
static const SeccompRule deny_rules[] = {
    DENY(ptrace),          DENY(process_vm_readv), DENY(process_vm_writev),
    DENY(kcmp),            DENY(bpf),              DENY(perf_event_open),
    DENY(userfaultfd),     DENY(keyctl),           DENY(add_key),
    DENY(request_key),     DENY(mount),            DENY(umount2),
    DENY(pivot_root),      DENY(chroot),           DENY(setns),
    DENY(unshare),         DENY(open_tree),        DENY(move_mount),
    DENY(fsopen),          DENY(fspick),           DENY(fsconfig),
    DENY(mount_setattr),   DENY(io_uring_setup),   DENY(io_uring_enter),
    DENY(io_uring_register), DENY(init_module),    DENY(finit_module),
    DENY(delete_module),   DENY(reboot),           DENY(kexec_load),
    DENY(swapon),          DENY(swapoff),          DENY(acct),
    DENY(quotactl),        DENY(settimeofday),     DENY(clock_settime),
    DENY(adjtimex),        DENY(clock_adjtime),    DENY(sethostname),
    DENY(setdomainname),   DENY(execve),           DENY(execveat),
    DENY(kill),            DENY(tkill),            DENY(tgkill),
    DENY(rt_sigqueueinfo), DENY(rt_tgsigqueueinfo), DENY(pidfd_open),
    DENY(pidfd_send_signal), DENY(pidfd_getfd),    DENY(process_madvise),
    DENY(process_mrelease), DENY(setsid),          DENY(setpgid),
    DENY(open_by_handle_at), DENY(fanotify_init),  DENY(lookup_dcookie),
    DENY(syslog),          DENY(vhangup),
};

static int append_rule(struct sock_filter *filter, int index, int nr,
                       int error) {
  filter[index++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
                                                 (guint32)nr, 0, 1);
  filter[index++] = (struct sock_filter)BPF_STMT(
      BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ((guint32)error & SECCOMP_RET_DATA));
  return index;
}

/* Filtro seccomp en modo denegación por lista negra. Sin permiso de red se
 * deniega además socket() por completo: Landlock solo cubre TCP, así que es
 * la forma de cerrar UDP y los sockets Unix. */
static const char *apply_seccomp(gboolean network) {
  int rules = (int)G_N_ELEMENTS(deny_rules) + (network ? 0 : 1);
  int total = 4 + rules * 2 + 1;
  struct sock_filter *filter = g_new0(struct sock_filter, (gsize)total);
  int index = 0;
  filter[index++] = (struct sock_filter)BPF_STMT(
      BPF_LD | BPF_W | BPF_ABS, (guint32)offsetof(struct seccomp_data, arch));
  filter[index++] = (struct sock_filter)BPF_JUMP(
      BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0);
  filter[index++] = (struct sock_filter)BPF_STMT(
      BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
  filter[index++] = (struct sock_filter)BPF_STMT(
      BPF_LD | BPF_W | BPF_ABS, (guint32)offsetof(struct seccomp_data, nr));
  for (size_t i = 0; i < G_N_ELEMENTS(deny_rules); i++) {
    index = append_rule(filter, index, deny_rules[i].nr,
                        deny_rules[i].error);
  }
  if (!network) {
    index = append_rule(filter, index, __NR_socket, EACCES);
  }
  filter[index++] =
      (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
  struct sock_fprog program = {.len = (unsigned short)index, .filter = filter};
  gboolean ok = prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
  g_free(filter);
  return ok ? (network ? "seccomp" : "seccomp-sin-red") : NULL;
}
#else
static const char *apply_seccomp(gboolean network) {
  (void)network;
  return NULL;
}
#endif

static void clear_environment(const char *cache_home) {
  clearenv();
  setenv("PATH", "/usr/bin:/bin", 1);
  setenv("HOME", "/nonexistent", 1);
  setenv("XDG_RUNTIME_DIR", "/nonexistent", 1);
  setenv("XDG_CONFIG_HOME", "/nonexistent", 1);
  setenv("XDG_CACHE_HOME", cache_home != NULL ? cache_home : "/nonexistent", 1);
  setenv("LANG", "C.UTF-8", 1);
  setenv("TZ", "UTC", 1);
}

static bool add_path_rule(int ruleset, const char *path, __u64 access) {
  int fd = open(path, O_PATH | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  struct landlock_path_beneath_attr rule = {
      .allowed_access = access,
      .parent_fd = fd,
  };
  bool ok = syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH,
                    &rule, 0) == 0;
  close(fd);
  return ok;
}

static __u64 supported_fs_access(__u64 wanted, int abi) {
  __u64 mask = wanted;
  if (abi < 2) {
    mask &= ~LANDLOCK_ACCESS_FS_REFER;
  }
  if (abi < 3) {
    mask &= ~LANDLOCK_ACCESS_FS_TRUNCATE;
  }
  if (abi < 5) {
    mask &= ~LANDLOCK_ACCESS_FS_IOCTL_DEV;
  }
  if (abi < 7) {
    mask &= ~(LANDLOCK_ACCESS_FS_RESOLVE_UNIX);
  }
  return mask;
}

/* Returns a short description of the applied layers (static storage). */
static const char *apply_landlock(const char *plugin_dir, gboolean network,
                                  const char *font_cache) {
  int abi = (int)syscall(SYS_landlock_create_ruleset, NULL, 0,
                        LANDLOCK_CREATE_RULESET_VERSION);
  if (abi < 1) {
    return NULL;
  }
  __u64 all_fs =
      LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE |
      LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR |
      LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
      LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |
      LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |
      LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
      LANDLOCK_ACCESS_FS_MAKE_SYM | LANDLOCK_ACCESS_FS_REFER |
      LANDLOCK_ACCESS_FS_TRUNCATE;
  if (abi >= 5) {
    all_fs |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
  }
  if (abi >= 7) {
    all_fs |= LANDLOCK_ACCESS_FS_RESOLVE_UNIX;
  }
  struct landlock_ruleset_attr ruleset_attr;
  memset(&ruleset_attr, 0, sizeof ruleset_attr);
  ruleset_attr.handled_access_fs = supported_fs_access(all_fs, abi);
  if (abi >= 4 && !network) {
    ruleset_attr.handled_access_net =
        LANDLOCK_ACCESS_NET_BIND_TCP | LANDLOCK_ACCESS_NET_CONNECT_TCP;
  }
  int ruleset = (int)syscall(SYS_landlock_create_ruleset, &ruleset_attr,
                            sizeof ruleset_attr, 0);
  if (ruleset < 0) {
    return NULL;
  }
  __u64 read_exec = LANDLOCK_ACCESS_FS_READ_FILE |
                    LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_EXECUTE;
  const char *libraries[] = {"/usr", "/lib", "/lib64", "/bin", "/sbin"};
  for (size_t i = 0; i < G_N_ELEMENTS(libraries); i++) {
    add_path_rule(ruleset, libraries[i], read_exec);
  }
  add_path_rule(ruleset, "/etc/ld.so.cache", LANDLOCK_ACCESS_FS_READ_FILE);
  /* Only the host's own descriptors: the plugin entry is dlopen'ed from a
   * memfd through /proc/self/fd so the verified bytes cannot be swapped. */
  add_path_rule(ruleset, "/proc/self/fd", LANDLOCK_ACCESS_FS_READ_FILE);
  add_path_rule(ruleset, "/etc/fonts", LANDLOCK_ACCESS_FS_READ_FILE |
                                           LANDLOCK_ACCESS_FS_READ_DIR);
  /* System font cache: without it fontconfig rescans every font under
   * Landlock (measured: ~5 s vs ~0.3 s for the first text paint). */
  add_path_rule(ruleset, "/var/cache/fontconfig",
                LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR);
  /* Read-only font cache: scanning every font under Landlock takes seconds. */
  if (font_cache != NULL) {
    add_path_rule(ruleset, font_cache,
                  LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR);
  }
  add_path_rule(ruleset, plugin_dir, read_exec);
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
      syscall(SYS_landlock_restrict_self, ruleset, 0) != 0) {
    close(ruleset);
    return NULL;
  }
  close(ruleset);
  return abi >= 4 && !network ? "landlock+red" : "landlock";
}

/* ---------------------------------------------------------------- plugin */

typedef union {
  gpointer object;
  FolioPluginDescriptor *(*descriptor)(void);
  size_t (*block_count)(void);
  FolioPluginBlockType *(*block_at)(size_t);
} EntrySymbol;

static FolioPluginBlockType *find_block(void *module, const char *type) {
  EntrySymbol symbol = {0};
  symbol.object = dlsym(module, "folio_plugin_block_count");
  if (symbol.object == NULL ||
      symbol.block_count == NULL) {
    return NULL;
  }
  size_t count = symbol.block_count();
  for (size_t i = 0; i < count; i++) {
    EntrySymbol at = {0};
    at.object = dlsym(module, "folio_plugin_block_at");
    if (at.object == NULL ||
        at.block_at == NULL) {
      return NULL;
    }
    FolioPluginBlockType *vt = at.block_at(i);
    if (vt != NULL && vt->block_type != NULL &&
        strcmp(vt->block_type, type) == 0) {
      return vt;
    }
  }
  return NULL;
}

static json_object *parse_request(const char *request_text) {
  if (request_text == NULL) {
    return NULL;
  }
  json_object *request = json_tokener_parse(request_text);
  return request != NULL && json_object_is_type(request, json_type_object)
             ? request
             : NULL;
}

/* Theme snapshot from the IPC request (sent only by newer hosts). Returns
 * false when absent/malformed; the caller then passes theme=NULL. */
static bool parse_theme(json_object *request, FolioPluginTheme *out) {
  json_object *theme = NULL;
  if (!json_object_object_get_ex(request, "theme", &theme) || theme == NULL ||
      !json_object_is_type(theme, json_type_object)) {
    return false;
  }
  memset(out, 0, sizeof(*out));
  struct {
    const char *name;
    float *rgb;
  } fields[] = {{"paper", out->paper},
                {"window_bg", out->window_bg},
                {"text", out->text},
                {"text_secondary", out->text_secondary},
                {"accent", out->accent},
                {"border", out->border}};
  for (guint i = 0; i < G_N_ELEMENTS(fields); i++) {
    json_object *rgb = NULL;
    if (!json_object_object_get_ex(theme, fields[i].name, &rgb) ||
        rgb == NULL || !json_object_is_type(rgb, json_type_array) ||
        json_object_array_length(rgb) < 3) {
      return false;
    }
    for (int c = 0; c < 3; c++) {
      fields[i].rgb[c] = (float)CLAMP(
          json_object_get_double(json_object_array_get_idx(rgb, (size_t)c)),
          0.0, 1.0);
    }
  }
  out->dark = number_field(theme, "dark", 0) != 0 ? 1 : 0;
  out->scale = (float)number_field(theme, "scale", 1.0);
  return true;
}

static void handle_request(json_object *request, int socket, void *module,
                           const char *sandbox) {
  const char *command = string_field(request, "command", "");
  const char *block_type = string_field(request, "block_type", "");
  const char *block_id = string_field(request, "block_id", "");
  const char *state = string_field(request, "state", "{}");
  char *event_text = NULL;
  json_object *event_value = NULL;
  if (json_object_object_get_ex(request, "event", &event_value) &&
      event_value != NULL) {
    event_text =
        g_strdup(json_object_is_type(event_value, json_type_string)
                     ? json_object_get_string(event_value)
                     : json_object_to_json_string_ext(
                           event_value, JSON_C_TO_STRING_PLAIN));
  } else {
    event_text = g_strdup("{}");
  }
  const char *event = event_text;
  double width = number_field(request, "width", 320);
  double height = number_field(request, "height", 160);

  json_object *response = json_object_new_object();
  json_object_object_add(response, "sandbox",
                         json_object_new_string(sandbox));
  if (strcmp(command, "check") == 0) {
    json_object_object_add(response, "ok", json_object_new_boolean(1));
    const char *json = json_object_to_json_string(response);
    write_frame(socket, json, NULL, 0);
    json_object_put(response);
    g_free(event_text);
    return;
  }
  FolioPluginBlockType *vt = find_block(module, block_type);
  if (vt == NULL) {
    json_object_object_add(response, "ok", json_object_new_boolean(0));
    json_object_object_add(response, "error",
                           json_object_new_string("bloque no encontrado"));
  } else if (strcmp(command, "render") == 0 && vt->render != NULL) {
    cairo_surface_t *surface = cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32, (int)width, (int)height);
    cairo_t *cr = cairo_create(surface);
    /* Transparent base: plugins that do not paint a background inherit the
     * card/theme behind the block instead of a fixed light fill. */
    FolioPluginBlock info = {FOLIO_PLUGIN_ABI_VERSION, block_id, "",
                             block_type, state, width, height};
    info.abi_version = vt->abi_version;
    FolioPluginTheme theme = {0};
    info.theme =
        (vt->abi_version >= 2 && parse_theme(request, &theme)) ? &theme : NULL;
    char *plugin_error = NULL;
    gboolean ok = vt->render(&info, cr, width, height, &plugin_error);
    cairo_surface_flush(surface);
    json_object_object_add(response, "ok", json_object_new_boolean(ok));
    json_object_object_add(response, "width", json_object_new_int((int)width));
    json_object_object_add(response, "height",
                           json_object_new_int((int)height));
    if (!ok) {
      json_object_object_add(
          response, "error",
          json_object_new_string(plugin_error == NULL ? "render falló"
                                                      : plugin_error));
    }
    if (plugin_error != NULL) {
      folio_plugin_error_free(plugin_error);
    }
    unsigned char *data = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    gsize row = (gsize)width * 4;
    unsigned char *packed = g_malloc(row * (gsize)height);
    for (int line = 0; line < (int)height; line++) {
      memcpy(packed + (gsize)line * row, data + (gsize)line * stride, row);
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    const char *json = json_object_to_json_string(response);
    write_frame(socket, json, packed, row * (gsize)height);
    g_free(packed);
    json_object_put(response);
    g_free(event_text);
    return;
  } else if (strcmp(command, "event") == 0 && vt->handle_event != NULL) {
    FolioPluginBlock info = {FOLIO_PLUGIN_ABI_VERSION, block_id, "",
                             block_type, state, 0, 0};
    info.abi_version = vt->abi_version;
    FolioPluginTheme theme = {0};
    info.theme =
        (vt->abi_version >= 2 && parse_theme(request, &theme)) ? &theme : NULL;
    char *plugin_error = NULL;
    char *new_state = vt->handle_event(&info, event, &plugin_error);
    json_object_object_add(response, "ok", json_object_new_boolean(1));
    if (new_state != NULL) {
      json_object_object_add(response, "state",
                             json_object_new_string(new_state));
      g_free(new_state);
    }
    if (plugin_error != NULL) {
      json_object_object_add(response, "error",
                             json_object_new_string(plugin_error));
      folio_plugin_error_free(plugin_error);
    }
  } else {
    json_object_object_add(response, "ok", json_object_new_boolean(0));
    json_object_object_add(
        response, "error",
        json_object_new_string(strcmp(command, "event") == 0
                                   ? "el bloque no admite eventos"
                                   : "el bloque no implementa render"));
  }
  const char *json = json_object_to_json_string(response);
  write_frame(socket, json, NULL, 0);
  json_object_put(response);
  g_free(event_text);
}

int main(int argc, char **argv) {
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  if (getppid() == 1) {
    return 1;
  }
  harden_process();
  int socket = argc > 1 ? atoi(argv[1]) : 3;
  char *request_text = NULL;
  unsigned char *entry_blob = NULL;
  gsize entry_length = 0;
  if (!read_frame(socket, &request_text, &entry_blob, &entry_length)) {
    return 1;
  }
  json_object *request = parse_request(request_text);
  if (request == NULL) {
    g_free(request_text);
    return 1;
  }
  char *dir = g_strdup(string_field(request, "dir", ""));
  char *entry = g_strdup(string_field(request, "entry", ""));
  char *command = g_strdup(string_field(request, "command", ""));
  json_object *permissions = NULL;
  json_object_object_get_ex(request, "permissions", &permissions);
  gboolean network =
      permissions != NULL && bool_field(permissions, "network", FALSE);
  json_object_put(request);

  char *cache_home = g_strdup(g_get_user_cache_dir());
  char *font_cache = g_build_filename(cache_home, "fontconfig", NULL);

  /* Warm the font stack while the normal environment is still available:
   * fontconfig's first scan under Landlock (no cache writes) takes seconds
   * and would dominate every plugin call. A load check does not render, so
   * it skips the warm-up and stays fast. */
  if (strcmp(command, "render") == 0) {
    cairo_surface_t *warm_surface =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
    cairo_t *warm_cr = cairo_create(warm_surface);
    PangoLayout *warm_layout = pango_cairo_create_layout(warm_cr);
    pango_layout_set_text(warm_layout, "x", -1);
    int warm_width = 0;
    int warm_height = 0;
    pango_layout_get_pixel_size(warm_layout, &warm_width, &warm_height);
    g_object_unref(warm_layout);
    /* Plugins commonly draw with the toy API too: force the same faces so
     * their first lookup does not scan every font under Landlock. */
    cairo_select_font_face(warm_cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(warm_cr, 12);
    cairo_show_text(warm_cr, "x");
    cairo_select_font_face(warm_cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(warm_cr, 12);
    cairo_show_text(warm_cr, "x");
    cairo_destroy(warm_cr);
    cairo_surface_destroy(warm_surface);
  }

  close_extra_fds(socket);
  apply_limits();
  clear_environment(cache_home);
  if (chdir("/") != 0) {
    return 1;
  }
  /* After closing inherited descriptors (so the memfd survives) and before
   * Landlock: load exactly the bytes the parent verified, never a path that
   * could be swapped after the signature check. */
  char *entry_path = NULL;
  int entry_fd = -1;
  if (entry_blob != NULL && entry_length > 0) {
    entry_fd = memfd_create("folio-plugin", MFD_CLOEXEC);
    if (entry_fd >= 0 && write_full(entry_fd, entry_blob, entry_length)) {
      entry_path = g_strdup_printf("/proc/self/fd/%d", entry_fd);
    }
  }
  g_free(entry_blob);
  entry_blob = NULL;
  if (entry_path == NULL) {
    entry_path = g_build_filename(dir, entry, NULL);
  }
  const char *landlock = apply_landlock(dir, network, font_cache);
  drop_capabilities();
  const char *seccomp = landlock != NULL ? apply_seccomp(network) : NULL;
  if (landlock == NULL || seccomp == NULL) {
    json_object *response = json_object_new_object();
    json_object_object_add(response, "ok", json_object_new_boolean(0));
    json_object_object_add(
        response, "error",
        json_object_new_string(landlock == NULL
                                   ? "sandbox no disponible: Landlock"
                                   : "sandbox no disponible: seccomp"));
    write_frame(socket, json_object_to_json_string(response), NULL, 0);
    json_object_put(response);
    g_free(dir);
    g_free(entry);
    g_free(command);
    g_free(cache_home);
    g_free(font_cache);
    g_free(entry_path);
    g_free(request_text);
    return 1;
  }
  char sandbox[96];
  g_strlcpy(sandbox, landlock, sizeof sandbox);
  g_strlcat(sandbox, "+", sizeof sandbox);
  g_strlcat(sandbox, seccomp, sizeof sandbox);
  void *module = dlopen(entry_path, RTLD_NOW | RTLD_LOCAL);
  g_free(entry_path);
  if (entry_fd >= 0) {
    /* The mapping is complete; the plugin must not inherit the memfd. */
    close(entry_fd);
    entry_fd = -1;
  }
  if (module == NULL) {
    json_object *response = json_object_new_object();
    json_object_object_add(response, "sandbox",
                           json_object_new_string(sandbox));
    json_object_object_add(response, "ok", json_object_new_boolean(0));
    json_object_object_add(response, "error",
                           json_object_new_string(dlerror()));
    write_frame(socket, json_object_to_json_string(response), NULL, 0);
    json_object_put(response);
    g_free(dir);
    g_free(entry);
    g_free(command);
    g_free(cache_home);
    g_free(font_cache);
    g_free(request_text);
    if (entry_fd >= 0) {
      close(entry_fd);
    }
    return 1;
  }
  g_free(dir);
  g_free(entry);
  g_free(command);
  g_free(cache_home);
  g_free(font_cache);

  /* Serve requests until the main process closes the socket. The module and
   * the sandbox live for the whole worker lifetime. */
  for (;;) {
    request = parse_request(request_text);
    if (request != NULL) {
      handle_request(request, socket, module, sandbox);
      json_object_put(request);
    }
    g_free(request_text);
    request_text = NULL;
    if (!read_frame(socket, &request_text, NULL, NULL)) {
      break;
    }
  }
  dlclose(module);
  if (entry_fd >= 0) {
    close(entry_fd);
  }
  return 0;
}
