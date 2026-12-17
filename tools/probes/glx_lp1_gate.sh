#!/bin/dash
/usr/lib/xorg/Xorg -ac :0 -config /etc/X11/xorg.conf -logfile /dev/ttyS0 -verbose 3 -noreset -novtswitch -listen tcp -nolisten local &
i=1
while [ $i -le 4 ]; do
  LP_NUM_THREADS=1 /bin/glxprobe_lp1
  r=$?
  echo "[LP1-GATE] iter $i glxprobe_lp1_rc=$r"
  i=$((i+1))
done
echo "[LP1-GATE] 4x done"
