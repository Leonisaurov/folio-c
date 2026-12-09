if get_option('tests')
  soak = executable('test_soak', 'test_soak.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test('soak_store', soak, timeout: 600)
endif
