# Decisiones de la migración

Formato: D-NNN, fecha, decisión, motivo, consecuencias.

## D-001 · GTK4 como toolkit, lienzo propio en Cairo
2026-12-08. La app sigue siendo nativa X11 con GTK4 (biblioteca escrita en C,
interfaz C, accesibilidad/IME/portapapeles/Diálogos del escritorio), pero todo
el lienzo es propio: `GtkDrawingArea` + Cairo/Pango, con coordenadas,
eventos, culling y cachés gestionados por el proyecto. Motivo: máxima paridad
de producto con el original y mínimo riesgo; reescribir widgets en Xlib no
aporta al usuario. Consecuencia: el motor de renderizado propio es el del
lienzo; GTK aporta la ventana y los controles.

## D-002 · La bóveda JSON del original es el formato de la versión C
2026-12-08. Se leen y escriben los mismos `vault.toml`, `book.toml` y notas
schema 1, preservando campos desconocidos. Motivo: integridad de datos y
migración no destructiva. Consecuencia: no hay herramienta de migración de
datos porque no hace falta; los datos existentes se abren directamente.

## D-003 · No se inventan grupos de bloques
2026-12-08. «Agrupar/desagrupar» del encargo no existe en el modelo original
(`Placement` no guarda grupos). Se implementan selección múltiple y seis
alineaciones; agrupar requeriría un campo nuevo de esquema y una decisión de
producto. Consecuencia: documentado como pendiente de decisión.

## D-022 · Grupos persistentes como campo de primer nivel de la nota
2026-12-10 (fase RC1 final; sustituye a D-003). La decisión de producto se
tomó: sí hay grupos. Representación: `"groups":[{"id","block_ids"}]` en la
raíz de la nota, nunca dentro de `placement` (en Rust solo `Free` conserva
extras; un `group_id` en `flow` podría perderse al reescribir). El Rust
original conserva el campo vía `Note.extra` (flatten), así que la
compatibilidad bidireccional no pierde información. La membresía es por id
de bloque (inmune a `recompose`).

## D-004 · Plugins: ABI C nativa + Lua en lugar de WASM
2026-12-08. El original ejecuta componentes WASM (wasmi + WIT). La versión C
define una ABI C versionada (`include/folio/plugin.h`) y un segundo camino Lua
con UI declarativa y sandbox. Motivo: es implementable, verificable y cubre el
caso de uso (bloques extensibles) sin arrastrar un runtime de componentes.
Consecuencia: los plugins WASM del original no se ejecutan; el manifiesto y la
estructura de directorio se mantienen.

## D-005 · Lua embebido con límites
2026-12-08. Un `lua_State` por plugin, bibliotecas seguras, 32 MB de memoria y
límite de instrucciones por render/evento. Motivo: los plugins son código no
confiable y un bucle infinito no puede congelar la app. Consecuencia: se
documentan las bibliotecas disponibles; `io`, `os`, `debug` y `package` no
están expuestas.

## D-006 · Los plugins C son de confianza
2026-12-08. Un `.so` se carga en el proceso; un fallo nativo puede tumbar la
app. Motivo: aislamiento real exigiría procesos separados con IPC, fuera del
alcance de esta sesión. Consecuencia: se documenta explícitamente y el
aislamiento por proceso queda como pendiente. Los Lua sí están contenidos.

## D-007 · WebKitGTK 6.0 opcional y liberado al cerrar
2026-12-08. La vista web viva se compila si WebKitGTK 6.0 está disponible
(`-Dweb=disabled` la desactiva) y se destruye lógicamente al cerrar la vista o
cambiar de nota. Motivo: es el único motor maduro embebible con C/GTK y no
debe ser la base de la interfaz. Consecuencia: coste medido de ~36 MB de RSS
cuando se enlaza WebKit; optimización pendiente (D-012).

## D-008 · No se declara C más rápido sin medir
2026-12-08. Las comparaciones usan `benchmarks/measure.sh` con el mismo entorno
(Xvfb 1440×900, 1 vCPU). Resultado medido: el arranque es equivalente, C gana
en CPU en reposo y en tiempo de cierre, la memoria es similar (con WebKit
desactivado). La compilación sí es mucho más rápida. Ver `PERFORMANCE.md`.

