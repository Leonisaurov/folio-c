#include "atomic.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <glib/gstdio.h>

#include "core/id.h"

static bool write_all(int fd, const void *data, gsize length, GError **error) {
  const char *cursor = data;
  gsize remaining = length;
  while (remaining > 0) {
    ssize_t written = write(fd, cursor, remaining);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                  "write: %s", g_strerror(errno));
      return false;
    }
    cursor += written;
    remaining -= (gsize)written;
  }
  return true;
}

bool f_fsync_dir(const char *dir, GError **error) {
  int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "open %s: %s", dir, g_strerror(errno));
    return false;
  }
  int rc = fsync(fd);
  int saved = errno;
  close(fd);
  if (rc != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved),
                "fsync %s: %s", dir, g_strerror(saved));
    return false;
  }
  return true;
}

bool f_ensure_dir(const char *path, GError **error) {
  if (g_mkdir_with_parents(path, 0755) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "mkdir %s: %s", path, g_strerror(errno));
    return false;
  }
  return true;
}

bool f_atomic_write(const char *path, const void *data, gsize length,
                    GError **error) {
  char *dir = g_path_get_dirname(path);
  if (!f_ensure_dir(dir, error)) {
    g_free(dir);
    return false;
  }
  char *suffix = f_id_new();
  char *tmp = g_strdup_printf("%s/.tmp-%s", dir, suffix);
  g_free(suffix);
  int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  if (fd < 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "open %s: %s", tmp, g_strerror(errno));
    g_free(tmp);
    g_free(dir);
    return false;
  }
  bool ok = write_all(fd, data, length, error);
  if (ok && fsync(fd) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "fsync %s: %s", tmp, g_strerror(errno));
    ok = false;
  }
  int saved = errno;
  close(fd);
  errno = saved;
  if (ok && rename(tmp, path) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "rename %s -> %s: %s", tmp, path, g_strerror(errno));
    ok = false;
  }
  if (!ok) {
    unlink(tmp);
  } else {
    ok = f_fsync_dir(dir, error);
  }
  g_free(tmp);
  g_free(dir);
  return ok;
}

bool f_atomic_write_string(const char *path, const char *text, GError **error) {
  return f_atomic_write(path, text, strlen(text), error);
}

bool f_copy_atomic(const char *from, const char *to, GError **error) {
  char *bytes = NULL;
  gsize length = 0;
  if (!g_file_get_contents(from, &bytes, &length, error)) {
    return false;
  }
  bool ok = f_atomic_write(to, bytes, length, error);
  g_free(bytes);
  return ok;
}

bool f_link_or_copy(const char *from, const char *to, GError **error) {
  if (g_file_test(to, G_FILE_TEST_EXISTS)) {
    return true;
  }
  char *dir = g_path_get_dirname(to);
  bool ok = f_ensure_dir(dir, error);
  g_free(dir);
  if (!ok) {
    return false;
  }
  if (link(from, to) == 0) {
    return true;
  }
  return f_copy_atomic(from, to, error);
}

char *f_read_file(const char *path, gsize *length, GError **error) {
  char *contents = NULL;
  gsize size = 0;
  if (!g_file_get_contents(path, &contents, &size, error)) {
    return NULL;
  }
  if (length != NULL) {
    *length = size;
  }
  return contents;
}

bool f_path_exists(const char *path) {
  return path != NULL && g_file_test(path, G_FILE_TEST_EXISTS);
}

bool f_remove_tree(const char *path, GError **error) {
  if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
    return true;
  }
  if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
    if (g_unlink(path) != 0) {
      g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                  "unlink %s: %s", path, g_strerror(errno));
      return false;
    }
    return true;
  }
  GDir *dir = g_dir_open(path, 0, error);
  if (dir == NULL) {
    return false;
  }
  const char *name = NULL;
  bool ok = true;
  while (ok && (name = g_dir_read_name(dir)) != NULL) {
    char *child = g_build_filename(path, name, NULL);
    ok = f_remove_tree(child, error);
    g_free(child);
  }
  g_dir_close(dir);
  if (ok && g_rmdir(path) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "rmdir %s: %s", path, g_strerror(errno));
    ok = false;
  }
  return ok;
}
