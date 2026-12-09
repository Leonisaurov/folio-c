web_soak = executable('web_soak', 'web_soak.c',
  dependencies: [folio_ui_dep, gtk_dep],
)
canvas_ops = executable('canvas_ops', 'canvas_ops.c',
  dependencies: [folio_ui_dep, gtk_dep],
)

test('e2e_ui', find_program('run.sh'), timeout: 300,
  env: [
    'FOLIO_BIN=' + meson.project_build_root() / 'src' / 'folio',
    'FOLIO_WEB_SOAK_BIN=' + meson.current_build_dir() / 'web_soak',
    'FOLIO_CANVAS_OPS_BIN=' + meson.current_build_dir() / 'canvas_ops',
  ],
)
