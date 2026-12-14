# Resultados de pruebas

## Ejecución actual Folio 2.0 (2026-12-14)

La matriz completa pasó en ambos árboles de build. `build-asan` contiene
`-fsanitize=address,undefined` en los comandos Ninja y enlaza
`libasan.so.8`/`libubsan.so.1` (aunque `meson introspect` muestre `b_sanitize=[]`).

| Configuración | Resultado | Tiempo destacado |
|---|---:|---|
| Release (`build-perf`) | **21/21 OK** | `e2e_mime_clipboard`: 26.95 s; `e2e_ui`: 100.34 s |
| ASan + UBSan (`build-asan`) | **21/21 OK** | `e2e_mime_clipboard`: 27.72 s; `e2e_ui`: 101.97 s |

Las dos E2E gráficas corren sobre Xvfb con notas/bóvedas sintéticas. `e2e_ui`
comprueba selección continua a través de un float, clipboard leído desde un
segundo cliente GTK, pegado exacto, reflujo, movimiento/redimensionamiento,
ancho completo, cambio de anchura de región y guardar/cerrar/reabrir.
`e2e_mime_clipboard` publica bytes `image/png` mediante un proveedor MIME
(no usa `gdk_clipboard_set_texture`), comprueba la creación y el anclaje por la
interfaz, y verifica el round-trip visual. El log de formatos confirma
`typed texture=yes` en este GDK/Xvfb; por tanto la conversión observada la hace
GDK y no se afirma soporte universal para proveedores MIME desconocidos.
Las capturas individuales de la misma secuencia E2E están en
`artifacts/visual/folio-c-2-e2e-boundary-nav-2026-12-14/`.
La captura y `clipboard.log` dedicados están en
`artifacts/visual/folio-c-2-mime-only-2026-12-14/`.

Comandos reproducibles:

```sh
meson test -C build-perf --print-errorlogs
ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  meson test -C build-asan --print-errorlogs
```

LeakSanitizer no se ejecutó: `detect_leaks=0` sigue siendo necesario bajo la
restricción conocida de `ptrace`. No se reporta como cubierto.

El soak de almacenamiento de 300 ciclos terminó sin fallo: release RSS
`5776→8584 KB` (`+2808 KB`); ASan RSS `62120→447624 KB` (`+385504 KB`), dentro
del umbral de `512 MB` del test para retención de cuarentena ASan. No se
interpreta esa cifra como medición de memoria de producción ni como prueba de
LSan.

La prueba de composición midió `36 KB` en `0.097 s` release y `0.201 s`
ASan/UBSan. Para `6 KB` con dos exclusiones y 30 recomposiciones, p50/p95/p99
fueron `131/307/315 ms` release y `160/484/507 ms` ASan/UBSan. Son mediciones
de composición inicial, no de latencia por carácter; aun así exceden la
referencia de `16.67 ms` y requieren invalidación incremental.

Fecha: 2026-12-10. Entorno: Arch Linux, 1 vCPU, Xvfb 1440×900.

**19/19 OK** en build normal y **19/19 OK** con ASan+UBSan
(`meson setup build-asan -Dsanitizers=true -Dweb=auto`,
`ASAN_OPTIONS=detect_leaks=0`; LeakSanitizer no funciona bajo el supervisor
de procesos de esta VM, D-014).

## Suites automáticas (Meson)

| Suite | Tipo | Resultado |
|---|---|---|
| `test_model` | Unitaria: modelo, round-trip, campos desconocidos, tablas | OK |
| `test_layout` | Unitaria: viewport, zoom anclado, fit, hit-test, snap, culling, coordenadas extremas | OK |
| `test_blake3` | Unitaria: vectores independientes + streaming en trozos 1..4096 | OK |
| `test_import` | Unitaria: Markdown → nota | OK |
| `test_store` | Integración: bóveda, notas, orden, bloqueo, papelera, búsqueda, libro diario y backfill sin duplicados, bóveda cifrada del original | OK |
| `test_backup` | Integración: crear/verificar/corromper/podar/restaurar copias | OK |
| `test_watcher` | Integración: detección con debounce, subdirectorios, silencio de `.folio` | OK |
| `test_doctor` | Integración: journal de recuperación y cuarentena de corruptas | OK |
| `fuzz-short` | Fuzzing: 20 000 mutaciones deterministas sobre 5 targets (campaña larga 300 000 con ASan sin fallos) | OK |
| `test_plugins` | Integración: plugin C, plugin Lua, sandbox de instrucciones, plugin roto | OK |
| `test_adversarial` | Adversarial: 3000 mutaciones JSON, entradas hostiles, fuzz de Markdown, fallo atómico, assets | OK |
| `test_crypto` | Unitaria: descifra un keyring y un archivo generados por el Rust original; contraseña incorrecta; roundtrip y manipulación | OK |

Comando:

```sh
meson test -C build
```

Resultado: **19/19 OK** (unitarias + integración + adversariales + e2e, incluida la compatibilidad cifrada y la prueba gráfica).

## Sanitizadores

```sh
meson setup build-asan -Dsanitizers=true
ASAN_OPTIONS=detect_leaks=0 meson test -C build-asan
```

Todas las suites OK con AddressSanitizer + UndefinedBehaviorSanitizer. UBSan encontró y
se corrigió un desplazamiento a la izquierda de un valor negativo en el índice
espacial (`grid_key`).

LeakSanitizer no funciona bajo el supervisor de procesos de esta VM
(ptrace), por eso `detect_leaks=0`; las fugas se comprueban con Valgrind (D-014).

