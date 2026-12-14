# Rendimiento

Todas las cifras son de esta VM (Arch Linux, 1 vCPU, 251 GB de RAM, Xvfb
1440×900, renderizado software llvmpipe). Reproducibles con
`benchmarks/measure.sh` y `tests/performance/layout_bench.c`.

## Folio 2.0: edición y composición (2026-12-14)

| Caso | Release | ASan/UBSan | Método / interpretación |
|---|---:|---:|---|
| Composición inicial sin exclusiones, `36 KB` | `0.097 s` | `0.201 s` | Una medición de `test_composition`, no latencia por carácter |
| `6 KB`, dos exclusiones, 30 composiciones (p50) | `131 ms` | `160 ms` | Test unitario de reconstrucción completa |
| `6 KB`, dos exclusiones (p95) | `307 ms` | `484 ms` | Mucho mayor que 16.67 ms |
| `6 KB`, dos exclusiones (p99) | `315 ms` | `507 ms` | No incluye input-to-display |
| Soak del repositorio, 300 ciclos | RSS `5776→8584 KB` | RSS `62120→447624 KB` | `+2808 KB` release; ASan retiene memoria en su cuarentena y el test permite `<512 MB` |

La medición de 36 KB es menor que el dato histórico de `0.190 s`, pero no es
un benchmark de edición incremental. La recomposición completa de 6 KB con
floats excede el presupuesto interactivo de `16.67 ms` por órdenes de magnitud;
Folio 2.0 aún no cumple la meta de escritura fluida. Falta medir inserción de un
carácter, párrafo, movimiento/resize, layouts anidados, frames presentados y
latencia input-to-display, p50/p95/p99 con metodología comparable a 1.0.2.
LeakSanitizer no corrió por `ptrace`; el crecimiento ASan del soak no se debe
presentar como fuga confirmada ni como garantía de ausencia de fugas.

## Compilación

| Métrica | C (Meson/Ninja) | Rust (Cargo) |
|---|---|---|
| Compilación limpia release | **56,8–63,1 s**, pico 145–151 MB | **30 min 18 s** (deps desde cero) |
| Compilación incremental (1 archivo UI) | **9,0 s**, pico 154 MB | **64,9 s**, pico 411 MB |
| Sistema de build | Meson + Ninja | Cargo |

La diferencia de compilación limpia (~32×) es la motivación central de la
migración y es reproducible: el build C enlaza bibliotecas del sistema
precompiladas; Cargo compila cientos de crates desde cero en 1 vCPU.

## Tiempo de ejecución

Mediana de 5 arranques con `benchmarks/measure.sh` sobre la bóveda demo
(3 notas, 1 nota visible):

| Métrica | C (con WebKit enlazado) | C (sin WebKit) | Rust original |
|---|---|---|---|
| Arranque hasta ventana visible | 3395 ms | 3390 ms | 3359 ms |
| RSS tras arranque | 193 MB | **157 MB** | 165 MB |
| CPU en reposo (5 s) | **0,00 %** | **0,00 %** | 12,60 % |
| Cierre ordenado | **73 ms** | **84 ms** | 151 ms |

Lectura honesta:

- **El arranque es equivalente.** La mayor parte (~2 s) es inicialización de
  GTK/Mesa en esta VM: una ventana GTK vacía tarda 2,0–2,5 s. No se declara
  victoria.
- **CPU en reposo: C gana** (0,00 % frente a 12,60 %): la app C es dirigida por
  eventos y no mantiene trabajo periódico.
- **Cierre: C gana** (73–84 ms frente a 151 ms).
- **Memoria: empate práctico** en la comparación justa sin WebKit (157 MB C
  frente a 165 MB Rust). Con WebKit enlazado sube a 193 MB: el simple enlace e
  inicialización del motor cuesta ~36 MB aunque no haya ninguna vista web
  abierta (D-012). Es una optimización pendiente, no una ventaja.

## Layout del lienzo (núcleo C, 50 iteraciones por tamaño)

| Bloques | Layout + culling (media) |
|---|---|
| 100 | 0,062 ms |
| 500 | 0,227 ms |
| 1000 | 0,431 ms |
| 5000 | 3,844 ms |

El índice espacial mantiene el culling proporcional a lo visible. El original
declaraba 0,13 ms para 500 bloques; esta VM no permite ejecutar su benchmark
equivalente con la misma carga, así que no se compara formalmente.

## Metodología

- Arranque: tiempo desde `exec` hasta que `xdotool search --sync` encuentra la
  ventana visible.
