sleep 0.5
# Clic en la columna FLOW pero lejos en Y del texto más cercano
# (700,200 raíz: sobre el primer texto de la nota de auditoría, medido
# desde after-selected/screenshot.png). No debe abrir edición: el
# tecleo siguiente no puede entrar en ningún bloque.
xdotool mousemove 700 200 click 1
sleep 0.5
xdotool type --delay 30 "NO-DEBE-ENTRAR"
sleep 0.8
