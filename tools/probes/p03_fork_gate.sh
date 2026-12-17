#!/bin/dash
i=1
while [ $i -le 10 ]; do
  /bin/forkprobe.elf
  r1=$?
  /bin/forkexecprobe.elf
  r2=$?
  echo "[P03-GATE] iter $i forkprobe_rc=$r1 forkexecprobe_rc=$r2"
  i=$((i+1))
done
echo "[P03-GATE] 10x both done"
