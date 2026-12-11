sleep 0.5
# Clic simple (suelta sin arrastre) sobre el lienzo y tecleo inmediato:
# debe abrir edición directa en el bloque FLOW vacío sembrado.
xdotool mousemove 850 400 click 1
sleep 0.5
xdotool type --delay 30 "HolaDesdeElClick"
sleep 0.3
xdotool key Return
sleep 0.3
xdotool type --delay 30 "Segundo parrafo tras Enter"
sleep 0.3
# Escape en edición directa confirma (y persiste a JSON vía commit).
xdotool key Escape
sleep 0.8
