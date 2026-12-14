# Guía de prueba manual rápida (RC1 final)

Para comprobar lo nuevo de esta versión en ~10 minutos. Requiere la app
compilada (`ninja -C build`) o el `.deb` instalado.

## 1. Bóveda y cifrado

```sh
folio vault init ~/prueba-folio --name Prueba
# Ábrela desde el lanzador o con: folio --vault ~/prueba-folio
FOLIO_PASSWORD=correcta folio vault encrypt --vault ~/prueba-folio
# Guarda la frase de recuperación que imprime.
FOLIO_PASSWORD=correcta folio vault decrypt --vault ~/prueba-folio
folio doctor --vault ~/prueba-folio
```

## 2. Agrupación de bloques

1. Crea una nota con tres bloques (texto, imagen, tabla) en el lienzo.
2. Selección por marquesina (arrastra sobre zona vacía) y pulsa
   **Ctrl+Alt+G** (o el botón de agrupar de la barra superior).
3. Comprueba: contorno único + asa inferior derecha; arrastrar cualquier
   miembro mueve los tres conservando posiciones relativas.
4. Doble clic en un bloque de texto del grupo: se edita solo ese bloque
   sin romper el grupo. **Alt+clic** selecciona un solo miembro.
5. **Ctrl+Alt+Shift+G** (o botón desagrupar): el grupo desaparece y los
   bloques quedan individuales. Ctrl+Z/Ctrl+Shift+Z deshacen/rehacen.
6. Cierra y reabre la nota: el grupo persiste.

## 3. Barra de formato

1. Doble clic en un bloque de texto: aparece la barra sobre el editor.
2. Selecciona texto y pulsa **B** (negrita), *I*, y usa el desplegable
   «Normal» para poner «Título 1». Los botones reflejan la selección.
3. Sal del editor (clic fuera): el formato queda guardado (reabre para
   comprobarlo). Atajos equivalentes: Ctrl+B/I/U/S/E/H.

## 4. Diarios

```sh
folio daily backfill --vault ~/prueba-folio \
  --from 2026-03-27 --to 2026-03-30 \
  --timezone Europe/Madrid --title-format '%A %d/%m/%Y'
# Crea 4 libros diarios (viernes..lunes) sin duplicar si repites.
```

En Preferencias (Ctrl+,) prueba «Formato de título diario» (p. ej.
`%d de %B de %Y`), «Hora de corte del día» y «Zona horaria». El botón
«Libro de hoy» crea/abre el diario del día lógico sin duplicados.

## 5. Tema oscuro y plugins

1. Instala los ejemplos: `scripts/install-example-plugins.sh ~/prueba-folio`
   y añade bloques de plugin Contador y Saludo Lua.
2. En Preferencias cambia Tema a «oscuro» (y vuelve a «sistema» para
   probar el cambio en vivo del sistema): los plugins repintan con el
   tema sin reiniciar.

## 6. Cierre

- `archivo: Cerrar` o Ctrl+Q: la aplicación debe terminar por completo,
  sin procesos `folio` ni `folio-plugin-host` huérfanos
  (`pgrep -a folio` no debe mostrar nada).
- Edita un archivo de la nota fuera de la app con la app abierta: el
  watcher detecta el cambio; si tenías cambios sin guardar, eliges qué
  versión conservar (la otra queda en `.folio/conflicts/`).

## 7. Folio 2.0 experimental: escritura alrededor de una imagen

**Usa una bóveda desechable y sintética; no experimentes en una bóveda
personal.** Ejemplo para crearla con el binario local:

```sh
DEMO_BIN="$PWD/build-perf/src/folio"
DEMO_DIR="$(mktemp -d /tmp/folio-c-2-evaluation-XXXXXX)"
"$DEMO_BIN" vault init "$DEMO_DIR" --name "Demo 2.0"
"$DEMO_BIN" --vault "$DEMO_DIR"
```

1. Desde la interfaz crea una nota nueva y escribe tres párrafos sin agregar
   bloques manualmente.
2. Copia una imagen en el portapapeles desde otra aplicación y pégala en un
   punto del segundo párrafo. Cambia a float derecho y confirma que el texto
   refluye alrededor; sigue escribiendo antes y después.
3. Arrastra para seleccionar texto que empiece antes y termine después de la
   imagen; copia y pega el rango al final. Verifica que el texto siga continuo
   y que no se pierda el formato existente.
4. Selecciona la imagen, muévela a la izquierda, redimensiónala, usa ancho
   completo y vuelve al float. Cambia el ancho de la región con sus controles.
5. Haz clic en una línea visible antes del objeto y escribe una marca temporal;
   confirma que se inserta en el lugar indicado. Prueba `Ctrl+Home`, `Ctrl+End`,
   `Ctrl+Z` y `Ctrl+Shift+Z`.
6. Guarda, cierra y vuelve a abrir. Comprueba texto, estilos, imagen, posición,
   anclaje, anchura y frase final.

La referencia automatizada usa eventos GTK sobre Xvfb y está en
`artifacts/visual/folio-c-2-e2e-boundary-nav-2026-12-14/`; este test manual no
cubre todavía varias regiones, selector de archivos/DnD, texto bidi mixto ni
formatos enriquecidos del clipboard.
