# Estado de implementación

Actualizado: 2026-12-09.

## Resumen

La migración a C está en marcha con una base sólida y funcional. El binario
`folio` compila sin Rust, abre bóvedas reales del formato original, muestra y
edita notas en un lienzo propio, y pasa 7 suites de pruebas (unitarias, de
integración y adversariales) más ASan/UBSan.

## Hecho y verificado

- Build Meson/Ninja sin Cargo; advertencias estrictas.
- Modelo de nota completo con round-trip JSON y campos desconocidos
  preservados (prueba unitaria).
- Bóveda, libros, notas, escritura atómica, bloqueo, papelera, versiones,
  claves de orden fraccional, índice FTS5 y búsqueda (prueba de integración).
- Geometría del lienzo: viewport, zoom anclado, fit, hit-test, snapping,
  recomposición, índice espacial y culling (11 pruebas).
- BLAKE3 validado contra vectores independientes; importación de assets
  deduplicada.
- Markdown → nota con estilos, listas, checklist, código y marcas en línea.
- Lienzo GTK: dibujo de texto/tabla/imagen/dibujo/web/plugin, zoom 25–400 %,
  pan, marquee, selección múltiple, arrastre, anclaje de bloques de flujo,
  redimensionado, guías, alineación, undo/redo, autosave.
- Editor inline de texto enriquecido sobre GtkTextView.
- Editor modal de dibujo con color, grosor, borrador y deshacer.
- Vista web viva con WebKitGTK 6.0 (motor verificado en Xvfb).
- Plugins: ABI C con ejemplos (contador, progreso, reloj) y Lua sandbox con
  ejemplo; plugins rotos no bloquean a los demás.
- Preferencias y persistencia XDG (config + estado).
- Exportación Markdown/HTML/PDF y CLI (vault init, doctor, index, search,
  export).
- Documentación, banco de mediciones y sistema de revisión visual.
- Integración real con Junie (JetBrains) para revisión visual, con correcciones de UX aplicadas (contraste, estados vacíos, selección de libro, accesibilidad de la barra).
- Prueba gráfica end-to-end en Xvfb: editar el título, comprobar el autosave en el JSON, abrir Preferencias, cerrar con Escape, salir con Ctrl+Q, verificar `state.json` y ausencia de procesos huérfanos.
- Endurecimiento de la vista web: permisos denegados, ventanas y descargas no soportadas ignoradas, sin acceso a archivos locales, datos de sesión limpiados y vista destruida al cerrar.
- Empaquetado instalable: `.desktop`, icono SVG, página man y reglas de instalación verificadas con `meson install --destdir`.
- Cifrado de bóveda compatible: desbloqueo con contraseña, lectura/escritura
  transparente, cifrar/descifrar en sitio y CLI; probado con una bóveda real
  creada por el Rust original y verificada de vuelta por el Rust.

## Aislamiento de plugins nativos

- `folio-plugin-host`: proceso auxiliar que carga el `.so` y aplica límites
  (AS 256 MB, NOFILE 32, NPROC 16, FSIZE 8 MB, backstop de CPU de 1 h), entorno
  limpio, descriptores cerrados, señales/máscaras/`umask`/dumpable reseteados,
  capacidades vaciadas, **Landlock** (lectura de librerías, fuentes y su
  directorio, caché de fuentes del sistema; sin escritura; TCP solo con
  permiso `network`) y **seccomp** (sin señales a otros procesos, `ptrace`,
  `process_vm_*`, `pidfd_*`, `io_uring`, montajes, `execve`, `setsid`; sin
  `socket()` cuando no hay permiso de red, lo que cierra UDP y sockets Unix).
- Protocolo versionado por socketpair: JSON con cabecera de longitud y blob
  binario para los píxeles; el plugin nunca ve X11, la bóveda ni las notas.
- Worker persistente por plugin (reutiliza dlopen y fuentes). El padre vigila
  la CPU **en vuelo** muestreando el árbol de procesos cada 100 ms, con
  presupuestos por tipo (2 s interactivo, 10 s inicialización, 60 s largo) y
  deadline de pared; un cuelgue, crash, exceso de CPU o agotamiento de memoria
  se convierte en error, se mata el grupo de procesos y el worker se reinicia.
  Primera pintura con texto: ~0,3 s medidos (antes ~5 s, dominados por el
  reescaneo de fuentes al no poder usar la caché del sistema bajo Landlock);
  después, milisegundos.
