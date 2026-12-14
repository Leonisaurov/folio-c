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
- La accesibilidad AT-SPI se expone por bloque visible (ver «Fase II»); los
  bloques fuera de pantalla no aparecen hasta hacerse visibles.
- El coste de WebKit sin abrir ninguna vista web se redujo con carga
  diferida (`dlopen` en el primer uso, sin `DT_NEEDED`): −15 MB de
  RSS/PSS medidos en el árbol (antes ~36 MB estimados con enlace directo).
  Al abrir una vista web se paga el coste completo de la biblioteca y su
  proceso hijo, como antes.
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
- **Interacción de la UI WASM**: el host dibuja todos los nodos declarativos y
  botón/checkbox/slider son interactivos (evento `ui` con id y payload); el
  resto de nodos sigue siendo solo visual.
- **AT-SPI del lienzo**: una fila accesible por bloque visible (hasta 200);
  los bloques fuera de pantalla no se exponen hasta hacerse visibles.
- **Normalización BIP39**: se normalizan mayúsculas y todo el espacio en
  blanco Unicode; no se aplica NFKD completo (la lista inglesa es ASCII, así
  que solo afecta a separadores).
- **Editor de tablas**: edita texto plano por celda; los spans enriquecidos de
  una celda editada se simplifican a párrafos. Las celdas no editadas se
  conservan íntegras.
- **Duplicar una selección parcial de un grupo**: las copias quedan fuera
  del grupo (duplicar el grupo entero sí crea un grupo espejo nuevo).
- **Multimedia**: la reproducción depende de los plugins GStreamer del
  sistema; sin códecs, GtkMediaFile muestra su error.
- **Tema oscuro y plugins (resuelto en RC1 final)**: la ABI 2 entrega
  `FolioPluginTheme` (D-023) por IPC a nativos aislados, como
  `block.theme` en Lua y `folio_theme_*` en WASM; los ejemplos ya lo usan.
  Los plugins ABI 1 antiguos siguen funcionando con sus colores fijos
  históricos (compatibilidad), así que pueden verse claros en oscuro.
- **Empaquetado**: `.deb` reproducible (`tools/package.sh`) y PKGBUILD de Arch
  verificados; flatpak no incluido.
- **DnD de notas**: funciona dentro de la app (payload de texto); no hay
  negociación de contenido con otras aplicaciones.
- **Watcher**: en este contenedor no quedan instancias de inotify disponibles
  (EMFILE), así que se usa la reserva de sondeo de metadatos (cada ~500 ms); en
  un escritorio normal la ruta inotify es la activa.
- **Copias de seguridad**: los snapshots usan hardlinks cuando el sistema de
  archivos lo permite; una escritura en sitio sobre el original también
  afectaría a la copia (la verificación lo detecta). La restauración siempre va
  a una carpeta nueva.

## Folio C 2.0 experimental (2026-12-14)

Estos son límites y áreas sin validación suficiente; no se deben interpretar
como aprobación del formato ni de una release.

- **Alta de alcance / bloqueante de aceptación**: solo una `FDocumentRegion`
  interactiva; no hay creación/movimiento conjunto de múltiples regiones,
  alineación, distribución ni navegación entre ellas.
- **Media**: selector de archivos y DnD de imagen no están cubiertos por la E2E
  de composición; la prueba MIME-only cubre bytes PNG que este GDK anuncia
  también como `GDK_TYPE_TEXTURE`, no proveedores externos arbitrarios.
- **Media**: cambios del editor pueden simplificar marcas de formato; clipboard
  enriquecido con spans, enlaces y colores no tiene prueba de round-trip.
- **Media**: bidi mixto entre fragmentos, emoji/caracteres combinantes, IME con
  un float activo y selección tras dividir/combinar el párrafo ancla necesitan
  fixtures específicos.
- **Media**: compatibilidad funcional de lectura-edición-escritura con Folio
  Rust 1.0.2 no está demostrada. Solo se usaron bóvedas sintéticas en estas
  pruebas; no se tocó una bóveda personal ni el árbol Rust.
- **Media**: faltan layouts reales (vertical, horizontal, scroll y libre),
  dibujo integrado, WebKit/multimedia en flujo, plugins dentro de regiones,
  fondos por región y política configurable de retención.
- **Media**: no hay benchmark comparable por operación frente a 1.0.2 ni
  métricas p95/p99 de input-to-display; el objetivo de `16.67 ms` interactivos
  sigue pendiente. Las ejecuciones actuales miden tests/composición inicial,
  no garantizan fluidez por carácter.
- **Baja de cobertura**: los casos nuevos pasan release y ASan/UBSan; LSan está
  desactivado por la restricción `ptrace`. Las auditorías adversariales amplias
  de Junie agotaron el límite de pasos y no produjeron un informe final.
