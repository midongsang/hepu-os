set -u
cd /home/user/Doubao/chats/38452875115179010/hepu-os
export HEPU_EV=/tmp/p03-ev
source tools/regress/env.sh
INST="$RUN/inst/p03usb"
mkdir -p "$INST" "$HEPU_EV/p03-usb"
MON="$INST/mon.sock"; PID="$INST/qemu.pid"; SER="$HEPU_EV/p03-usb/ser.log"; FD="$INST/V.fd"
rm -f "$MON" "$PID" "$SER"
cp -f "$V/OVMF_VARS_4M.fd" "$FD"
qemu-system-x86_64 -L "$CHAT/.toolchain/pkg/datadir" \
  -rtc base=localtime \
  -drive if=pflash,format=raw,readonly=on,file="$V/OVMF_CODE_4M.fd" \
  -drive if=pflash,format=raw,file="$FD" \
  -drive format=raw,file="$HEPU_EV/build/hepu.img",file.locking=off,snapshot=on \
  -drive if=none,id=usbdrv,file=/tmp/p03-usb.img,format=raw,cache=none \
  -device piix3-usb-uhci,id=uhci0 \
  -device usb-storage,drive=usbdrv,id=msc0 \
  -m 1024 -smp 2 -vnc 127.0.0.1:5905 \
  -monitor unix:"$MON",server,nowait \
  -serial file:"$SER" \
  -vga std -nic user,model=e1000 -daemonize -pidfile "$PID" 2>&1 | head -5
sleep 1
python3 - "$MON" <<'PY'
import socket,time,sys
s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.3)
for _ in range(3):
    s.sendall(b"sendkey 3\n"); time.sleep(1.0)
s.close()
PY
for i in $(seq 1 90); do sleep 1; grep -aq "\[PROTECT\].*x86_64" "$SER" && break; done
found=0
for i in $(seq 1 120); do sleep 1; grep -aq "hepu@os:~" "$SER" && { found=1; break; }; done
[ "$found" -eq 1 ] || { echo "NO_SHELL_PROMPT"; exit 1; }
sleep 3
python3 - "$MON" <<'PY'
import socket,time,sys
s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.3)
def k(x): s.sendall(("sendkey %s\n"%x).encode()); time.sleep(0.22)
def text(t):
    for ch in t:
        k({' ':'spc','/':'slash','.':'dot','-':'minus'}.get(ch,ch))
for cmd in ["usb mount", "ls", "cat /hello.txt", "mkdir /p03dir", "write /p03dir/note.txt p03-usb-write-readback", "cat /p03dir/note.txt", "usb umount", "cat /ime.conf"]:
    text(cmd); k("ret"); time.sleep(8)
s.close()
PY
kill "$(cat "$PID")" 2>/dev/null || true
sleep 1
grep -aE "USB64|usb mount|MSC|ENUM|storage|hello|p03dir|Wrote|PROTECT|hepu@os|ime" "$SER" | tail -60
