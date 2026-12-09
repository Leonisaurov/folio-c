# Problemas conocidos

Severidad: **alta** (pierde datos o impide usar la app), **media** (funciona
con limitación), **baja** (cosmético o deuda).

## Altas

Ninguna conocida en los escenarios cubiertos: no hay fugas definitivas
propias, ni errores de ASan/UBSan, ni pérdida de datos en las pruebas.

## Medias

- **Bóvedas cifradas no soportadas todavía.** Una bóveda con
  `[encryption] mode = "password"` no se abre. El formato está documentado en
  `AUDIT.md`; falta implementar Argon2id + XChaCha20 y la UI de desbloqueo.
- **Plugins WASM del original no se ejecutan.** Se sustituyen por ABI C y Lua
  (D-004). Un bloque `plugin` de un plugin WASM muestra el aviso de plugin no
  disponible.
- **Plugins C de confianza.** Un `.so` defectuoso puede tumbar la app (D-006);
  los Lua están limitados y contenidos.
- **Firma y permisos de plugins no aplicados.** El manifiesto los declara,
  pero el host no verifica firmas ni aplica la lista de permisos.
- **Sin reproducción de audio/vídeo.** Se muestran y se abren externamente.
- **Editor de tablas ausente.** Las tablas se dibujan pero no se editan en el lienzo.
- **Pegar imágenes desde el portapapeles no implementado.** Importar desde
  archivo y arrastrar y soltar sí funcionan.
- **Reordenar/mover notas desde la UI pendiente.** El repositorio ya lo soporta.
- **Papelera visible/restauración pendiente.** Borrar mueve a `.folio/trash`.

## Bajas

- Al cambiar el texto de una edición se pierden los enlaces y colores por span
  que el editor inline no sabe representar; si el texto no cambia se conservan
  intactos.
- La accesibilidad AT-SPI del lienzo (dibujado con Cairo) no está expuesta.
- El RSS con WebKit enlazado es ~36 MB mayor incluso sin vistas web (D-012).
- El arranque en Xvfb/llvmpipe tarda ~3,4 s, dominado por GTK/Mesa; en un
  escritorio real con GPU no aplica.
- La vista web usa el contexto por defecto de WebKitGTK (no hay gestor de
  datos efímero ni permisos denegados como en el original): no abrir contenido
  remoto no confiable hasta endurecerlo.
- `scripts/capture.sh` necesita `WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1`
  solo dentro de este contenedor (bubblewrap no puede crear namespaces).
