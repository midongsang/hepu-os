#!/bin/dash
/usr/lib/xorg/Xorg -ac :0 -config /etc/X11/xorg.conf -logfile /dev/ttyS0 -verbose 3 -noreset -novtswitch -listen tcp -nolisten local &
i=1
while [ $i -le 10 ]; do
  LP_NUM_THREADS=0 /bin/glxprobe
  rp=$?
  LP_NUM_THREADS=0 /bin/glxgears -info -frames 1
  rg=$?
  echo "[GLX-GATE] iter $i glxprobe_rc=$rp glxgears_rc=$rg"
  i=$((i+1))
done
echo "[GLX-GATE] 10x both done"