- RSS: `ps -o rss` tras 1 s de estabilidad.
- CPU en reposo: delta de ticks de `/proc/<pid>/stat` durante 5 s.
- Cierre: `WM_DELETE_WINDOW` hasta la salida del proceso (con límite y SIGTERM
  de seguridad).
- Compilación: `/usr/bin/time -v`, mismo disco y misma VM.

## Perfil de arranque de la app C (`FOLIO_STARTUP_LOG=1`)

```text
startup: app-startup     2028 ms   (GTK + configuración + estado)
startup: window-built    2137 ms
startup: vault-opened    2405 ms
startup: window-presented 3698 ms  (creación de superficie/renderer llvmpipe)
startup: first-frame     3820 ms
```

El coste dominante está en GTK/Mesa, no en el código de Folio.

## Medición en uso real (2026-12-10, `tools/perf_measure.sh`)

Árbol completo de procesos (app + `folio-plugin-host` si hay bloques de
plugin), Xvfb 1440×900, mediana de 3 (2 en la bóveda grande):

| Escenario | Ventana visible | Primer frame | RSS árbol | PSS árbol | CPU reposo |
|---|---|---|---|---|---|
| Bóveda de auditoría (8 bloques, todos los tipos) | 1719–2468 ms | 1428–1710 ms | ~230 MB | ~198–209 MB | 0,2–0,4 % |
| Nota de 5000 bloques (1,5 MB JSON) | 2220–2303 ms | 1792–1920 ms | ~227–236 MB | ~212–221 MB | 0,00 % |

Lectura:

- Abrir una nota de 5000 bloques cuesta ~0,4 s más que una pequeña hasta el
  primer frame; el layout+culling medido en `layout_bench` (4,4 ms a 5000,
  10,5 ms a 10 000) no es el cuello de botella: dominan GTK/Mesa y WebKit.
- La CPU en reposo de la bóveda de auditoría (0,2–0,4 %) viene de la reserva
  de sondeo del watcher: en este contenedor no quedan instancias de inotify
  (EMFILE) y se sondean metadatos cada ~500 ms. Con inotify (escritorio
  normal) el reposo baja a ~0,00 %, como muestra la segunda medición.
- El RSS del árbol incluye el proceso de red de WebKit y el host de plugins;
  el PSS (~200 MB) es la cifra honesta de memoria privada total.

## Pendiente

- Reducir el RSS de WebKit (carga diferida/`dlopen`/proceso auxiliar).
- Perfilar la primera pintura con `perf` cuando haya más de un núcleo.
- Medir tiempo de guardado con notas de 50 MB y 5000 bloques.

## Benchmarks del lienzo (fase II)

`tests/performance/layout_bench` mide composición + culling + hit-test con
pan y zoom variables, y el RSS del proceso. Una iteración = componer la nota,
recorrer los bloques visibles y hacer hit-test de cada uno.

```text
bloques=100    iteraciones=50  media=   0.129 ms  rss=3480 KB   hits=2779
bloques=1000   iteraciones=50  media=   1.306 ms  rss=7836 KB   hits=3272
bloques=5000   iteraciones=50  media=   3.970 ms  rss=26620 KB  hits=3272
bloques=10000  iteraciones=50  media=   9.256 ms  rss=50116 KB  hits=3272
```

El coste crece de forma aproximadamente lineal con el número de bloques
(el índice espacial mantiene el culling barato; el hit-test solo toca los
visibles).

## Soak de bóveda

`tests/longrun/test_soak`: 300 ciclos de abrir bóveda (bloqueo), cargar nota,
añadir un bloque, guardar, importar un asset y cerrar.

```text
ciclos=300 rss_inicial=6340 KB rss_final=9708 KB crecimiento=3368 KB media=44.11 ms
```

Sin crecimiento sostenido; el asset se deduplica (un solo archivo).

## Soak de WebKit

`tests/e2e/web_soak`: abre y cierra una tarjeta web 5 veces midiendo el árbol
de procesos (hijos, nietos…) y su RSS.

```text
base: procesos=0 rss_arbol=192928 KB
ciclo 1: abierto procesos=2 rss=323560 KB | cerrado procesos=1 rss=267392 KB
ciclo 2: abierto procesos=2 rss=323036 KB | cerrado procesos=1 rss=270452 KB
ciclo 3: abierto procesos=2 rss=324892 KB | cerrado procesos=1 rss=226396 KB
ciclo 4: abierto procesos=2 rss=225996 KB | cerrado procesos=1 rss=153056 KB
ciclo 5: abierto procesos=2 rss=205872 KB | cerrado procesos=1 rss=148492 KB
final: procesos=1 rss_arbol=148492 KB (límite +128 MB)
```

