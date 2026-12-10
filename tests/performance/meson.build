if get_option('tests')
  executable('layout_bench', 'layout_bench.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  executable('frame_bench', 'frame_bench.c',
    dependencies: [folio_ui_dep, gtk_dep],
  )
endif
