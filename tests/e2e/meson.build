web_soak = executable('web_soak', 'web_soak.c',
  dependencies: [folio_ui_dep, gtk_dep],
)
canvas_ops = executable('canvas_ops', 'canvas_ops.c',
  dependencies: [folio_ui_dep, gtk_dep],
)
clipboard_image = executable('clipboard_image', 'clipboard_image.c',
  dependencies: [gtk_dep],
)

test('e2e_ui', find_program('run.sh'), timeout: 300, is_parallel: false,
  depends: [folio_app, web_soak, canvas_ops, clipboard_image],
  env: [
    'FOLIO_BIN=' + meson.project_build_root() / 'src' / 'folio',
    'FOLIO_WEB_SOAK_BIN=' + meson.current_build_dir() / 'web_soak',
    'FOLIO_CANVAS_OPS_BIN=' + meson.current_build_dir() / 'canvas_ops',
    'FOLIO_E2E_CLIPBOARD_BIN=' + meson.current_build_dir() / 'clipboard_image',
  ],
)

test('e2e_mime_clipboard', find_program('run.sh'), timeout: 180,
  is_parallel: false,
  depends: [folio_app, web_soak, canvas_ops, clipboard_image],
  env: [
    'FOLIO_BIN=' + meson.project_build_root() / 'src' / 'folio',
    'FOLIO_WEB_SOAK_BIN=' + meson.current_build_dir() / 'web_soak',
    'FOLIO_CANVAS_OPS_BIN=' + meson.current_build_dir() / 'canvas_ops',
    'FOLIO_E2E_CLIPBOARD_BIN=' + meson.current_build_dir() / 'clipboard_image',
    'FOLIO_E2E_CLIPBOARD_MODE=mime',
    'FOLIO_E2E_MIME_ONLY=1',
  ],
)
