# Folio C 2.0 — Cola persistente de trabajo

Base acordada: rama `develop/document-canvas`, commit
`d6722973f2b88c4f5eef0f65e062f61330e0418b`, con
`v1.0.2` y el proyecto Rust protegidos. Esta cola continúa abierta entre
entregas; un commit o un prototipo no es criterio de terminación. Solo se usan
bóvedas/copias sintéticas para pruebas de migración, nunca datos personales.

## Hitos en orden de dependencia

| # | Hito | Estado | Puerta de salida |
|---|---|---|---|
| 0 | Recuperar el estado y auditar lo ya hecho | Hecho en la línea base | No repetir la auditoría; conservar H1–H10 y capturas previas como evidencia histórica |
| 1 | Modelo lógico, anclajes, regiones, composición y compatibilidad | Parcial | Validar IDs/ciclos/referencias; definir downgrade seguro y comprobar lectores/escritores antiguos con fixtures sintéticos |
| 2 | Compositor de líneas Pango con exclusiones | Parcial | El motor y sus pruebas existen; resolver bidi mixto al cruzar fragmentos, conectar al árbol y tener una única geometría en reposo y edición |
| 3 | Escritura y selección continuas | Pendiente | Enter, navegación entre párrafos, rangos amplios, objetos anclados, clipboard, IME, formato, undo/redo e inserciones sin abandonar el documento |
| 4 | Imagen como primer objeto de composición | Pendiente | Demo 1: insertar en medio, flotante ambos lados, redimensionar, ancho completo y continuar escribiendo con reflujo visible |
| 5 | Contrato genérico y objetos heterogéneos | Pendiente | Demo 2: imagen, dibujo, tabla, web, multimedia y plugin usan modos comunes; resize invalida localmente |
| 6 | Regiones espaciales y navegación inteligente | Pendiente | Demo 3, H9: tres regiones, mover/redimensionar/duplicar/alinear/encuadrar, coordenadas negativas y restaurar viewport |
| 7 | Árbol reutilizable de layouts | Pendiente | Demo 4: vertical, horizontal, scroll con clipping real y libre; anidamiento, límites, referencias, profundidad/ciclos |
| 8 | Dibujo incrustado y libre | Pendiente | Demo 5: lienzo editable, coordenadas/zoom/clipping, pincel/borrador, selección, undo y persistencia sin mezclar world/local |
| 9 | Web, multimedia y plugins integrados | Pendiente | Widgets/superficies con foco, scroll, visibilidad, clipping, escalado, lazy load y liberación; seguridad/firmas/permisos sin X11 |
| 10 | Herramientas contextuales y fondos | Pendiente | Demo 6: UI limpia sin selección; controles por tipo en overlay que no roban foco ni causan reflujo; fondos con historial |
| 11 | Persistencia, compatibilidad, rendimiento, auditoría y entrega | Pendiente | Demo 7 guardar/cerrar/reabrir; tests normales/sanitizados completos, migración desde versiones antiguas, benchmarks comparables, Junie adversarial, capturas/vídeo y paquete de desarrollo aislado |

## Estado implementado en la primera continuación

- Contrato `FComposition` común opcional por bloque, separado del placement
  legado, con modos, posición, restricciones, capa, margen y anclaje por
  bloque/párrafo/offset UTF-8.
- Modelo persistente `FDocumentRegion` con geometría de mundo, auto-altura,
  márgenes, padding, miembros, fondo, bloqueo y orden; el round-trip C se
  prueba con datos sintéticos y validación de referencias.
- Geometría de línea que resta intervalos de exclusión fusionados y compositor
  Pango que compone fragmentos con rangos de bytes, atributos, carets y
  rectángulos de selección; pruebas con texto UTF-8, RTL y exclusiones.
- Los lectores rechazan schemas/arrays de bloques no soportados, limitan
  regiones/tablas/bytes y preservan contenido complejo no interpretable como
  raw; no se truncan silenciosamente notas malformadas o excesivas.
- El historial crea snapshots antes de reemplazar notas y no poda versiones
  automáticamente; los fallos al preparar la protección abortan el guardado.
- Suites completas release y ASan/UBSan: 20/20 en ambas configuraciones.
- Los subsistemas de canvas/editor/render existentes aún no consumen estas
  estructuras. No hay demostración gráfica Folio 2.0, integración de imágenes,
  compatibilidad Rust bidireccional ni medida de rendimiento de este motor.
  Pango conserva direction/cluster base, pero el contexto de bidi mixto entre
  fragmentos aún no se preserva.

## Próxima acción concreta

Integrar `FComposition`/`FDocumentRegion` en `src/ui/canvas.c`,
`src/render/text.c` y `src/ui/editor.c` con una prueba gráfica que compare
caret, selección y fragmentos antes/durante la edición. Mantener el editor GTK
nativo para IME, accesibilidad, portapapeles y formato; no declarar ajuste real
hasta que reposo y edición compartan geometría. Incorporar imágenes por la
interfaz como primer objeto y rechazar un prototipo si provoca saltos visuales
al activar edición.

## Artefactos exigidos por cada hito visual

- Capturas reales individuales y ampliadas, comparativas antes/después, y
  secuencia real GIF/vídeo de interacciones; nunca imágenes sintéticas.
- Pruebas ejecutadas, mediciones de composición/reflujo/latencia/CPU/memoria,
  informe adversarial de Junie contrastado con reproducción y defectos
  corregidos/abiertos.
- Commit exacto, pasos para probar y paquete instalable de desarrollo aislado
  cuando el hito esté estable; nunca publicar encima de `v1.0.2`.