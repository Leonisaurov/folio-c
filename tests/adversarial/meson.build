adversarial_tests = [
  'test_adversarial',
]

foreach name : adversarial_tests
  exe = executable(name, name + '.c',
    dependencies: [folio_core_dep, glib_dep],
  )
  test(name, exe, timeout: 300)
endforeach