## D-009 · Configuración XDG y estado separado
2026-12-08. `config.toml` es editable por el usuario; `state.json` es de la
app (ventana, última nota, viewport, colores). Motivo: no mezclar preferencias
con estado efímero y no reescribir toda la configuración por cada pan.
Consecuencia: dos archivos documentados.

## D-010 · Sin pool de hilos hasta demostrar beneficio
2026-12-08. La UI es de un solo hilo (GTK/X11); las operaciones pesadas se
miden antes de moverlas a hilos. En 1 vCPU no hay ganancia demostrada y sí
riesgo de carreras. Consecuencia: la reconstrucción del índice puede bloquear
brevemente con bóvedas enormes; queda como optimización medida.

## D-011 · Las pruebas de UI siempre en Xvfb privado
2026-12-08. `scripts/test-ui.sh` y `scripts/capture.sh` arrancan su propio
Xvfb; nunca se usa el DISPLAY del usuario. Motivo: regla del proyecto original
y evitar robar el foco/entrada.

## D-012 · WebKit se mantiene enlazado pero no activo
2026-12-08. Medición: enlazar WebKit cuesta ~36 MB de RSS aunque no se abra
ninguna vista. La vista se crea bajo demanda y se libera la página al cerrar.
Optimización futura: cargar el motor en un proceso auxiliar o con `dlopen`
diferido. Consecuencia: documentado en `PERFORMANCE.md`.

## D-013 · Valgrind requiere `ulimit -n` y debuginfod
2026-12-08. En esta VM el límite de descriptores es gigantesco y Valgrind no
arranca; además necesita símbolos de glibc. Se ejecuta con `ulimit -n 1024` y
`DEBUGINFOD_URLS=https://debuginfod.archlinux.org`. Queda documentado para que
las comprobaciones de fugas sean reproducibles.

## D-014 · ASan sin LeakSanitizer en esta VM
2026-12-08. LSan no funciona bajo el supervisor de procesos del entorno
(ptrace). ASan/UBSan corren con `detect_leaks=0`; las fugas se comprueban con
Valgrind. No se desactiva ninguna prueba: se cambia la herramienta de detección.

## D-015 · Cifrado compatible con la implementación original
2026-12-09. Se implementa el mismo esquema (Argon2id vía libargon2 con los
parámetros m/t/p exactos del keyring, XChaCha20-Poly1305 vía libsodium, archivo
`FOLIOENC1 || nonce || ciphertext`) en lugar de un esquema nuevo. Motivo: poder
abrir bóvedas existentes sin migración destructiva. Verificación: un fixture
creado por el Rust original se descifra en C, y el Rust original lee una nota
reescrita por C. Consecuencia: las bóvedas cifradas no usan el índice SQLite
persistente (contendría texto plano); la búsqueda recorre notas descifradas en
memoria. La frase BIP39 queda pendiente.

## D-016 · Junie (JetBrains) como revisor visual externo
2026-12-09. El agente con visión del entorno es **Junie** de JetBrains
(`/root/.local/bin/junie`, 26.12.1), no «Juni». Se invoca en modo no
interactivo (`junie --task ... --output-format=json --json-output-file ...`)
y puede leer imágenes del proyecto; se verificó experimentalmente con una
imagen de dos colores. Sus informes se contrastan con comprobaciones
objetivas: en una revisión afirmó que la imagen estaba en blanco cuando no lo
estaba, y en otra señaló un recorte inexistente. Consecuencia: se usa como
fuente de hallazgos, nunca como certificación única; el adaptador
`FOLIO_VISUAL_REVIEW_CMD` permite cambiar de proveedor.

## D-017 · Endurecimiento de la vista web
2026-12-09. La vista web usa los ajustes por defecto de WebKitGTK con
permisos denegados por señal, acceso a archivos locales desactivado, ventanas
emergentes y descargas no soportadas ignoradas, y datos de sesión borrados al
cerrar; el widget se destruye (no se oculta) para que el proceso web muera.
Consecuencia: el contenido remoto no tiene autoridad ambiental, y cerrar una
vista libera de verdad sus recursos.

