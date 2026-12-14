folio_inc = include_directories('../include', '../src')

wasm3_inc = include_directories('../third_party/wasm3/source')
wasm3_lib = static_library('wasm3',
  files(
    '../third_party/wasm3/source/m3_bind.c',
    '../third_party/wasm3/source/m3_code.c',
    '../third_party/wasm3/source/m3_compile.c',
    '../third_party/wasm3/source/m3_core.c',
    '../third_party/wasm3/source/m3_deterministic.c',
    '../third_party/wasm3/source/m3_env.c',
    '../third_party/wasm3/source/m3_exec.c',
    '../third_party/wasm3/source/m3_function.c',
    '../third_party/wasm3/source/m3_info.c',
    '../third_party/wasm3/source/m3_module.c',
    '../third_party/wasm3/source/m3_parse.c',
    '../third_party/wasm3/source/m3_snapshot.c',
    '../third_party/wasm3/source/m3_validate.c',
    '../third_party/wasm3/source/m3_xxh64.c',
  ),
  include_directories: wasm3_inc,
)
wasm3_dep = declare_dependency(link_with: wasm3_lib,
  include_directories: wasm3_inc)

core_deps = [
  glib_dep, gobject_dep, json_dep, sqlite_dep, sodium_dep, thread_dep,
  cairo_dep, pangocairo_dep, gmodule_dep, argon2_dep, m_dep, dl_dep,
  wasm3_dep,
]
core_args = ['-DFOLIO_HAVE_WASM']
if lua_dep.found()
  core_deps += lua_dep
  core_args += '-DFOLIO_HAVE_LUA'
endif

core_sources = files(
  'core/str.c',
  'core/time.c',
  'core/id.c',
  'core/ordering.c',
  'core/toml.c',
  'core/model.c',
  'core/blake3.c',
  'core/import.c',
  'diagnostics/diagnostics.c',
  'layout/layout.c',
  'layout/container_layout.c',
  'layout/composition.c',
  'layout/text_composition.c',
  'store/atomic.c',
  'store/assets.c',
  'store/backup.c',
  'store/bip39.c',
  'store/crypto.c',
  'store/doctor.c',
  'store/watcher.c',
  'store/vault.c',
  'store/index.c',
  'store/repository.c',
  'plugins/isolate.c',
  'plugins/plugin.c',
  'plugins/wasm_host.c',
  'settings/settings.c',
  'render/theme.c',
  'render/text.c',
)

folio_core = static_library('folio-core', core_sources,
  include_directories: folio_inc,
  c_args: core_args,
  dependencies: core_deps,
)

folio_core_dep = declare_dependency(
  link_with: folio_core,
  include_directories: folio_inc,
  compile_args: core_args,
  dependencies: core_deps,
)

ui_sources = files(
  'render/image.c',
  'ui/editor.c',
  'ui/canvas.c',
  'ui/drawing_editor.c',
  'ui/table_editor.c',
  'ui/export.c',
  'ui/window.c',
  'ui/app.c',
)

ui_deps = [folio_core_dep, gtk_dep, adw_dep, gdkpixbuf_dep, pangocairo_dep, cairo_dep]
ui_args = []
if get_option('web').allowed() and webkit_dep.found()
  # Headers at compile time only: libwebkitgtk is dlopen'ed lazily at first
  # web view (see canvas.c), so it must not become a DT_NEEDED dependency.
  ui_deps += webkit_dep.partial_dependency(compile_args: true, includes: true)
  ui_args += '-DFOLIO_HAVE_WEB'
endif

folio_ui = static_library('folio-ui', ui_sources,
  include_directories: folio_inc,
  c_args: ui_args,
  dependencies: ui_deps,
)

folio_ui_dep = declare_dependency(
  link_with: [folio_ui, folio_core],
  include_directories: folio_inc,
  compile_args: ui_args,
  dependencies: ui_deps,
)

folio_app = executable('folio', 'main.c',
  dependencies: [folio_ui_dep],
  install: true,
)

# Out-of-process plugin runner: no GTK and no vault access.
executable('folio-plugin-host', 'plugin_host.c',
  include_directories: folio_inc,
  dependencies: [glib_dep, gmodule_dep, json_dep, cairo_dep, pangocairo_dep,
                 dl_dep],
  install: true,
)
