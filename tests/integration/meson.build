integration_tests = [
  'test_store',
  'test_plugins',
  'test_backup',
  'test_watcher',
  'test_doctor',
]

foreach name : integration_tests
  exe = executable(name, name + '.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test(name, exe, timeout: 300,
    env: [
      'FOLIO_PLUGIN_BUILD_DIR=' + meson.project_build_root() / 'plugins',
      'FOLIO_ENCRYPTED_VAULT_FIXTURE=' + meson.project_source_root() / 'tests/fixtures/encrypted-vault-full',
      'FOLIO_PLUGIN_HOST=' + meson.project_build_root() / 'src' / 'folio-plugin-host',
    ],
  )
endforeach

# Native plugin isolation: the fixture plugin misbehaves on purpose.
isolate_plugin = shared_module('isolate-plugin',
  '../fixtures/isolate-plugin/plugin.c',
  include_directories: folio_inc,
  dependencies: [cairo_dep],
)
isolation_test = executable('test_isolation', 'test_isolation.c',
  dependencies: [folio_core_dep, glib_dep],
)
fake_host = executable('fake-plugin-host', '../fixtures/fake-plugin-host.c')
test('isolation', isolation_test, timeout: 180,
  env: [
    'FOLIO_PLUGIN_HOST=' + meson.project_build_root() / 'src' / 'folio-plugin-host',
    'FOLIO_ISOLATE_PLUGIN=' + isolate_plugin.full_path(),
    'FOLIO_FAKE_HOST=' + fake_host.full_path(),
  ],
)