## D-018 · WASM con wasm3 en lugar de un runtime Rust
2026-12-09. Los plugins WASM originales usan un ABI JSON mínimo sobre
WebAssembly core (sin WASI). Se vendoriza **wasm3** (MIT) porque es un
intérprete C pequeño, portátil y con límites de memoria y de gas por runtime.
Cada llamada crea un runtime nuevo, limita la memoria a 64 MB y el gas a
20 M, y solo expone los imports de permisos del ABI. Consecuencia: se ejecutan
plugins WASM del formato original sin introducir Rust ni un servicio externo.

## D-019 · Política de firma y permisos de plugins
2026-12-09. La firma es Ed25519 sobre un mensaje canónico que incluye id,
versión, entrada, permisos y el hash BLAKE3 de los bytes de entrada; las claves
públicas de confianza viven en la configuración del usuario
(`trusted_keys.toml`). Los permisos declarados solo se conceden si la firma es
válida, y `FOLIO_REQUIRE_SIGNED_PLUGINS=1` rechaza los no firmados. Los bytes
verificados se cargan una sola vez (memfd para los `.so`) para evitar el
TOCTOU. Consecuencia: un plugin sin firma se ejecuta sin permisos; los plugins
nativos C siguen compartiendo el proceso (D-006) y las firmas no sustituyen al
aislamiento.

## D-020 · Aislamiento de plugins nativos por proceso + Landlock
2026-12-09. Los plugins nativos C se ejecutan en `folio-plugin-host`, un
proceso auxiliar por plugin con IPC por socketpair (JSON + blob binario). El
entorno no permite crear namespaces (bwrap falla con EPERM), así que el
sandbox usa límites de recursos, entorno limpio, cierre de descriptores y
Landlock (ACL de sistema de archivos y TCP). El plugin no recibe X11, la
bóveda ni las notas; el padre compone los píxeles y media los eventos.
Consecuencia: un plugin que cuelga, falla o agota memoria no afecta a Folio.
La firma sigue siendo procedencia, no garantía de comportamiento.

## D-021 · Supervisión de CPU en vuelo, seccomp y render asíncrono
2026-12-10. El presupuesto de CPU se comprobaba solo cuando llegaba la
respuesta, así que un plugin podía monopolizar la interfaz hasta el timeout. El
padre ahora muestrea cada 100 ms el árbol de procesos (no solo el auxiliar),
mata el grupo entero al exceder su presupuesto y conserva un deadline de pared
para procesos bloqueados; hay presupuestos por tipo (2 s interactivo, 10 s
inicialización, 60 s para operaciones largas justificadas con
`FOLIO_PLUGIN_LONG_OP=1`). El auxiliar añade seccomp sobre Landlock, vacía
capacidades y restringe señales, sockets, `exec` y sesiones. En la UI el render
de plugins aislados es asíncrono por el bucle principal (sin hilos): se dibuja
un estado de carga, el fd se drena en un `GSource` y una caché acotada de
píxeles se repinta al llegar. Motivo: un plugin que cuelga, consume CPU o falla
no puede congelar Folio. Consecuencia: la primera pintura ya no bloquea y, al
permitir la caché de fuentes del sistema bajo Landlock, la inicialización de
texto bajó de ~5 s a ~0,3 s medidos.
## D-023 · Tema visual para plugins (ABI 2 aditiva)
2026-12-10. Los plugins no recibían información de tema y se pintaban claros
en modo oscuro. Se añade `FolioPluginTheme` como último campo de
`FolioPluginBlock` (el prefijo ABI 1 no cambia), entregado solo a plugins con
`abi_version >= 2` y `NULL` en caso contrario; el manifiesto acepta
`api = 1|2`. El tema viaja por IPC al host aislado (sin acceso a X11),
como `block.theme` en Lua y como imports `folio_theme_*` en WASM. La clave
de caché de renders incluye `dark`; `notify::dark` repinta en vivo.

