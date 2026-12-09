xdotool mousemove 1002 488 click --repeat 2 --delay 80 1
sleep 2.5
ps aux | grep -i webkit | grep -v grep | awk '{print $11, $12}' | head -3
