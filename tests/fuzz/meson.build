# Fuzzing formal de los parsers de Folio.
#
# folio_fuzz muta el corpus de tests/fixtures/fuzz-corpus de forma
# determinista y alimenta los cinco targets (nota JSON, TOML, Markdown,
# nombre de archivo de nota, frase BIP39). La suite registrada corre una
# pasada corta; scripts/fuzz.sh corre campañas largas (o en build-asan).
# Con clang disponible, los mismos targets se compilan como libFuzzer
# quitando STANDALONE_FUZZER_MAIN y con -fsanitize=fuzzer,address.

folio_fuzz = executable('folio_fuzz', 'fuzz_targets.c',
  dependencies: [folio_core_dep, glib_dep],
  c_args: ['-DSTANDALONE_FUZZER_MAIN'],
)
test('fuzz-short', folio_fuzz,
  args: [
    meson.project_source_root() / 'tests/fixtures/fuzz-corpus',
    '20000',
    '20261210',
  ],
  timeout: 180,
)
