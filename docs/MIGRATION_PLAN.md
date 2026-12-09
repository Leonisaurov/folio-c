# Plan de migración

## Fases

| Fase | Contenido | Estado |
|---|---|---|
| 0. Diagnóstico | Auditoría del original, inventario funcional, entorno, línea base | Hecho (`AUDIT.md`, `FEATURE_PARITY.md`, `PERFORMANCE.md`) |
| 1. Fundamentos C | Meson/Ninja, modelo, geometría, bóveda, escritura atómica, Xvfb | Hecho |
| 2. Paridad funcional | Notas, libros, índice, editor, bloques, exportación | Parcial: ver `FEATURE_PARITY.md` |
| 3. Canvas | Zoom, pan, selección, arrastre, anclaje, guías, alineación, culling | Hecho |
| 4. Avanzadas | Web incrustada, plugins C/Lua, preferencias, estado | Hecho; cifrado, WASM y firma pendientes |
| 5. Experiencia | Revisión visual, coherencia, ergonomía | Parcial: revisión por agente con visión bloqueada (no hay `junie`) |
| 6. Optimización | Medición, profiling, build incremental, concurrencia | Parcial: medidas hechas; optimización de RSS pendiente |
| 7. Adversarial | Sanitizadores, fuzz, regresiones, revisión independiente | Parcial: mutaciones, ASan/UBSan, Valgrind; kill -9 y fuzz formal pendientes |
| 8. Consolidación | Validación, documentación, instalación, entrega | En curso |

## Orden y criterio de parada

Se consolida cada capa antes de construir sobre ella: modelo y bóveda antes de
la UI; canvas antes de web/plugins; mediciones antes de declarar ventajas.

La migración no se considera terminada por compilar. Criterios medibles:
- el binario no depende de Rust/Cargo,
- las pruebas unitarias, de integración y adversariales pasan,
- la app arranca en X11 y la ventana es visible,
- las notas de una bóveda existente se leen y se guardan sin perder campos,
- no hay fugas definitivas propias con Valgrind ni errores con ASan/UBSan en
  los escenarios cubiertos,
- la documentación refleja el estado real.

## Riesgos

| Riesgo | Mitigación |
|---|---|
| Reescritura de 22k líneas Rust | Priorizar por valor de usuario, paridad documentada y continua |
| C: errores de memoria | Sanitizadores, Valgrind, pruebas adversariales, propiedad explícita |
| Plugins nativos inseguros | ABI mínima, plugins de confianza en proceso, Lua con sandbox; aislamiento por proceso pendiente |
| WebKit pesado | Carga diferida de la vista, liberación al cambiar de nota; build opcional |
| Sin agente con visión | Capturas + metadatos + comparación de píxeles; el prompt de revisión queda listo para cuando exista |
| 1 vCPU en la VM | Builds en background, mediciones reproducibles, límites de jobs |