- En la UI el render de plugins aislados es asíncrono: el lienzo muestra
  «Cargando plugin…» y se repinta al llegar el resultado, así que escribir,
  dibujar, desplazarse o cambiar de nota nunca espera al plugin.
- Pruebas en `tests/integration/test_isolation.c`: cuelgue, crash, asignación
  sin límite, lectura de bóveda, TCP, UDP, sockets Unix, señales, `exec`, X11,
  `/proc`, descriptores heredados, CPU finita y de descendientes, cancelación,
  render asíncrono y un host falso con tramas malformadas.

## Fase II completada en esta sesión

- **BIP39**: frase de 24 palabras al cifrar (`vault init --encrypt`,
  `vault encrypt`), recuperación en el diálogo de desbloqueo y
  `folio vault recovery`. Verificado en ambos sentidos con el Rust original.
- **Papelera visible**: listar, restaurar y purgar desde la UI y la API;
  metadatos compatibles con Rust (cifrados si la bóveda lo está); purga que no
  sigue symlinks; contención de rutas.
- **Editor de tablas**: rejilla de celdas, añadir/eliminar filas y columnas,
  encabezado; las celdas no tocadas conservan sus párrafos y campos.
- **Portapapeles y DnD**: Ctrl+V pega imágenes del portapapeles (textura o
  lista de archivos), se aceptan texturas soltadas y los archivos soltados se
  importan directamente (antes se reabría un diálogo). Notas arrastrables
  para reordenar y mover entre libros.
- **Multimedia**: reproductor interno de audio y vídeo con GtkMediaFile.
- **WASM**: wasm3 vendorizado (MIT), ABI original (`folio_api_version`,
  `folio_alloc`, `folio_handle`, `folio_result_ptr/len`, `memory` e imports de
  permisos), runtime nuevo por llamada con 64 MB de memoria y 20 M de gas,
  render de la UI declarativa.
- **Firma y permisos**: Ed25519 sobre un mensaje canónico que ata los bytes de
  entrada a id/versión/permisos; claves de confianza en la configuración;
  modo estricto; los permisos declarados solo se conceden con firma válida.
- **Accesibilidad del lienzo**: etiqueta y descripción accesibles, anuncios
  AT-SPI de la selección y navegación por teclado existente.
- **Comparación perceptual**: SSIM, PHASH y DSSIM en `visual_review.py`.
- **Rendimiento**: benchmark de 100/1000/5000/10000 bloques con pan, zoom,
  hit-test y RSS; soak de 300 ciclos de bóveda; soak de WebKit con el árbol de
  procesos.
- **Adversariales**: kill -9 durante guardado; auditoría adversarial de
  Junie con 8 hallazgos, todos corregidos (purga con symlinks, contención de
  rutas, `memory.grow` en WASM, TOCTOU de firma, días de purga, recuperación
  sin `recovery_hash`, celdas de tabla intactas, árbol de procesos del soak).
- **Pruebas gráficas**: operaciones reales sobre el lienzo (selección,
  alineación, zoom, undo/redo, borrado, persistencia de texto/tabla/dibujo) y
  ciclos de WebKit dentro de `meson test`.

## Pendiente (priorizado)

- Watcher de cambios externos, journal de operaciones y backups por política.
- Mapeo completo e interactivo de todos los nodos `UiNode` de WASM (hoy se
  dibujan; los eventos solo llegan por activación).
- AT-SPI por bloque del lienzo (hoy es un nodo accesible con anuncios).
- Paquete de distro (deb/pacman/flatpak); la instalación Meson ya está
  verificada.
- Fuzz formal con libFuzzer y carreras de concurrencia dirigidas.

## Siguiente paso

Continuar la cola de pendientes por el watcher de cambios externos y los
backups; después WASM interactivo, AT-SPI por bloque y el paquete de distro.

## Reanudar

```sh
meson setup build && ninja -C build && meson test -C build
```
Lee `PROJECT_STATE.md` y este archivo. El original está intacto en
`/root/Develop/Rust/Notas` para comparar comportamiento.
