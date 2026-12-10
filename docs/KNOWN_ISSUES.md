# Problemas conocidos

Severidad: **alta** (pierde datos o impide usar la app), **media** (funciona
con limitación), **baja** (cosmético o deuda).

## Altas

Ninguna conocida en los escenarios cubiertos: no hay fugas definitivas
propias, ni errores de ASan/UBSan, ni pérdida de datos en las pruebas.

## Medias

> La sección «Fase II» del final sustituye las entradas que ya se resolvieron.

- **Plugins WASM del original no se ejecutan.** Se sustituyen por ABI C y Lua
  (D-004). Un bloque `plugin` de un plugin WASM muestra el aviso de plugin no
  disponible.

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

- **Aislamiento de plugins nativos C**: corren en `folio-plugin-host` con
  Landlock, seccomp, capacidades vaciadas, límites y supervisión de CPU y
  tiempo (D-020, D-021). El `.so` se carga dentro de ese auxiliar: un plugin
  malicioso puede atacar a su propio host, pero no a Folio ni a la bóveda, y
  la firma acredita procedencia, no comportamiento.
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
- **Watcher**: en este contenedor no quedan instancias de inotify disponibles
  (EMFILE), así que se usa la reserva de sondeo de metadatos (cada ~500 ms); en
  un escritorio normal la ruta inotify es la activa.
- **Copias de seguridad**: los snapshots usan hardlinks cuando el sistema de
  archivos lo permite; una escritura en sitio sobre el original también
  afectaría a la copia (la verificación lo detecta). La restauración siempre va
  a una carpeta nueva.
