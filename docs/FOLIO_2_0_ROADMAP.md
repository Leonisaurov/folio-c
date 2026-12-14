# Folio C 2.0 — Cola persistente de trabajo

Base acordada: rama `develop/document-canvas`, commit
`d6722973f2b88c4f5eef0f65e062f61330e0418b`, con
`v1.0.2` y el proyecto Rust protegidos. Esta cola continúa abierta entre
entregas; un commit o un prototipo no es criterio de terminación. Solo se usan
bóvedas/copias sintéticas para pruebas de migración, nunca datos personales.
El commit de fundamentos ya conservado es
`48c540c1ee23b6a8d9301c3ba12a14bfa35601fe`; la última integración conocida al
recuperar fue `26dc47773c11fdf0ce94cfd24deb19019d1c8a73`.
La etiqueta anotada `v1.0.2` tiene objeto `8bd5a38296cec87571c7f94b4a3da5652ae3df78`
y apunta al commit estable `1c4204bad8c7a9049b64c99239b2474c58fda619`.
HEAD local/remoto comprobado al continuar esta cola: ambos en
`847fbbd0d269de0c3ab1a15d9f0ab73740dcc1cf` (`develop/document-canvas`).
Checkpoint inicial del motor de layouts: `cbea21d` (`feat: add nested
container layouts`); hito parcial, no condición de cierre de la cola.

## Hitos en orden de dependencia

| # | Hito | Estado | Puerta de salida |
|---|---|---|---|
| 0 | Recuperar el estado y auditar lo ya hecho | Hecho en la línea base | No repetir la auditoría; conservar H1–H10 y capturas previas como evidencia histórica |
| 1 | Modelo lógico, anclajes, regiones, composición y compatibilidad | Parcial | Validar IDs/ciclos/referencias; definir downgrade seguro y comprobar lectores/escritores antiguos con fixtures sintéticos |
| 2 | Compositor de líneas Pango con exclusiones | Parcial | Las exclusiones alimentan medida, dibujo y hit-test; los contextos Pango ya no reenvuelven por zoom y una E2E compara líneas al reabrir; bidi mixto e invalidación incremental pendientes |
| 3 | Escritura y selección continuas | Parcial | Un GtkTextBuffer, selección continua a través de un float y copia/pegado byte-a-byte verificados; faltan spans enriquecidos en clipboard, IME extremo, Unicode/graphemes y bidi mixto |
| 4 | Imagen como primer objeto de composición | Parcial | UI real: pegado en caret, MIME `image/png`, floats, ancho completo, mover/redimensionar, reflujo y round-trip; selector de archivos/DnD y auditoría amplia de los fixes pendientes |
| 5 | Contrato genérico y objetos heterogéneos | Parcial | El modelo y `FLayout` ya admiten contenedores comunes; faltan adaptadores y capacidades homogéneas para dibujo, tablas, web, multimedia y plugins |
| 6 | Regiones espaciales y navegación inteligente | Parcial | Varias regiones por membresía, creación/escritura, movimiento conjunto, asa de reflujo, copia/eliminación con undo, alineación/snapping, encuadre y viewport reabierto están implementados; faltan trackpad físico, distribución y auditoría H9 completa |
| 7 | Árbol reutilizable de layouts | Parcial | Motor vertical/horizontal/scroll/libre, anidamiento, clips, hit-test, límites y persistencia inicial; faltan extracción, movimiento entre contenedores, reordenamiento y controles de restricciones |
| 8 | Dibujo incrustado y libre | Pendiente | Demo 5: lienzo editable, coordenadas/zoom/clipping, pincel/borrador, selección, undo y persistencia sin mezclar world/local |
| 9 | Web, multimedia y plugins integrados | Pendiente | Widgets/superficies con foco, scroll, visibilidad, clipping, escalado, lazy load y liberación; seguridad/firmas/permisos sin X11 |
| 10 | Herramientas contextuales y fondos | Parcial | Modos de imagen aparecen solo con objeto seleccionado y no alteran layout; faltan controles de overlay completos, fondos con historial y revisión ergonómica |
| 11 | Persistencia, compatibilidad, rendimiento, auditoría y entrega | Parcial | Release y ASan/UBSan pasan 22/22; faltan compatibilidad Rust/fixtures, LSan, benchmarks equivalentes con 1.0.2, auditoría amplia, vídeo y paquete aislado |

## Recuperación y checkpoint de continuidad (2026-12-14)

- Se confirmó `develop/document-canvas` en `26dc477`; al recuperar había 29
  archivos trackeados modificados y evidencias/reportes previos sin seguimiento.
  No había stashes ni worktrees adicionales. Se preservó todo ese trabajo; el
  árbol Rust no se abrió ni modificó.
