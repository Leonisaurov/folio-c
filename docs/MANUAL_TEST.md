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