## Valgrind

Ejecutado así (D-013):

```sh
ulimit -n 1024
DEBUGINFOD_URLS=https://debuginfod.archlinux.org valgrind --leak-check=full \
  --show-leak-kinds=definite build/tests/unit/test_model
```

| Binario | Fugas definitivas propias |
|---|---|
| test_model | 0 |
| test_layout | 0 |
| test_blake3 | 0 |
| test_import | 0 |
| test_store | 0 |
| test_adversarial | 0 |
| test_plugins | Solo cachés internas de Fontconfig/Pango (bibliotecas), no código propio |

Se corrigieron durante este proceso tres fugas reales (extra de `TextContent`,
array de celdas de tabla, tabla hash de assets) y un doble uso del `extra` del dibujo.

## Compatibilidad cifrada bidireccional

1. Una bóveda completa cifrada creada por el **Rust original** (oráculo en
   `tools/rust-oracle/`) se copia como fixture.
2. La versión **C** la abre con la contraseña, lee la nota, añade un bloque y la
   guarda cifrada (`tests/integration/test_store.c`,
   `/store/rust-encrypted-vault`).
3. El **Rust original** vuelve a abrir esa bóveda modificada y lee el texto
   escrito por C: `escrito por C para que lo lea Rust`.
4. La CLI C cifra y descifra en sitio la bóveda demo y `doctor` valida todas
   las notas mientras está desbloqueada.
5. Re-verificado el 2026-12-10 con el oráculo recompilado: una bóveda
   sembrada en claro, cifrada por la C (`folio vault encrypt`), la abre el
   Rust original con la frase BIP39 emitida por la C y lee el título escrito
   por la C (`Escrita por C`).

## Prueba gráfica end-to-end (`tests/e2e/run.sh`, en `meson test`)

Sobre Xvfb privado, con una bóveda sembrada y verificando estado visible **y**
archivos persistidos:

```text
PASS: la ventana principal aparece
PASS: el título editado se guardó en el JSON (autosave)
PASS: Ctrl+, abre Preferencias
PASS: Escape cierra Preferencias
PASS: la aplicación termina con Ctrl+Q
PASS: el estado de sesión se persistió
PASS: no quedan procesos huérfanos
```

## Pruebas de interfaz

- Arranque real en Xvfb con una bóveda demo: ventana visible 1280×820,
  `IsViewable`, sin errores críticos.
- Interacción con `xdotool`: clic en el título y escritura → el JSON de la nota
  se actualiza por autosave (verificado leyendo la nota en disco).
- Atajo Ctrl+N: crea una nota nueva en el libro actual (verificado por el
  número de archivos de la bóveda).
- Ctrl+, abre el diálogo de preferencias (verificado en el árbol de ventanas
  X11).
- Doble clic en un bloque web: arranca `WebKitWebProcess` y `WebKitNetworkProcess`
  y carga una página local (verificado por procesos y captura).

## Pruebas visuales

Capturas en `artifacts/visual/` registradas en `manifest.json` con hash y
metadatos. No hay agente con visión disponible (`junie` no existe en el
entorno), así que la revisión estética queda bloqueada y documentada; las
comprobaciones objetivas (ventana visible, colores esperados, comparación de
píxeles) sí se ejecutan. Ver `VISUAL_REVIEW.md`.

## Pendiente

- Fuzz formal con libFuzzer para JSON de nota y Markdown.
- kill -9 durante guardado y recuperación.
- Soak de varias horas.
- Pruebas con 10 000 notas y notas de 50 MB.

## Fase II (2026-12-09)

`meson test -C build`: **13/13 OK**.

| Suite | Qué cubre |
|---|---|
| `test_time` | Unitaria: fecha lógica con corte y zonas, DST primavera/otoño (Madrid), now fijado, patrones de título en español, fechas inválidas y aritmética de calendario | OK |
| `test_bip39` | Vectores oficiales BIP39, tamaños 16–32, normalización y errores |
| `test_crypto` | Fixture Rust, contraseña incorrecta, ida y vuelta, recup. desde fixture Rust, creación con frase |
| `test_wasm` | Render/evento WASM, módulo inválido, límite de gas (bucle infinito), pipeline de registro con permisos |
| `test_plugin_signature` | Firma válida, no firmada, manipulada, modo estricto y permisos efectivos |
| `test_store` | Bóveda, notas, búsqueda, papelera (listar/restaurar/purgar) y purga sin seguir symlinks |
| `test_adversarial` | Mutaciones JSON, entradas hostiles, Markdown, fallo atómico, assets, kill -9 durante guardado |
| `e2e_ui` | Ventana real, autosave, preferencias, Escape, Ctrl+Q, estado, operaciones de lienzo, soak de WebKit, sin huérfanos |
| `soak_store` | 300 ciclos de bóveda/nota/asset con control de RSS |

Dirección C→Rust comprobada además a mano con el oráculo: una bóveda cifrada
creada por C se abrió con `Store::open_with_recovery` del Rust original y se
listó su nota.

## Sanitizadores y Valgrind (fase II)

Con `-Dsanitizers=true` (ASan+UBSan, `detect_leaks=0` porque LSan no funciona
bajo ptrace):

```text
test_bip39: OK
test_crypto: OK
test_wasm: OK
test_plugin_signature: OK
test_store: OK
test_adversarial: OK
```

Valgrind sobre `test_wasm`: sin fugas de Folio ni de wasm3; las únicas
«definitely lost» están dentro de Fontconfig/Pango
(`FcPatternObjectInsertElt`), asignaciones internas de la biblioteca.
