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

## Pendiente (priorizado)

1. Frase de recuperación BIP39.
2. Pegado de imágenes desde el portapapeles, editor de tablas y reproducción multimedia.
3. Compatibilidad WASM, firma y aislamiento de plugins.
3. Editor de tablas y barra de formato del editor.
4. Reproducción de audio/vídeo (o apertura externa documentada).
5. Arrastrar/mover/reordenar notas en la lista y «Mover a…».
6. Papelera visible y restauración.
7. Firma y permisos de plugins; aislamiento por proceso.
8. Watcher de cambios externos, journal de operaciones, backups por política.
9. Accesibilidad AT-SPI del lienzo.
10. Empaquetado e instalación reproducible.
11. Fuzz formal de parsers y kill -9 durante guardado.

## Siguiente paso

Pegado de imágenes desde el portapapeles (o la frase de recuperación BIP39);
añadir la prueba correspondiente y actualizar `FEATURE_PARITY.md`.

## Reanudar

```sh
meson setup build && ninja -C build && meson test -C build
```
Lee `PROJECT_STATE.md` y este archivo. El original está intacto en
`/root/Develop/Rust/Notas` para comparar comportamiento.
