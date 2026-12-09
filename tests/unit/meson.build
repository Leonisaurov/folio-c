test_names = [
  'test_model',
  'test_layout',
  'test_blake3',
  'test_import',
]

foreach name : test_names
  exe = executable(name, name + '.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test(name, exe, timeout: 120)
endforeach
