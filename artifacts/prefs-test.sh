xdotool mousemove 700 400 click 1
sleep 0.3
xdotool key ctrl+comma
sleep 1
if xdotool search --name Preferencias >/dev/null 2>&1; then echo PREFS-OPENED; else echo PREFS-MISSING; fi
