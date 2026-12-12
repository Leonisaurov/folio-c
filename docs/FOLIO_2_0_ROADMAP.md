# Folio C 2.0 — Cola persistente de trabajo

Base acordada: rama `develop/document-canvas`, commit
`d6722973f2b88c4f5eef0f65e062f61330e0418b`, con
`v1.0.2` y el proyecto Rust protegidos. Esta cola continúa abierta entre
entregas; un commit o un prototipo no es criterio de terminación. Solo se usan
bóvedas/copias sintéticas para pruebas de migración, nunca datos personales.
El commit de fundamentos ya conservado es
`48c540c1ee23b6a8d9301c3ba12a14bfa35601fe`.

## Hitos en orden de dependencia

| # | Hito | Estado | Puerta de salida |
|---|---|---|---|
| 0 | Recuperar el estado y auditar lo ya hecho | Hecho en la línea base | No repetir la auditoría; conservar H1–H10 y capturas previas como evidencia histórica |
| 1 | Modelo lógico, anclajes, regiones, composición y compatibilidad | Parcial | Validar IDs/ciclos/referencias; definir downgrade seguro y comprobar lectores/escritores antiguos con fixtures sintéticos |
| 2 | Compositor de líneas Pango con exclusiones | Parcial | Medición/render de párrafos conectados sin exclusiones; falta alimentar geometría de objetos a reposo/edición, bidi mixto entre fragmentos y caret compartido |
| 3 | Escritura y selección continuas | Parcial | Nota nueva abre editor GTK nativo en una región; párrafos, formato y cursor se conservan; falta continuidad lógica a través de objetos y selección amplia entre bloques |
| 4 | Imagen como primer objeto de composición | Pendiente | Demo 1: insertar en medio, flotante ambos lados, redimensionar, ancho completo y continuar escribiendo con reflujo visible |
| 5 | Contrato genérico y objetos heterogéneos | Pendiente | Demo 2: imagen, dibujo, tabla, web, multimedia y plugin usan modos comunes; resize invalida localmente |
| 6 | Regiones espaciales y navegación inteligente | Parcial | Una región inicial persistente puede cambiar de ancho con reflujo y encuadre; faltan múltiples regiones, movimiento, alineación y restauración del viewport |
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
- Los subsistemas de canvas/render usan la región y el compositor Pango para
  texto sin exclusiones; el `GtkTextView` conserva edición nativa y la escala
  tipográfica común. Aún no se usan exclusiones de imágenes ni `FComposition`
  para alterar el flujo visual; bidi mixto entre fragmentos sigue pendiente.

## Hito visible de integración (2026-12-12)

- Una nota nueva creada por el repositorio tiene una `FDocumentRegion` real,
  con el primer bloque miembro; canvas renderiza la superficie, encuadra sus
  límites y permite ajustar el ancho desde `Ancho −/+`. La anchura se guarda y
  reaparece al reabrir.
- `FLayout` conserva el origen y anchura de flujo de la región. Añadir/eliminar
  bloques actualiza membresías, y el cambio de ancho invalida mediciones y
  ejecuta reflujo de los bloques de flujo.
- `render/text.c` utiliza el compositor para medir sin exclusiones; el dibujo
  Cairo mantiene un `PangoLayout` equivalente para no reconstruir fragmentos en
  cada frame. `GtkTextView` sigue siendo el editor Unicode/IME y su tamaño
  tipográfico ya coincide con el render normal.
- Prueba gráfica Xvfb: crea nota desde UI, escribe tres párrafos, amplía la
  región de 768 a 848 px, guarda, cierra y vuelve a abrir; verifica texto y
  ancho persistidos. Capturas reales y GIF de reflujo en
  `artifacts/visual/region-integration/` (`region-width-reflow.gif`).
- Medición del compositor sin exclusiones: `36 000` bytes de texto con espacios
  en `0,190 s` release y `0,228 s` ASan/UBSan en esta VM; no sustituye las
  latencias pendientes de edición, resize con imágenes ni comparación con
  `v1.0.2`.
- Límites de este hito: no hay anclaje/insertar imagen en el cursor, ajuste
  alrededor de objetos, modos de `FComposition` en el renderer ni múltiples
  regiones interactivas. No se afirma todavía el hito de imagen.

## Próxima acción concreta

Investigar e implementar la primera inserción de imagen en el punto de cursor
manteniendo `GtkTextView` nativo; conectar anclajes y rectángulos de exclusión
del contrato común a la ruta de render y demostrar cómo se conserva la misma
geometría en edición. No presentar el ajuste flotante como hecho hasta que la
prueba visual incluya movimiento, reflujo, cursor y selección.

## Artefactos exigidos por cada hito visual

- Capturas reales individuales y ampliadas, comparativas antes/después, y
  secuencia real GIF/vídeo de interacciones; nunca imágenes sintéticas.
- Pruebas ejecutadas, mediciones de composición/reflujo/latencia/CPU/memoria,
  informe adversarial de Junie contrastado con reproducción y defectos
  corregidos/abiertos.
- Commit exacto, pasos para probar y paquete instalable de desarrollo aislado
  cuando el hito esté estable; nunca publicar encima de `v1.0.2`.