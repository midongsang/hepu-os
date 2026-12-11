#!/bin/bash
# ============================================================================
# 赫普OS 32 位磁盘镜像
#
# 布局：
#   LBA0      : MBR（hepboot_mbr.S，读 LBA34 的 stage2）
#   LBA34..   : 32 位 stage2（hepboot.S，最多 64 扇区）
#   LBA100..  : 32 位内核
#
# 说明：
#   - 这是标准 BIOS 磁盘镜像，不依赖 QEMU -kernel，也不写任何测试专用分支。
#   - stage2 必须用 DEBUG_BOOT：SeaBIOS 下非 DEBUG 版的 INT13 栈会覆盖 DAP。
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KERNEL="${HEPU_KERNEL32:-$ROOT/build_v250/hepu-kernel.bin}"
KELF="${HEPU_KERNEL32_ELF:-$ROOT/build_v250/hepu-kernel.elf}"
OUT="${1:-$ROOT/build/hepu-os-32.img}"
BLD="${HEPU_32BUILD_DIR:-/tmp/hepu_32disk_build}"

[ -f "$KERNEL" ] || { echo "缺少 32 位内核: $KERNEL" >&2; exit 1; }
[ -f "$KELF" ] || { echo "缺少 32 位内核 ELF: $KELF" >&2; exit 1; }

mkdir -p "$BLD" "$(dirname "$OUT")"

KSIZE=$(stat -c%s "$KERNEL")
KSEC=$(( (KSIZE + 511) / 512 ))
KENTRY=$(objdump -t "$KELF" | awk '$5=="_start"{print "0x"$1; exit}' || true)
[ -n "$KENTRY" ] || KENTRY=0x00101000

echo "[1/5] 编译 32 位 stage2"
gcc -m32 -DDEBUG_BOOT \
    -DKERNEL_LBA=100 -DKERNEL_SECTORS="$KSEC" -DKERNEL_ENTRY="$KENTRY" \
    -c "$ROOT/tools/hepboot/hepboot.S" -o "$BLD/stage2.o"
ld -T "$ROOT/tools/hepboot/hepboot.ld" -m elf_i386 \
    "$BLD/stage2.o" -o "$BLD/stage2.elf"
objcopy -O binary "$BLD/stage2.elf" "$BLD/stage2.bin"

S2SIZE=$(stat -c%s "$BLD/stage2.bin")
[ "$S2SIZE" -le 32768 ] || { echo "stage2 超过 32KB: $S2SIZE" >&2; exit 1; }
echo "  stage2=$S2SIZE 字节，内核=${KSIZE} 字节（$KSEC 扇区），入口=$KENTRY"

echo "[2/5] 编译 MBR"
gcc -m32 -c "$ROOT/tools/hepboot/hepboot_mbr.S" -o "$BLD/mbr.o"
ld -Ttext=0x7C00 -m elf_i386 "$BLD/mbr.o" -o "$BLD/mbr.elf"
objcopy -O binary "$BLD/mbr.elf" "$BLD/mbr.bin"

echo "[3/5] 组装镜像"
TOTAL_SEC=$(( 100 + KSEC + 2048 ))
truncate -s $(( TOTAL_SEC * 512 )) "$OUT"
dd if="$BLD/mbr.bin" of="$OUT" bs=512 count=1 conv=notrunc status=none
dd if="$BLD/stage2.bin" of="$OUT" bs=512 seek=34 conv=notrunc status=none
dd if="$KERNEL" of="$OUT" bs=512 seek=100 conv=notrunc status=none

echo "[4/5] 自检"
# MBR 末尾必须有 55AA
[ "$(xxd -p -l 2 -s 510 "$OUT")" = "55aa" ] || { echo "MBR 缺少 55AA" >&2; exit 1; }
# 内核 Multiboot 头必须是 1BADB002
MAGIC=$(xxd -p -l 4 -s $((100 * 512)) "$OUT")
[ "$MAGIC" = "02b0ad1b" ] || { echo "内核 Multiboot 魔数不对: $MAGIC" >&2; exit 1; }

echo "[5/5] 完成: $OUT ($(du -h "$OUT" | cut -f1))"
echo "  BIOS 启动顺序: MBR -> stage2(LBA34) -> kernel(LBA100) -> udesk"
