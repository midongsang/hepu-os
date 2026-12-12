#!/bin/bash
# ============================================================================
# 赫普OS 32 位磁盘镜像
#
# 布局：
#   LBA0      : MBR（hepboot_mbr.S，读 LBA34 的 stage2）
#   LBA34..   : 32 位 stage2（hepboot.S，最多 64 扇区）
#   LBA100..  : 32 位内核
#
# 默认 ext2 rootfs（与 Linux 标准磁盘一致，不写测试专用分支）：
#   tools/make_32bit_disk.sh build/hepu-os-32-rootfs.img
#   默认先构建 build/hepu-os-32-rootfs.ext2，再写入 0x83 分区；
#   根里带 /bin/udesk.elf、字体、壁纸和 /etc，initrd 仍保留桌面作恢复路径。
#
# 仍可指定现成 rootfs:
#   HEPU_ROOTFS32=/path/rootfs.ext2 tools/make_32bit_disk.sh ...
# 如需回到旧的“仅 MBR+内核+initrd”形态:
#   HEPU_32_INITRD_ONLY=1 tools/make_32bit_disk.sh build/hepu-os-32.img
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KERNEL="${HEPU_KERNEL32:-$ROOT/build_v250/hepu-kernel.bin}"
KELF="${HEPU_KERNEL32_ELF:-$ROOT/build_v250/hepu-kernel.elf}"
OUT="${1:-$ROOT/build/hepu-os-32.img}"
BLD="${HEPU_32BUILD_DIR:-/tmp/hepu_32disk_build}"
INITRD_ONLY="${HEPU_32_INITRD_ONLY:-0}"
ROOTFS="${HEPU_ROOTFS32:-}"
ROOTFS_LBA="${HEPU_ROOTFS_LBA:-4096}"

[ -f "$KERNEL" ] || { echo "缺少 32 位内核: $KERNEL" >&2; exit 1; }
[ -f "$KELF" ] || { echo "缺少 32 位内核 ELF: $KELF" >&2; exit 1; }

mkdir -p "$BLD" "$(dirname "$OUT")"

KSIZE=$(stat -c%s "$KERNEL")
KSEC=$(( (KSIZE + 511) / 512 ))
KENTRY=$(objdump -t "$KELF" | awk '$5=="_start"{print "0x"$1; exit}' || true)
[ -n "$KENTRY" ] || KENTRY=0x00101000

if [ "$INITRD_ONLY" = "1" ]; then
    ROOTFS=""
fi

if [ "$INITRD_ONLY" != "1" ]; then
    if [ -z "$ROOTFS" ]; then
        ROOTFS="$ROOT/build/hepu-os-32-rootfs.ext2"
        if [ ! -f "$ROOTFS" ]; then
            echo "[0/5] 构建 32 位 ext2 rootfs"
            "$ROOT/tools/make_rootfs32.sh" "$ROOTFS"
        fi
    fi
fi

if [ -n "$ROOTFS" ]; then
    [ -f "$ROOTFS" ] || { echo "缺少 rootfs: $ROOTFS" >&2; exit 1; }
    ROOTFS_SEC=$(( ($(stat -c%s "$ROOTFS") + 511) / 512 ))
    [ "$ROOTFS_LBA" -ge $((100 + KSEC)) ] || {
        echo "HEPU_ROOTFS_LBA=$ROOTFS_LBA 与内核重叠（内核到 $((100 + KSEC))）" >&2
        exit 1
    }
    TOTAL_SEC=$(( ROOTFS_LBA + ROOTFS_SEC ))
else
    ROOTFS_SEC=0
    TOTAL_SEC=$(( 100 + KSEC + 2048 ))
fi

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
truncate -s $(( TOTAL_SEC * 512 )) "$OUT"
dd if="$BLD/mbr.bin" of="$OUT" bs=512 count=1 conv=notrunc status=none
dd if="$BLD/stage2.bin" of="$OUT" bs=512 seek=34 conv=notrunc status=none
dd if="$KERNEL" of="$OUT" bs=512 seek=100 conv=notrunc status=none

if [ -n "$ROOTFS" ]; then
    # 标准 MBR 分区 1：0x83 Linux，LBA 起始/扇区数都由脚本参数决定
    python3 - "$OUT" "$ROOTFS_LBA" "$ROOTFS_SEC" <<'PART'
import struct, sys
path, lba, sec = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(path, 'r+b') as f:
    f.seek(446)
    f.write(struct.pack('<B3sB3sII', 0, b'\x00\x02\x00', 0x83,
                        b'\xfe\xff\xff', lba, sec))
    f.seek(510)
    f.write(b'\x55\xaa')
PART
    dd if="$ROOTFS" of="$OUT" bs=512 seek="$ROOTFS_LBA" conv=notrunc status=none
fi

echo "[4/5] 自检"
# MBR 末尾必须有 55AA
[ "$(xxd -p -l 2 -s 510 "$OUT")" = "55aa" ] || { echo "MBR 缺少 55AA" >&2; exit 1; }
# 内核 Multiboot 头必须是 1BADB002
MAGIC=$(xxd -p -l 4 -s $((100 * 512)) "$OUT")
[ "$MAGIC" = "02b0ad1b" ] || { echo "内核 Multiboot 魔数不对: $MAGIC" >&2; exit 1; }
if [ -n "$ROOTFS" ]; then
    python3 - "$OUT" "$ROOTFS_LBA" "$ROOTFS_SEC" <<'PART'
import struct, sys
path, lba, sec = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(path, 'rb') as f:
    f.seek(446)
    ent = f.read(16)
status, _chs, ptype, _che, plba, psec = struct.unpack('<B3sB3sII', ent)
assert ptype == 0x83, f"分区类型不是 0x83: {ptype:#x}"
assert plba == lba and psec == sec, f"分区 LBA/扇区不匹配: {plba}/{psec}"
PART
fi

echo "[5/5] 完成: $OUT ($(du -h "$OUT" | cut -f1))"
echo "  BIOS 启动顺序: MBR -> stage2(LBA34) -> kernel(LBA100) -> udesk"
if [ -n "$ROOTFS" ]; then
    echo "  rootfs: $ROOTFS ($ROOTFS_SEC 扇区 @ LBA $ROOTFS_LBA)"
fi
