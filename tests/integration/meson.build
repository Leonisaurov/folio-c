integration_tests = [
  'test_store',
  'test_plugins',
]

foreach name : integration_tests
  exe = executable(name, name + '.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test(name, exe, timeout: 300,
    env: ['FOLIO_PLUGIN_BUILD_DIR=' + meson.project_build_root() / 'plugins'],
  )
endforeach
