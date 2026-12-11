sleep 0.5
# Botón azul «Nueva nota» (inferior del panel de notas, medido en la
# baseline 1280x820 en torno a 355,788): la nota nueva debe abrirse ya
# en edición directa, sin clic en el lienzo.
xdotool mousemove 355 788 click 1
sleep 0.8
xdotool type --delay 30 "NotaNuevaDirecta"
sleep 0.3
# Escape en edición directa confirma (y persiste a JSON vía commit).
xdotool key Escape
sleep 0.8
