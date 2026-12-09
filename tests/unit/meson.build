test_names = [
  'test_model',
  'test_layout',
  'test_blake3',
  'test_import',
  'test_crypto',
]

foreach name : test_names
  exe = executable(name, name + '.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test(name, exe, timeout: 120,
    env: ['FOLIO_ENCRYPTED_FIXTURE=' + meson.project_source_root() / 'tests/fixtures/encrypted-vault'],
  )
endforeach
