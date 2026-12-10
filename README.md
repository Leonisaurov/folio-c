# Folio C

Reimplementación nativa en **C11** de Folio, la aplicación de notas libres
sobre un lienzo infinito. La interfaz usa GTK4 sobre el backend X11 de Linux;
el lienzo se dibuja con Cairo/Pango y los datos viven en la misma bóveda JSON
que usaba la versión Rust.

El proyecto original en `/root/Develop/Rust/Notas` se conserva intacto como
referencia histórica. Este directorio no necesita Rust ni Cargo para compilar.

## Estado

Migración completada y verificada (2026-12-10): modelo y bóveda compatibles
en ambos sentidos con el original, lienzo completo, plugins C/Lua/WASM
aislados, cifrado con frase de recuperación, backups, accesibilidad por
bloque y 18/18 suites en verde (también con ASan/UBSan). El detalle funcional
está en [docs/FEATURE_PARITY.md](docs/FEATURE_PARITY.md) y el estado de
trabajo en [docs/IMPLEMENTATION_STATUS.md](docs/IMPLEMENTATION_STATUS.md).

## Compilar

Dependencias (Arch Linux):

```sh
sudo pacman -S --needed base-devel meson ninja pkgconf \
  gtk4 libadwaita gdk-pixbuf2 cairo pango json-c sqlite libsodium \
  lua webkitgtk-6.0 xorg-server-xvfb
```

```sh
meson setup build            # --buildtype=release para producción
ninja -C build               # compilación incremental y paralela
meson test -C build          # pruebas unitarias, de integración y adversariales
./build/src/folio --help
```

Opciones: `-Dweb=disabled` (sin WebKitGTK), `-Dsanitizers=true`
(ASan/UBSan), `-Dtests=false`.

## Ejecutar

```sh
./build/src/folio --vault ~/Notas      # interfaz gráfica
./build/src/folio vault init ~/Notas   # crear una bóveda
./build/src/folio doctor --vault ~/Notas
./build/src/folio index --vault ~/Notas
./build/src/folio search --vault ~/Notas "texto"
./build/src/folio export --vault ~/Notas --out nota.md --format md
```

En una máquina sin `DISPLAY` puedes probar con `scripts/test-ui.sh` o
`scripts/capture.sh`, que arrancan un Xvfb privado.

## Estructura

```text
src/
├── core/         modelo de nota, JSON, TOML, IDs, tiempo, BLAKE3, Markdown
├── layout/       geometría del lienzo, viewport, índice espacial
├── store/        bóveda, libros, repositorio, assets, índice SQLite, escritura atómica
├── render/       tema, texto Pango, imágenes Cairo
├── ui/           ventana, lienzo, editor inline, dibujo, exportación, app GTK
├── plugins/      host de plugins C/Lua
├── settings/     configuración XDG y estado de sesión
├── diagnostics/  instrumentación de arranque
├── main.c        CLI + arranque
├── tests/        unit, integration, adversarial, performance
├── plugins/      ABI pública y ejemplos (C y Lua)
├── tools/        revisión visual
├── benchmarks/   mediciones reproducibles
└── docs/         auditoría, arquitectura, paridad, estado y decisiones
```

## Licencia

GPL-3.0-or-later, igual que el proyecto original.