Al cerrar, el proceso web termina (tarda varios segundos) y el RSS baja por
debajo del inicial; el proceso de red de WebKit permanece durante la sesión.
Con 1,5 s de espera el proceso web seguía vivo: la verificación exige esperar
a que el sistema operativo lo recoja, no solo destruir el widget.

## Fase RC1 final (2026-12-10): frames, gestos y memoria

Entorno: mismo sandbox (Xvfb 1440×900, Mesa/llvmpipe por software, CPU
compartida). Los FPS/tiempos de frame son de CPU de dibujo (layout+pintado
en el contexto Cairo); la presentación real en hardware no se ha medido y
no debe extrapolarse. Instrumentación: `FOLIO_FRAME_LOG` en el lienzo
(una línea por frame: inicio, duración total, duración de layout,
visibles/total) y `tests/performance/frame_bench` (60 pasos de pan/zoom
programáticos con una ventana real; 61 frames por tamaño).

| Bloques | Frame dibujo mediana | p95 | p99/máx | Layout en pan/zoom | Visibles |
|---|---|---|---|---|---|
| 100 | 0,02 ms | 4,0 ms | 12,9 ms | 0,00 ms | ~13/100 |
| 1000 | 0,06 ms | 4,0 ms | 50,7 ms | 0,00 ms | ~14/1000 |
| 5000 | 0,24 ms | 4,4 ms | 193,9 ms | 0,00 ms | ~14/5000 |

El máximo en 5000 es el frame de layout inicial (la primera pasada mide
todos los bloques en flujo con Pango: ~280–300 ms medidos también en
arranque); el layout no se repite en pan/zoom. La mediana crece con el
total por el recorrido de orden de dibujo/hit-test, no por lo pintado (la
rejilla espacial limita lo visible). `layout_bench` (medida simulada):
0,12 ms (100) → 0,50 ms (1000) → 2,02 ms (5000) → 4,07 ms (10000;
el modelo capa notas a 5000 bloques al parsear, así que 10000 es el máximo
del banco, no de una nota real).

Memoria y arranque (`tools/perf_measure.sh`, bóveda de auditoría, árbol
completo, PSS): RSS 213 MB / PSS 184 MB tras la carga diferida de WebKit
(antes: 228/199 MB con enlace directo; la diferencia medida es ~15 MB de
PSS, no los ~36 MB estimados). Ventana visible ~1,15 s y primer frame
~0,79 s en esta VM. Tiempo de cierre (Ctrl+Q → salida): ~170–210 ms.
Reposo: ~0,4 % CPU en este contenedor (reserva de sondeo del watcher sin
inotify; con inotify el coste es ~0).

Comparación con RC1 (19f35ab, mediciones de la sesión anterior en el mismo
entorno): arranque y PSS equivalentes salvo el ahorro de WebKit; lo nuevo
de esta fase son los frames por gesto medidos arriba. Frente al Rust
original no se ha repetido la medición de escritorio en esta fase: se
mantienen las cifras ya documentadas (compilación ~30 min de Cargo frente
a ~1 min de Ninja; arranque dominado por GTK/Mesa en ambos). No se
comparan RSS de un proceso con PSS del árbol como si fueran la misma
métrica.

## 1.0.1: intervalos y latencias (2026-12-11)

De los timestamps del log de frames (`frame_bench`, mismos 60 pasos):
intervalo entre frames mediana ~70 ms en los tres tamaños, p95 ~86–90 ms,
p99 292–479 ms (el primer frame incluye el layout inicial). El ritmo lo
marca el arnés (muestreo del bucle principal entre pasos), no la app: el
coste de dibujo por frame es ≤0,24 ms de mediana incluso a 5000 bloques,
así que el lienzo puede seguir el reloj de presentación (60 Hz) sin
acumular trabajo; la presentación real en hardware no se mide en Xvfb.

Latencia de escritura (Xvfb, eventos XTest reales): 60 teclas seguidas en
un solo proceso xdotool tardan 1109 ms en total (~18 ms/tecla), dominado
por el despacho sintético del harness; el procesado en la app (inserción
en buffer + invalidación del editor) es sub-milisegundo por tecla a
juzgar por las duraciones de frame. La latencia de dibujo/manipulación
sigue la misma ruta Cairo ya medida en pan/zoom. Corrección asociada:
cerrar la ventana con el editor abierto ahora confirma la edición antes
de guardar (antes se perdía lo tecleado sin confirmar).
