project('folio', 'c',
  version: '1.0.0-c1',
  license: 'GPL-3.0-or-later',
  default_options: [
    'c_std=c11',
    'warning_level=3',
    'werror=false',
    'buildtype=debugoptimized',
    'b_lto=false',
  ],
)

cc = meson.get_compiler('c')

add_project_arguments(
  '-D_GNU_SOURCE',
  '-DJSON_C_STRICT_STRDUP',
  language: 'c',
)

# Advertencias rigurosas: se mantienen en todas las compilaciones.
warning_args = [
  '-Wall', '-Wextra', '-Wpedantic', '-Wshadow', '-Wformat=2',
  '-Wstrict-prototypes', '-Wmissing-prototypes', '-Wmissing-declarations',
  '-Wno-unused-parameter', '-Wno-missing-field-initializers',
]
if cc.has_argument('-Wcast-qual')
  warning_args += ['-Wcast-qual']
endif
add_project_arguments(warning_args, language: 'c')

if get_option('sanitizers')
  sanitizer_args = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-g']
  add_project_arguments(sanitizer_args, language: 'c')
  add_project_link_arguments(sanitizer_args, language: 'c')
endif

glib_dep = dependency('glib-2.0', version: '>=2.72')
gobject_dep = dependency('gobject-2.0')
json_dep = dependency('json-c')
sqlite_dep = dependency('sqlite3')
sodium_dep = dependency('libsodium')
thread_dep = dependency('threads')
gmodule_dep = dependency('gmodule-2.0')
lua_dep = dependency('lua', required: false)
argon2_dep = dependency('libargon2')
m_dep = cc.find_library('m', required: false)
dl_dep = cc.find_library('dl', required: false)

# Dependencias de interfaz (solo para el binario de la app).
gtk_dep = dependency('gtk4', version: '>=4.14')
adw_dep = dependency('libadwaita-1', version: '>=1.4')
gdkpixbuf_dep = dependency('gdk-pixbuf-2.0')
pangocairo_dep = dependency('pangocairo')
cairo_dep = dependency('cairo')
x11_dep = dependency('x11')
webkit_dep = dependency('webkitgtk-6.0', required: get_option('web').enabled())

subdir('src')

install_data(
  'assets/io.github.leonisauro.FolioC.desktop',
  install_dir: get_option('datadir') / 'applications',
)
install_data(
  'assets/io.github.leonisauro.FolioC.svg',
  install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps',
)
install_man('docs/folio.1')
subdir('tests')
subdir('plugins')
