# Problemas conocidos

Severidad: **alta** (pierde datos o impide usar la app), **media** (funciona
con limitación), **baja** (cosmético o deuda).

## Altas

Ninguna conocida en los escenarios cubiertos: no hay fugas definitivas
propias, ni errores de ASan/UBSan, ni pérdida de datos en las pruebas.

## Medias

- **Frase de recuperación pendiente.** Las bóvedas cifradas se abren con
  contraseña, pero aún no se genera/acepta la frase BIP39 de 24 palabras.
- **Plugins WASM del original no se ejecutan.** Se sustituyen por ABI C y Lua
  (D-004). Un bloque `plugin` de un plugin WASM muestra el aviso de plugin no
  disponible.
- **Plugins C de confianza.** Un `.so` defectuoso puede tumbar la app (D-006);
  los Lua están limitados y contenidos.
- **Firma y permisos de plugins no aplicados.** El manifiesto los declara,
  pero el host no verifica firmas ni aplica la lista de permisos.
- **Sin reproducción de audio/vídeo.** Se muestran y se abren externamente.
- **Editor de tablas ausente.** Las tablas se dibujan pero no se editan en el lienzo.
- **Pegar imágenes desde el portapapeles no implementado.** Importar desde
  archivo y arrastrar y soltar sí funcionan.
- **Reordenar/mover notas desde la UI pendiente.** El repositorio ya lo soporta.
- **Papelera visible/restauración pendiente.** Borrar mueve a `.folio/trash`.

## Bajas

- Al cambiar el texto de una edición se pierden los enlaces y colores por span
  que el editor inline no sabe representar; si el texto no cambia se conservan
  intactos.
- La accesibilidad AT-SPI del lienzo (dibujado con Cairo) no está expuesta.
- El RSS con WebKit enlazado es ~36 MB mayor incluso sin vistas web (D-012).
- El arranque en Xvfb/llvmpipe tarda ~3,4 s, dominado por GTK/Mesa; en un
  escritorio real con GPU no aplica.
- La vista web usa el contexto por defecto de WebKitGTK (no hay gestor de
  datos efímero ni permisos denegados como en el original): no abrir contenido
  remoto no confiable hasta endurecerlo.
- `scripts/capture.sh` necesita `WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1`
  solo dentro de este contenedor (bubblewrap no puede crear namespaces).

## Fase II (2026-12-09)

- **Aislamiento de plugins nativos C**: comparten el proceso y tienen toda la
  autoridad del proceso (D-006). Mitigación actual: firma Ed25519, permisos
  solo con firma válida y `FOLIO_REQUIRE_SIGNED_PLUGINS`. Los plugins WASM sí
  están limitados (sin WASI, 64 MB, 20 M de gas, imports de permisos). El
  aislamiento por proceso de los nativos no está implementado.
- **Interacción de la UI WASM**: el host dibuja todos los nodos declarativos
  (columna, fila, etiqueta, encabezado, botón, checkbox, slider, progreso,
  separador, espaciador, tabla, gráfico y diagrama), pero los eventos solo
  llegan por activación del bloque; botones/checkbox/slider no son
  interactivos individualmente.
- **AT-SPI del lienzo**: es un único nodo accesible (etiqueta, descripción y
  anuncios de selección). Los bloques no son objetos accesibles individuales.
- **Normalización BIP39**: se normalizan mayúsculas y todo el espacio en
  blanco Unicode; no se aplica NFKD completo (la lista inglesa es ASCII, así
  que solo afecta a separadores).
- **Editor de tablas**: edita texto plano por celda; los spans enriquecidos de
  una celda editada se simplifican a párrafos. Las celdas no editadas se
  conservan íntegras.
- **Multimedia**: la reproducción depende de los plugins GStreamer del
  sistema; sin códecs, GtkMediaFile muestra su error.
- **Empaquetado**: la instalación Meson (binario, .desktop, icono, man) está
  verificada; no hay paquete de distro.
- **DnD de notas**: funciona dentro de la app (payload de texto); no hay
  negociación de contenido con otras aplicaciones.
