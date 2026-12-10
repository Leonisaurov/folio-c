# Rendimiento

Todas las cifras son de esta VM (Arch Linux, 1 vCPU, 251 GB de RAM, Xvfb
1440×900, renderizado software llvmpipe). Reproducibles con
`benchmarks/measure.sh` y `tests/performance/layout_bench.c`.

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
