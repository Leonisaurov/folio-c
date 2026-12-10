sleep 0.5
# Clic en el título para dar foco de teclado a la ventana (no hay WM).
xdotool mousemove 700 71 click 1
sleep 0.3
xdotool key ctrl+comma
sleep 1
# El diálogo es una ventana aparte: capturar la raíz completa.
WINDOW_ID=""
