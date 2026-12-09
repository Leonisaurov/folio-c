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

El encargo pedía usar un agente independiente con visión (Junie) para proponer
casos adversariales. En este entorno no hay tal agente disponible, así que no
se simula: los casos anteriores los propuso y ejecutó el agente principal, y
la lista de escenarios pendientes queda arriba para una revisión independiente
cuando exista.
