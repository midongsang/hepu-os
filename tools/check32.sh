#!/bin/bash
# 32 位图形验证：起 QEMU + qmp screendump + 非黑像素统计
# 用法: tools/check32.sh <VNC端口> <输出png绝对路径> [等待秒数]
set -u
PORT=${1:?usage: tools/check32.sh <vnc-port> <out.png> [wait-sec]}
OUT=${2:?usage: tools/check32.sh <vnc-port> <out.png> [wait-sec]}
SEC=${3:-95}
CHAT=/home/user/Doubao/chats/38462344005044482
T=$CHAT/.toolchain/pkg/root2
export LD_LIBRARY_PATH=$T/usr/lib/x86_64-linux-gnu:$T/lib/x86_64-linux-gnu
export QEMU_MODULE_DIR=$T/usr/lib/x86_64-linux-gnu/qemu
# OPEN-TOOL-CONCURRENCY-CHECK32-01: 独立运行目录 + 仅回收本次 QEMU PID，
# 不再全局 pkill，也不共用固定 /tmp/c32.qmp、/tmp/c32.ser。
RUNDIR=$(mktemp -d /tmp/hepu-check32.XXXXXX) || exit 1
QPID=""
cleanup() {
  if [ -n "$QPID" ] && kill -0 "$QPID" 2>/dev/null; then
    kill "$QPID" 2>/dev/null
    for _ in 1 2 3 4 5 6 7 8 9 10; do
      kill -0 "$QPID" 2>/dev/null || break
      sleep 0.1
    done
    kill -9 "$QPID" 2>/dev/null
    wait "$QPID" 2>/dev/null
  fi
  rm -rf "$RUNDIR"
}
trap cleanup EXIT INT TERM
# -L 必带: 否则 QEMU 找不到 BIOS 直接退出（串口 0 行）
# -qmp 而非 -monitor: 本环境 QEMU monitor socket 不响应
$T/usr/bin/qemu-system-i386 -L $CHAT/.toolchain/pkg/datadir \
  -kernel $CHAT/hepu-os/build_v250/kernel.elf -m 256 -display none \
  -vnc :$PORT -qmp unix:$RUNDIR/qmp.sock,server,nowait \
  -serial file:$RUNDIR/ser.log -no-reboot >/dev/null 2>&1 &
QPID=$!
sleep $SEC
python3 - "$OUT" "$RUNDIR/qmp.sock" <<'PY'
import socket,json,time,sys
from PIL import Image
out=sys.argv[1]
s=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM); s.settimeout(20)
s.connect(sys.argv[2]); time.sleep(0.5)
try: s.recv(4096)
except Exception: pass
for c in [{"execute":"qmp_capabilities"},{"execute":"screendump","arguments":{"filename":out}}]:
    s.sendall((json.dumps(c)+"\n").encode()); time.sleep(1.2)
    try: s.recv(8192)
    except Exception: pass
im=Image.open(out).convert('RGB')
print("NONBLACK=", sum(1 for p in im.getdata() if p!=(0,0,0)))
im.resize((1280,720)).save(out.replace('.png','_view.png'))
PY
RC=$?
cp "$RUNDIR/ser.log" "${OUT%.png}.ser" 2>/dev/null || true
exit $RC
