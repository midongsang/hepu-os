#!/bin/bash
# mount_full_test.sh — P1 `fs mount -f` shell 分支端到端
# 造干净盘 → 注入 /mountfull_test='f' → 启动 → 抓 [MOUNTFULL] RESULT。
set -u
cd "$(dirname "$0")/.." || exit 1
ROOT=$(pwd)
TC=${HEPU_TOOLCHAIN:-$(dirname "$ROOT")/.toolchain/pkg/root2}
DD=${HEPU_DATADIR:-$(dirname "$ROOT")/.toolchain/pkg/datadir}
export PATH=$TC/sbin:$TC/usr/bin:$PATH
export LD_LIBRARY_PATH=$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu
export QEMU_MODULE_DIR=$TC/usr/lib/x86_64-linux-gnu/qemu

ELF=build_v250/kernel.elf
RUN_DIR=$(mktemp -d "${TMPDIR:-/tmp}/hepu-mountfull.XXXXXX") || { echo "无法创建临时目录"; echo "MOUNT-FULL: FAIL"; exit 1; }
DISK=$RUN_DIR/mountfull.img
PART=$RUN_DIR/mountfull_part.img
LOG=$RUN_DIR/mountfull.log
MARKER=$RUN_DIR/mountfull_marker
QEMU_PID=""
CLEANED=0
cleanup() {
    [ "$CLEANED" = 1 ] && return
    CLEANED=1
    if [ -n "${QEMU_PID:-}" ]; then
        kill -TERM "$QEMU_PID" 2>/dev/null || true
        for _ in 1 2 3 4 5; do kill -0 "$QEMU_PID" 2>/dev/null || break; sleep 0.1; done
        kill -KILL "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
        QEMU_PID=""
    fi
    if [ "${HEPU_KEEP_RUN:-0}" = 1 ]; then
        echo "  保留运行目录: $RUN_DIR"
    else
        rm -rf "$RUN_DIR"
    fi
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM
[ -f "$ELF" ] || { echo "缺少 $ELF，先 make"; echo "MOUNT-FULL: FAIL"; exit 1; }

echo "[1/3] 造干净 ext2 盘"
rm -f "$DISK" "$PART" "$LOG"
python3 - <<PY
import struct, subprocess
part="$PART"; disk="$DISK"
subprocess.run(["mke2fs","-q","-t","ext2","-b","1024","-F",part,"58368"],check=True)
open(disk,"wb").truncate(64*1024*1024)
mbr=bytearray(512); start=2048; sectors=58368*1024//512
mbr[446:462]=struct.pack("<BBBBBBBBII",0,0xFE,0xFF,0xFF,0x83,0xFE,0xFF,0xFF,start,sectors)
mbr[510]=0x55; mbr[511]=0xAA
open(disk,"r+b").write(mbr)
with open(part,"rb") as s, open(disk,"r+b") as d:
    d.seek(start*512); d.write(s.read())
PY

echo "[2/3] 注入 /mountfull_test='f' 并启动"
printf 'f' > "$MARKER"
debugfs -w -R "write $MARKER /mountfull_test" "$PART" >/dev/null 2>&1
dd if="$PART" of="$DISK" bs=512 seek=2048 conv=notrunc status=none
QEMU_BIN=${HEPU_QEMU_I386:-}
[ -n "$QEMU_BIN" ] || QEMU_BIN=$(command -v qemu-system-i386 2>/dev/null || true)
[ -n "$QEMU_BIN" ] || { echo "缺少 qemu-system-i386"; echo "MOUNT-FULL: FAIL"; exit 1; }
"$QEMU_BIN" -L "$DD" -kernel "$ELF" -m 256 -display none \
    -drive file="$DISK",format=raw,if=ide -serial file:"$LOG" >/dev/null 2>&1 &
QEMU_PID=$!
DEADLINE=$(( $(date +%s) + 90 ))
while kill -0 "$QEMU_PID" 2>/dev/null && [ "$(date +%s)" -lt "$DEADLINE" ]; do sleep 0.2; done
if kill -0 "$QEMU_PID" 2>/dev/null; then
    kill -TERM "$QEMU_PID" 2>/dev/null || true
    sleep 0.3
    kill -KILL "$QEMU_PID" 2>/dev/null || true
fi
wait "$QEMU_PID" 2>/dev/null || true
QEMU_PID=""

echo "[3/3] 判定"
grep -a "MOUNTFULL" "$LOG" | sed 's/^/  /'
if grep -aq "MOUNTFULL.*RESULT: PASS" "$LOG"; then
    echo "  ✓ fs mount -f 两次调用幂等，根节点子项数稳定"
    echo "MOUNT-FULL: PASS"
    exit 0
fi
echo "  ✗ 未看到 MOUNTFULL PASS"
echo "MOUNT-FULL: FAIL"
exit 1
