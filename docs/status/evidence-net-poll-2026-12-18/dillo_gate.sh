#!/bin/dash
export DISPLAY=:0
export HOME=/tmp
echo "[DILLO-GATE] start"
/usr/lib/xorg/Xorg -ac :0 -config /etc/X11/xorg.conf -logfile /dev/ttyS0 -verbose 3 -noreset -novtswitch -listen tcp -nolisten local &
/bin/xwait
echo "[DILLO-GATE] xwait rc=$?"
/usr/bin/dillo /www/browser_test.html
echo "[DILLO-GATE] dillo rc=$?"
