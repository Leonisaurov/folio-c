# Revisión adversarial

## Ejecutado (pruebas reales)

`tests/adversarial/test_adversarial.c`:

- 3000 mutaciones deterministas de una nota válida (bytes cambiados,
  inserciones, borrados, truncados) con semilla fija: nunca aborta, siempre
  devuelve una nota válida o un error limpio.
- Entradas hostiles: JSON vacío, truncado, `null`, arrays donde se esperan
  objetos, bloques que no son objetos, contenido de tipo incorrecto, números
  enormes, `1e308`, UTF-8 inválido, 10 000 corchetes anidados.
- 500 textos Markdown aleatorios importados sin fallo.
- Escritura atómica en directorio no escribible: falla con error y no deja
  `.tmp-*`.
- Importación de asset dos veces: mismo hash, archivo localizable.

Ejecutado además con ASan/UBSan: 7/7 suites.

## Casos revisados en el diseño (no todos automatizados)

| Escenario | Estado |
|---|---|
| Corrupción de una nota JSON | Probado (mutaciones) |
| Archivos dañados / configuración inválida | Notas probado; TOML inválido devuelve error |
| Imágenes enormes | Límite de 1600 px al cargar, caché de 64 MB; no probado con un archivo de 2 GB |
| Notas con miles de elementos | Layout de 5000 bloques medido (3,8 ms); UI con 5000 bloques no probada |
| Zoom extremo / coordenadas negativas o gigantes | Probado en layout (`1e12`, `-1e7`) |
| Cierre durante operaciones asíncronas | Pendiente (no hay operaciones asíncronas de guardado) |
| Plugins defectuosos | Probado: manifiesto/entrada rotos no bloquean; Lua con bucle infinito se corta por límite de instrucciones |
| `.so` con fallo nativo | No contenido (documentado, D-006) |
| Fallos de carga web | La vista se libera al cerrar; falta probar URL inválida/sin red |
| Interacciones rápidas | Doble clic y arrastre probados manualmente; falta estrés automatizado |
| Errores de foco | Editor inline confirma al perder foco; probado con clics |
| Condiciones de carrera | La UI es de un solo hilo; Lua y plugins corren en el hilo principal |
| Fugas / doble liberación | Valgrind 0 fugas propias; ASan limpio |
| Desbordamientos | UBSan limpio tras corregir `grid_key` |
| Uso después de liberar | Cubierto por ASan en las suites |
| Regresiones visuales | Capturas con hash; comparación perceptual pendiente |
| Comportamientos inesperados | Mutaciones + entradas hostiles |

## Auditor adversarial independiente

### Junie y cobertura Folio 2.0 (2026-12-14)

- Junie CLI 26.12.1 autenticado revisó en solo lectura el lote final de
  selección, caret y reapertura. El informe está en
  `artifacts/reviews/junie-folio-c-2-visual-focus-review-2026-12-14.json`.
- El reporte describió la selección como visualmente interrumpida por el float
  y sospechó un recorte inferior. El hueco de resaltado es el espacio del
  objeto no textual; la miniatura contiene texto propio de la captura. La E2E
  confirma un rango lógico único al leer el clipboard desde otro cliente GTK;
  el párrafo repetido es el paste intencional de ese mismo rango. La frase
  final `toolbar.` aparece completa al reabrir.
- Dos solicitudes amplias de auditoría adversarial de Folio 2.0 terminaron sin
  resultado por `--max-steps=8`; no se cuentan como auditorías completas ni como
  aprobación de seguridad. La cobertura de este apartado sigue parcial.

### Límites aún no validados adversarialmente

- Clipboard de spans con formato, enlaces/color y proveedores MIME de imagen
  que GDK no convierta a `GDK_TYPE_TEXTURE`.
- Emoji, caracteres combinantes, selección/caret alrededor del anclaje y
  párrafos RTL/LTR mezclados; la E2E usa frases ASCII.
- Eliminar/combinar el párrafo ancla, duplicar/copiar el objeto, undo/redo del
  arrastre como transacción y un round-trip Rust 1.0.2 con una nota compleja.
- Dos floats en un mismo párrafo, región fija, ciclos/layouts anidados y
  recursos límite; tampoco hubo una nueva auditoría de Landlock/seccomp,
  firmas o límites de plugins.
- LeakSanitizer sigue sin ejecutarse por `ptrace`; release y ASan/UBSan pasan
  `21/21`, pero ello no sustituye pruebas de memoria a largo plazo.
