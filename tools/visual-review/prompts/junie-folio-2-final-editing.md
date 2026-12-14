Audita de forma independiente estas tres capturas reales de una misma prueba
E2E sintética de Folio C 2.0. No modifiques archivos ni infieras
funcionalidades a partir de controles visibles.

1. En `image-text-selection-through-float`, verifica si la selección resaltada
   es continua antes y después de la imagen flotante, y si el objeto tapa texto
   seleccionado o rompe su legibilidad.
2. En `caret-resumed-after-float`, evalúa si el cursor y el contenido editado
   quedan visualmente integrados después de mover/redimensionar la imagen.
3. En `region-note-after-reopen`, inspecciona el borde inferior, el espacio de
   la última línea y si la frase final `toolbar.` está completamente visible;
   comprueba también que imagen, texto y región no se solapen ni se recorten.

Contrasta las tres capturas y trata de refutar la impresión de que el rango
seleccionado atraviesa el float y que la última línea cabe. Distingue defectos
objetivos de preferencias, y para cada hallazgo da gravedad, captura/ubicación,
evidencia visible y forma concreta de verificarlo. Si la imagen no permite
confirmar algo, indícalo expresamente. No declares la implementación completa.