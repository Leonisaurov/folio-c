test_names = [
  'test_model',
  'test_layout',
  'test_container_layout',
  'test_composition',
  'test_blake3',
  'test_import',
  'test_bip39',
  'test_wasm',
  'test_plugin_signature',
  'test_crypto',
  'test_time',
]

foreach name : test_names
  exe = executable(name, name + '.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test(name, exe, timeout: 120,
    env: [
      'FOLIO_ENCRYPTED_FIXTURE=' + meson.project_source_root() / 'tests/fixtures/encrypted-vault',
      'FOLIO_RECOVERY_FIXTURE=' + meson.project_source_root() / 'tests/fixtures/recovery-vault',
      'FOLIO_WASM_FIXTURE=' + meson.project_source_root() / 'tests/fixtures/wasm-plugin',
    ],
  )
endforeach