- `origin` solo tenía `master` en `1c4204b` al recuperar; después se creó
  `origin/develop/document-canvas` con push normal. La etiqueta `v1.0.2` no se
  modificó. El checkpoint funcional quedó en
  `7e433fcdf3ba7f8313782774642d0f4ce5e0484c` y está registrado en
  `docs/FOLIO_2_0_HANDOFF.md`.
- El cambio de zoom se mantuvo fuera de la composición Pango: el test y la E2E
  a 80.4 % confirman los mismos conteos de líneas en medida/dibujo.
- La E2E real ahora lee texto desde un segundo cliente GTK, selecciona/copia una
  frase completa antes y después del float, pega el mismo texto y compara el
  portapapeles con el sufijo persistido. La imagen `image/png` MIME-only se
  inserta, ancla y sobrevive a cierre/reapertura.
- Capturas reales, logs y selección sintética de la última ejecución correcta:
  `artifacts/visual/folio-c-2-e2e-full-selection-2026-12-14/`. Los reportes
  Junie de esta sesión están en `artifacts/reviews/`; dos auditorías amplias
  agotaron el límite de pasos y no se contabilizan como conclusiones.
- Suite completa: release `21/21`; ASan/UBSan `21/21` (`ASAN_OPTIONS=detect_leaks=0`).
  LeakSanitizer no se ejecutó por la restricción ptrace conocida.

## Estado implementado en el checkpoint de fundamentos (2026-12-11, histórico)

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
- En ese checkpoint, canvas/render usaban la región y Pango para texto sin
  exclusiones; `GtkTextView` conservaba edición nativa. El límite de imagen
  descrito allí quedó superado por el hito visual posterior; bidi mixto entre
  fragmentos continúa pendiente.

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
- Límites de aquel checkpoint: aún no se conectaban anclajes de imagen ni
  exclusiones al renderer. Ese estado queda superado por el hito posterior de
  composición enriquecida descrito a continuación; siguen pendientes las
  múltiples regiones interactivas.

## Hito de composición enriquecida con imágenes (2026-12-12)

- Pegado real de una textura GDK desde el editor GTK crea un bloque de imagen
  anclado al bloque/párrafo/offset UTF-8 del caret. Una marca `GtkTextMark`
  mantiene el anclaje al insertar, borrar o dividir texto y sincroniza su nueva
  posición al confirmar; borrar el bloque ancla convierte el objeto en libre
  usando su última geometría, sin referencia huérfana.
- `FLayout` coloca flotantes a izquierda/derecha junto al párrafo anclado,
  añade objetos de ancho completo como filas de flujo, limita desplazamientos
  laterales a la región y conserva el flujo de fallback si una referencia no
  puede resolverse. El texto usa el mismo conjunto de exclusiones en medición,
  dibujo, hit-test y edición activa.
- La vista nativa `GtkTextView` y su buffer se conservan para Unicode, IME,
  formato, atajos y portapapeles. Durante el ajuste se oculta la superficie
  rectangular, pero el canvas dibuja los fragmentos Pango, cursor y selección;
  los clicks y arrastres se traducen a posiciones de cursor válidas.
- Controles de composición aparecen al seleccionar el objeto. La prueba Xvfb
  usa una imagen de una captura real y eventos de teclado/ratón para pegar,
  escribir, seleccionar, cambiar de lado, usar ancho completo, redimensionar,
  mover, cambiar el ancho de región, guardar, cerrar y reabrir.
- Evidencia individual de la ventana Folio (nominal `1280×820`; la reapertura
  registrada mide `1270×810`) y GIF real en
  `artifacts/visual/region-image-integration/`:
  `image-floating-left.png`, `image-floating-right-restored.png`,
  `image-full-width.png`, `image-floating-right-editing.png`,
  `image-selected.png`, `image-unselected.png`,
  `image-writing-selection.gif`, `image-resize-move-reflow.gif` y
  `region-note-after-reopen.png`.
- Verificación del hito: `20/20` suites release y `20/20` ASan/UBSan; la E2E
  gráfica del conjunto completo tarda `116.02 s` release y `109.71 s` sanitizada.
  LeakSanitizer
  continúa deshabilitado (`detect_leaks=0`) por la restricción conocida de
  `ptrace`; no se presenta esa opción como prueba de fugas.
- Composición Pango de `6000 B` con dos exclusiones, 30 reconstrucciones:
  release p50/p95/p99 `111/209/320 ms`; ASan/UBSan `140/481/655 ms`. Es coste de
  composición completa, no una operación incremental, y no cumple el presupuesto
  interactivo de `16.67 ms`. El test separado compone `36 000 B` sin exclusiones
  en `0.182 s` release y `0.216 s` ASan/UBSan.
