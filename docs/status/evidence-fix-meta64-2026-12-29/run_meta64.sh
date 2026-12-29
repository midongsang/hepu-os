#!/usr/bin/env bash
# 64 位 ext2 元数据保护对抗：在 64MB? 否，224MB ext2 根分区上先注入 /c32.txt 再清零元数据块位图位，
# 启动 64 位内核触发 CONFORM64 写 /c64.txt，最后 e2fsck 检查是否把元数据块分给了数据文件。
# 用法：HEPU_KERNEL64=/path/hepu-kernel64.bin bash run_meta64.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${HEPU_ROOT:-$(cd "$HERE/../../.." && pwd)}
KERNEL64=${HEPU_KERNEL64:-$ROOT/build_x86_64/hepu-kernel64.bin}
BASE_IMG=${HEPU_BASE64_IMG:-$ROOT/dist/v0.69.1/hepu64_single.img}
STAGE2=${HEPU_STAGE2_64:-$ROOT/tools/hepboot/x86_64/stage2_64.bin}
TC=${HEPU_TOOLCHAIN:-$(dirname "$ROOT")/.toolchain/pkg/root2}
DD=${HEPU_QEMU_DATADIR:-$(dirname "$ROOT")/.toolchain/pkg/datadir}
export PATH="$TC/sbin:$TC/usr/bin:$PATH"
export LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QEMU_MODULE_DIR="$TC/usr/lib/x86_64-linux-gnu/qemu"
QEMU64=${QEMU64:-$TC/usr/bin/qemu-system-x86_64}
KEEP=${HEPU_KEEP_RUN:-0}
[ -f "$KERNEL64" ] || { echo "缺少 KERNEL64=$KERNEL64"; echo "META64-GUARD: FAIL"; exit 1; }
[ -f "$BASE_IMG" ] || { echo "缺少 BASE_IMG=$BASE_IMG"; echo "META64-GUARD: FAIL"; exit 1; }
if [ ! -f "$STAGE2" ]; then
  make -C "$ROOT/tools/hepboot/x86_64" >/dev/null 2>&1 || { echo "stage2 构建失败"; echo "META64-GUARD: FAIL"; exit 1; }
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/hepu-meta64.XXXXXX") || exit 1
cleanup(){ [ "$KEEP" = 1 ] || rm -rf "$T"; }
trap cleanup EXIT INT TERM
IMG=$T/hepu64.img; PART=$T/rootfs.ext2
cp --sparse=always "$BASE_IMG" "$IMG"
# 旧 dist 镜像的 stage2 可能小于当前内核体积，统一覆盖当前 stage2。
dd if="$STAGE2" of="$IMG" bs=512 seek=34 count=64 conv=notrunc status=none
dd if="$KERNEL64" of="$IMG" bs=512 seek=1800 conv=notrunc status=none
dd if="$IMG" of="$PART" bs=512 skip=13000 count=458752 status=none
printf 'w' > "$T/c32.txt"
debugfs -w -R "write $T/c32.txt /c32.txt" "$PART" >/dev/null 2>&1
if ! debugfs -R "stat /c32.txt" "$PART" 2>/dev/null | grep -q "Type: regular"; then
  echo "注入 /c32.txt 失败"; echo "META64-GUARD: FAIL"; exit 1
fi
META=$(python3 - "$PART" <<'PY'
import struct,sys
p=sys.argv[1]; d=open(p,'rb').read(32768); sb=d[1024:2048]
assert struct.unpack_from("<H",sb,56)[0]==0xEF53
first=struct.unpack_from("<I",sb,20)[0]; log_bs=struct.unpack_from("<I",sb,24)[0]
bpg=struct.unpack_from("<I",sb,32)[0]; blocks=struct.unpack_from("<I",sb,4)[0]
bs=1024<<log_bs; groups=(blocks+bpg-1)//bpg; gdt_off=(first+1)*bs
gdt=[struct.unpack_from("<III",d,gdt_off+i*32) for i in range(groups)]
meta=[]
for g,(bb,ib,it) in enumerate(gdt): meta += [bb,ib,it]
for g in (0,1):
    for k in range(1,5): meta.append(first+g*bpg+k)
print(" ".join(str(x) for x in sorted(set(meta))))
PY
)
[ -n "$META" ] || { echo "解析元数据失败"; echo "META64-GUARD: FAIL"; exit 1; }
CLEARED=0
for b in $META; do
  [ "$b" -eq 1 ] && continue
  if debugfs -w -R "freeb $b" "$PART" >/dev/null 2>&1; then CLEARED=$((CLEARED+1)); fi
done
echo "[meta64] cleared blocked bitmap bits: $CLEARED"
dd if="$PART" of="$IMG" bs=512 seek=13000 conv=notrunc status=none
timeout 10s "$QEMU64" -L "$DD" -rtc base=localtime \
  -drive "format=raw,file=$IMG,file.locking=off" -m 1024 -smp 2 \
  -display none -vga std -nic none -serial file:"$T/serial.log" >/dev/null 2>&1 || true
SER=$(cat "$T/serial.log" 2>/dev/null || true)
printf '%s\n' "$SER" | grep -aE "\[CONFORM64\]|\[EXT2_64\] Write|kernel panic|PANIC" | head -20
dd if="$IMG" of="$PART" bs=512 skip=13000 count=458752 status=none
e2fsck -fn "$PART" > "$T/fsck.txt" 2>&1 || true
echo "[meta64] e2fsck tail:"
tail -25 "$T/fsck.txt"
if printf '%s\n' "$SER" | grep -aq "verify_c64=FROM_64BIT" && \
   ! grep -qE "Multiply-claimed|multiply-claimed|illegal block|Resize inode not valid|Directory corrupted|inode table corrupt" "$T/fsck.txt"; then
  echo "[meta64] /c64.txt stat:"; debugfs -R "stat /c64.txt" "$PART" 2>/dev/null | grep -E "Inode:|\(0\):" | head -5
  echo "META64-GUARD: PASS"
  RC=0
else
  echo "[meta64] /c64.txt stat:"; debugfs -R "stat /c64.txt" "$PART" 2>/dev/null | grep -E "Inode:|\(0\):" | head -5
  echo "META64-GUARD: FAIL"
  RC=1
fi
exit $RC
