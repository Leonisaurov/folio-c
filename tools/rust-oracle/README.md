# Oráculo Rust (solo referencia)

Programa mínimo que usa la implementación **original** en Rust para generar el
fixture de `tests/fixtures/encrypted-vault/` (keyring + archivo cifrado).

No forma parte del build del proyecto C: no se compila, no se ejecuta en las
pruebas y no se requiere Rust para nada. Existe para que el fixture sea
reproducible y auditable.

Para regenerarlo (en una máquina con Rust y el proyecto original):

```sh
cd tools/rust-oracle
CARGO_TARGET_DIR=/ruta/target cargo run --release -- /ruta/al/fixture
```

El fixture actual se generó el 2026-12-09 con el proyecto original de
`/root/Develop/Rust/Notas`; la contraseña es `correcta` y el texto cifrado dice
`nota secreta desde Rust`.