- Log del canvas release: `222` frames, coste CPU draw p50/p95/p99
  `0.610/7.479/19.494 ms` (`3/222` superan `16.67 ms`); layout p50/p95/p99
  `0.327/3.519/5.034 ms`.
  El logger termina
  en Cairo y no mide composición de pantalla ni latencia entrada-presentación.
- Se corrigió una firma incompatible con `GtkTextBuffer::mark-set`, detectada
  por ASan en el arranque real de Folio. Junie Lite completó la revisión
  independiente de las 13 capturas; el informe identifica un positivo visual y
  tres riesgos COD. Los fixes de clamp, anclaje secuencial y mark-set llegaron
  después del informe, por lo que requieren una segunda revisión. Véase
  `docs/VISUAL_REVIEW.md`.

## Próxima acción concreta

Completar extracción, movimiento entre contenedores y reordenamiento de
miembros desde la UI, además de controles sencillos para restricciones, tamaños,
padding y espaciado. Después extender el contrato común a dibujo, tablas, web,
multimedia y plugins; el motor básico y sus cuatro tipos ya tienen pruebas, pero
la E2E heterogénea, trackpad físico, distribución espacial, navegación H9 y
auditorías siguen pendientes.

Luego continúan selector de archivos/DnD, formatos enriquecidos de clipboard,
Unicode/IME/bidi, compatibilidad Rust, layouts, dibujo, web/multimedia/plugins,
herramientas contextuales, fondos, rendimiento comparable, auditoría adversarial
amplia y paquete de desarrollo aislado. Véase la cola completa de
`docs/FOLIO_2_0_HANDOFF.md`.

## Hito de regiones y navegación (2026-12-14)

- Composición por membresía de `FDocumentRegion`, layouts y alturas cacheados
  por región, hit-test en coordenadas mundiales y contenido libre sin membresía.
  Escritura o resize invalida la región afectada y conserva las vecinas.
- Acciones gráficas para crear junto a la región activa o bajo el puntero,
  moverla con sus miembros, redimensionar con asa, duplicar sin IDs/referencias
  compartidos, eliminar con undo, alinear por borde, navegar y encuadrar selección,
  región, documento principal y canvas completo.
- E2E de Xvfb con eventos reales: tres regiones, texto libre e imagen, drag de
  snapping, reflujo, duplicación, guardado y reapertura; cuatro regiones en el
  resultado por incluir la copia. Artefactos en
  `artifacts/visual/folio2-spatial/iteration-11/`.
- Timing de 562 frames: composición incremental p50/p95/p99
  `0.202/2.842/8.264 ms`; el frame total p99 es `19.751 ms` y zoom
  evento→fin de draw `85.464 ms`, así que rendimiento sigue parcial. Presentación
  del compositor no medida; no se compara con `v1.0.2` sin E2E equivalente.
- Release y ASan/UBSan: `21/21`; LSan sigue pendiente con `detect_leaks=0`.

## Hito inicial del motor de contenedores (2026-12-14, parcial)

- `FBlock` persiste layouts vertical/horizontal/libre/scroll, scroll vertical,
  horizontal o ambos, miembros ordenados, alineación, padding, gap y clipping.
  `FComposition.flex` distribuye espacio con mínimos y máximos.
- `src/layout/container_layout.c` y `.h` separan el árbol del canvas: medición,
  dimensiones preferidas/restringidas, anidamiento, scroll con clip, hit-test,
  visibilidad y límites de profundidad/recursos. El modelo rechaza ciclos,
  múltiples padres, IDs/referencias ausentes y geometría inválida.
- `FLayout` incluye miembros anidados y las regiones expanden raíces a sus hijos.
  Cairo, hit-test, marquee y snapping respetan el clip. El menú GTK crea un
  contenedor, envuelve selección compatible o cambia el layout seleccionado;
  undo/redo y duplicación profunda independiente se prueban en `canvas_ops`.
- Suites completas release y ASan/UBSan: `22/22`; `e2e_ui` tomó `129.02 s` y
  `129.75 s` respectivamente. Ambas se ejecutaron sin `tcr` porque no está
  instalado. LSan no se ejecutó (`detect_leaks=0`).
- No se generaron capturas/GIF de la demostración heterogénea obligatoria ni se
  validó trackpad físico. Faltan extracción, mover entre contenedores, ordenar
  miembros y controles contextuales de propiedades.

## Artefactos exigidos por cada hito visual

- Capturas reales individuales y ampliadas, comparativas antes/después, y
  secuencia real GIF/vídeo de interacciones; nunca imágenes sintéticas.
- Pruebas ejecutadas, mediciones de composición/reflujo/latencia/CPU/memoria,
  informe adversarial de Junie contrastado con reproducción y defectos
  corregidos/abiertos.
- Commit exacto, pasos para probar y paquete instalable de desarrollo aislado
  cuando el hito esté estable; nunca publicar encima de `v1.0.2`.