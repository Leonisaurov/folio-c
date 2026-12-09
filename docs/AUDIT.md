# Auditoría inicial del proyecto original

Fecha: 2026-12-08. Fuente: `/root/Develop/Rust/Notas`, inspeccionado en el
entorno. Todas las cifras salen de contar archivos reales.

## 1. Lenguajes y tamaño

| Lenguaje | Uso | Tamaño |
|---|---|---|
| Rust | Aplicación completa (11 crates) | 22 101 líneas en `crates/` |
| Python | Herramientas de continuidad, panel y sync de docs | `tools/`, `scripts/` |
| Shell | Automatización, empaquetado, chaos/soak/perf | `scripts/`, `bench/` |
| TOML/JSON | Configuración, tracker y manifiestos | `docs/`, `plugins/` |
| C | No hay C propio en el original; usa GTK4 vía gtk-rs | — |

No es un proyecto «Rust de fachada»: todo el producto está en Rust. La
migración a C es una reescritura completa del mismo producto.

## 2. Arquitectura del original

Workspace Cargo con 11 crates y reglas de dependencia estrictas:

- `folio-core`: dominio puro (modelo de nota, comandos, undo, validación,
  URLs, orden fraccional). Sin GTK ni IO.
- `folio-store`: bóveda, escritura atómica, índice SQLite/FTS5, assets
  BLAKE3, cifrado, backups, lock, watcher, papelera, versiones.
- `folio-config`: esquema único TOML/CLI/GUI.
- `folio-daily`: día lógico, zonas horarias, patrones en español.
- `folio-layout`: geometría pura del lienzo (flujo, bloques libres,
  viewport, hit-testing, guías).
- `folio-render`: Markdown, HTML, importación y PDF.
- `folio-plugins` + `folio-plugin-sdk`: manifiestos, permisos, runtime WASM
  (wasmi), WIT y UI declarativa.
- `folio-ui`: GTK4 + Libadwaita (7015 líneas, el crate más grande).
- `folio-app`: binario `folio` y CLI.
- `folio-tools`: generadores y benchmarks.

## 3. Dependencias principales (Cargo.toml)

GTK4 (`gtk4` 0.11), Libadwaita 0.9, `gio`/`glib` 0.22, `serde`/`serde_json`,
`rusqlite` (SQLite con FTS5), `notify` (watcher), `blake3`, `zstd`, `jiff`
(fechas), `uuid` v7, `toml`, `clap`, `pulldown-cmark`, `thiserror`, `tracing`.
El cifrado usa `argon2`, `chacha20poly1305`, `bip39`, `zeroize`. El runtime de
plugins usa `wasmi` y `wit`. La vista web es opcional con `webkitgtk-6.0`.

## 4. Build

Cargo + rustup, toolchain fijada en `rust-toolchain.toml` (stable, edition
2024, rust-version 1.92), `justfile`, scripts de empaquetado (.deb, pacman,
Flatpak) y GitHub Actions. Medido en esta VM: **30m18s** para una compilación
release completa desde cero en 1 vCPU.

## 5. Datos

- Bóveda: `vault.toml` + `books/<fecha>_<slug>/book.toml` +
  `notes/<clave>_<id>.json` + `assets/<aa>/<bb>/<blake3>.<ext>` +
  `.folio/` (índice, lock, journal, backups, trash, quarantine, cache,
  plugins-data).
- La nota es un JSON schema 1 con bloques tipados (`text`, `table`, `image`,
  `file`, `audio`, `video`, `web`, `drawing`, `plugin`) y un mecanismo
  explícito para conservar campos desconocidos.
- SQLite es solo índice reconstruible; el JSON es la fuente de verdad.
- Cifrado opcional: `FOLIOENC1 || nonce(24) || ciphertext`, Argon2id para
  envolver una clave de bóveda, XChaCha20-Poly1305 para archivos y
  `.folio/keyring.json` con parámetros y clave envuelta.

## 6. Interfaz

GTK4/Libadwaita con tres paneles (libros, notas, editor), editor de texto
enriquecido propio sobre bloques, lienzo híbrido flujo/libre con zoom
25–400 %, arrastre, anclaje, guías, selección múltiple y alineación.
Accesibilidad declarada **parcial** por el propio proyecto.

## 7. Rendimiento declarado por el original

`README.md` del original (release, Xvfb 1440×900, 11/11/2026): 10 000 notas en
4,95 s; índice 2,71 s; búsqueda FTS 46 ms; layout de 500 bloques 0,13 ms;
arranque en caliente 190 ms; arranque en frío bajo Xvfb 1,19 s. No se pudieron
reproducir esos números en esta VM de 1 vCPU antes de la migración; se usan
como referencia y se remiden en `docs/PERFORMANCE.md` cuando es posible.

## 8. Clasificación funcional

El inventario completo con la clasificación pedida (completamente
implementada, parcial, incorrecta, simulada, documentada pero inexistente,
obsoleta, necesitada de rediseño) está en
[`FEATURE_PARITY.md`](FEATURE_PARITY.md). Resumen de la auditoría:

- La mayoría de sistemas del original están **completamente implementados**
  y probados, con tres excepciones reconocidas: accesibilidad (parcial),
  empaquetado (parcial) y vista web (solo con feature `webkit`).
- No se encontraron funcionalidades simuladas ni documentadas-inexistentes en
  el código auditado; sí varias limitaciones declaradas con honestidad.
- Áreas que la migración C debía rediseñar: runtime de plugins (WASM→ABI C y
  Lua), culling del lienzo (índice espacial), y build (Cargo→Meson/Ninja).

## 9. Discrepancias documentación ↔ comportamiento

- El README original se describe como beta con 1.0 en pausa (D-034), mientras
  el tracker marca todas las etapas base como completadas: es una decisión de
  producto, no una discrepancia técnica.
- La vista web «funciona» solo cuando se compila con la feature `webkit`; en
  el build por defecto es una tarjeta. Se mantiene esa distinción en C.
