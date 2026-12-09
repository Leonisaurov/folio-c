# Entorno de desarrollo y pruebas

## Máquina

- Arch Linux, kernel de contenedor, **1 vCPU**, 251 GB de RAM.
- Entorno mínimo: sin compiladores al empezar; se instalaron con `pacman`
  (el encargo lo autoriza).
- Sin servidor X ni gestor de ventanas: las pruebas gráficas usan **Xvfb
  privado** siempre.

## Paquetes instalados para el proyecto

```sh
pacman -S --needed base-devel git meson ninja \
  cairo pango freetype2 harfbuzz fontconfig \
  libx11 libxcb xcb-util xcb-util-image xcb-util-renderutil \
  xcb-util-keysyms xcb-util-wm xorg-server-xvfb xorg-xdpyinfo \
  xdotool xorg-xprop xorg-xwininfo xorg-xwd imagemagick \
  sqlite json-c zstd openssl valgrind gdb \
  gtk4 libadwaita gdk-pixbuf2 libsodium noto-fonts ttf-dejavu \
  webkitgtk-6.0 lua time b3sum
```

`rust` se instaló **solo** para compilar la línea base del proyecto original
y comparar; el proyecto C no lo usa ni lo requiere. `b3sum` se usa únicamente
como oráculo de pruebas de BLAKE3 (sus vectores quedaron embebidos en
`tests/unit/test_blake3.c`).

## Configuración del sistema

- `/etc/machine-id` generado con `dbus-uuidgen` (el contenedor no lo traía;
  evita el aviso de D-Bus).
- No hay bus de sesión persistente; GTK muestra un aviso inofensivo.
- WebKit no puede crear namespaces bubblewrap en el contenedor: las pruebas
  gráficas exportan `WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1`. **Nunca** se
  define dentro de la aplicación ni en un escritorio real.

## Comandos

```sh
# Build normal
meson setup build && ninja -C build

# Release
meson setup build-perf --buildtype=release && ninja -C build-perf

# Sanitizadores
meson setup build-asan -Dsanitizers=true && ninja -C build-asan
ASAN_OPTIONS=detect_leaks=0 meson test -C build-asan

# Pruebas
meson test -C build

# Valgrind (D-013)
ulimit -n 1024
DEBUGINFOD_URLS=https://debuginfod.archlinux.org valgrind --leak-check=full \
  --show-leak-kinds=definite build/tests/unit/test_model

# UI en Xvfb privado
scripts/test-ui.sh build/tests/integration/test_web_engine
scripts/capture.sh <bóveda> artifacts/visual/<escenario>

# Rendimiento
benchmarks/measure.sh build/src/folio <bóveda> 5 folio-c
./build/tests/performance/layout_bench
```

## Bóveda de demostración

Se crea con `folio vault init` y notas JSON de ejemplo; no se versiona dentro
del proyecto (vive en `/root/Develop/.tmp/`).
