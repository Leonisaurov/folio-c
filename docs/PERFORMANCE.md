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

## Pendiente

- Reducir el RSS de WebKit (carga diferida/`dlopen`/proceso auxiliar).
- Perfilar la primera pintura con `perf` cuando haya más de un núcleo.
- Medir tiempo de guardado con notas de 50 MB y 5000 bloques.
