xdotool mousemove 700 400 click 1
sleep 0.3
xdotool key ctrl+comma
sleep 1
xwininfo -root -tree | grep -E '"' | head -20