## D-024 · Contrato experimental de composición y regiones (Folio 2.0)
2026-12-11. Se añade en C un `FComposition` opcional y común a todos los
bloques, separado del `FPlacement` legado, y una lista top-level de
`FDocumentRegion` con coordenadas de mundo y membresía explícita por ID. Los
anclajes de texto identifican bloque, párrafo y offset de bytes UTF-8; la
composición Pango devuelve rangos de texto que también alimentan caret y
selección. Motivo: construir el fundamento del motor sin añadir excepciones
por tipo de objeto ni reconstruir Folio completo. Consecuencia: el esquema
permanece experimental en versión 1. En ese checkpoint el motor aún no estaba
conectado al canvas; desde el hito del 2026-12-12 se conectó la imagen como
primer objeto y los tipos heterogéneos siguen pendientes. El round-trip C se
prueba con fixtures sintéticos; no se afirma compatibilidad funcional con el
Rust antiguo hasta probar lectura, edición y reescritura allí, sin abrir
bóvedas personales. Véase
`FOLIO_2_0_ROADMAP.md`.

## D-025 · Retención no destructiva del historial de notas
2026-12-12. Los snapshots previos a cada guardado se conservan sin poda
automática; un límite fijo de veinte revisiones eliminaba historial válido sin
consentimiento. La copia se finaliza antes de reemplazar la nota; si no puede
prepararse o finalizarse, el guardado se aborta, y si la escritura falla se
retira el snapshot de esa transacción. Consecuencia: el historial puede crecer
con el tiempo; cualquier futura política de espacio debe ser explícita y
recuperable, no borrar revisiones silenciosamente.

## D-026 · Anclajes de composición siguen el caret GTK durante la edición
2026-12-12. El offset persistente del ancla es UTF-8 bytes por párrafo; al abrir
el texto anclado, Folio crea una `GtkTextMark` con gravedad dictada por
`anchor.after`. Ediciones/splits mueven la marca y el commit guarda de nuevo su
posición. Si se elimina el bloque ancla, un objeto no seleccionado se convierte
en libre en su última caja; undo restaura la referencia completa. Motivo: las
referencias por entero sin marca quedan obsoletas al insertar antes del objeto.
La marca es temporal y no se serializa.

## D-027 · Full-width conserva el tamaño flotante preferido
2026-12-12. `FComposition.width` sigue guardando el tamaño preferido mientras
`mode=FULL_WIDTH` distribuye la imagen al ancho actual de la región. Así volver
a flotante restaura el tamaño redimensionado; la altura full-width de imágenes
se calcula desde su proporción intrínseca. Los offsets horizontales de floats
son desplazamientos firmados desde su lado y el layout los limita a los bordes
de la región. Motivo: una modalidad temporal no debe destruir geometría ni
permitir que el objeto reaparezca cortado al reabrir.

## D-028 · Composición por palabra antes de dividir un término
2026-12-12. La ruta con exclusiones elige primero límites de palabra Pango y
reutiliza un layout de medida, en vez de volver a componer el sufijo completo
en cada línea. Un token que no cabe en ningún fragmento espera al final del
objeto; solo se permite corte por grafema cuando la línea no tiene exclusión y
un término excede el ancho total. Motivo: no partir palabras arbitrariamente
en los dos lados de una imagen.

## D-029 · El zoom transforma la vista, no el layout Pango
2026-12-14. Medición e hit-test usan un `PangoContext` en coordenadas del
documento, y la matriz del contexto creado para el dibujo se normaliza a
identidad; Cairo aplica el zoom al pintar. Motivo: a zoom `0.804`, un contexto
con matriz de vista dibujaba `p=4` en tres líneas mientras el layout medía dos.
Consecuencia: reescalar el canvas no cambia el reflujo; una regresión compara
el número de líneas medido y dibujado después de reabrir.

## D-030 · El canvas posiciona caret y navegación en el buffer compuesto
2026-12-14. La vista `GtkTextView` conserva el buffer/IME, pero el canvas
traduce los clicks mediante el hit-test de fragmentos y los offsets UTF-8; el
cursor temporal se convierte de coordenadas widget a coordenadas buffer antes
de colocar el iter. `Ctrl+Home/End` se resuelve en el controlador de captura del
canvas, con extensión al mantener `Shift`. Motivo: ocultar la superficie
rectangular del `GtkTextView` no debe perder caret ni navegación estándar.
Consecuencia: los mismos offsets conducen escritura, selección y anclajes.

