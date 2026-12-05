#!/usr/bin/env bash
# P1-5 /cfg /data 目标盘验收：从单分区出厂镜像派生 P2/P3，首次启动自动 mkfs，
# 写入文件后重启验证 /cfg 保留与 /data 可写；并用 host e2fsck -fn 独立校验。
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TC=$(dirname "$ROOT")/.toolchain/pkg/root2
DD=$(dirname "$ROOT")/.toolchain/pkg/datadir
WORK=${HEPU_P15_WORK:-$ROOT/build_x86_64/p15}
EVID=${HEPU_P15_EVIDENCE:-$ROOT/docs/status/evidence-p15-cfg-data-2026-12-05/raw}
JOBS=${HEPU_P15_JOBS:-4}
BASE="$WORK/p15-base.img"
IMG="$WORK/p15-3part.img"

export QEMU64=${QEMU64:-$TC/usr/bin/qemu-system-x86_64}
export QEMU_DATADIR=${QEMU_DATADIR:-$DD}
export QEMU_MODULE_DIR=${QEMU_MODULE_DIR:-$TC/usr/lib/x86_64-linux-gnu/qemu}
export LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PATH="$TC/usr/bin:$PATH"

mkdir -p "$WORK" "$EVID"

echo "[p15] build 64-bit kernel"
make -C "$ROOT/kernel/arch/x86_64" -j"$JOBS"
echo "[p15] build user programs"
make -C "$ROOT/user" -j"$JOBS"

echo "[p15] build single-partition base image"
HEPU_IMG="$BASE" HEPU_BUILD_DIR="$WORK/build" bash "$ROOT/tools/make_single_img64.sh"

echo "[p15] derive P2/P3 partition table"
cp "$BASE" "$IMG"
python3 - "$IMG" <<'PY'
import struct, sys
img = sys.argv[1]
P2_LBA, P2_SECTORS = 472000, 16384       # 8 MiB /cfg
P3_LBA, P3_SECTORS = 488500, 30000       # ~14.6 MiB /data
P4_LBA, P4_SECTORS = 519000, 5000         # ~2.4 MiB /p4 (内核 mkfs 测试)
with open(img, 'r+b') as f:
    f.seek(446)
    p1 = f.read(16)
    start = struct.unpack('<I', p1[8:12])[0]
    size = struct.unpack('<I', p1[12:16])[0]
    assert start == 13000 and size == 458752, (start, size)
    assert P2_LBA > start + size
    assert P3_LBA > P2_LBA + P2_SECTORS
    def entry(lba, sec):
        return bytes([0, 0, 0, 0, 0x83, 0, 0, 0]) + struct.pack('<II', lba, sec)
    f.seek(446 + 16)
    f.write(entry(P2_LBA, P2_SECTORS))
    f.seek(446 + 32)
    f.write(entry(P3_LBA, P3_SECTORS))
    f.seek(446 + 48)
    f.write(entry(P4_LBA, P4_SECTORS))
print('[p15] P2 lba=%d sec=%d P3 lba=%d sec=%d P4 lba=%d sec=%d' %
      (P2_LBA, P2_SECTORS, P3_LBA, P3_SECTORS, P4_LBA, P4_SECTORS))
PY

echo "[p15] phase create"
python3 "$ROOT/tools/regress/p15_cfg_data.py" "$IMG" "$WORK/create" create | tee "$EVID/create.txt"
cp "$WORK/create/serial.txt" "$EVID/serial-create.txt"

extract_part() {
    local part=$1 lba=$2 secs=$3 out=$4
    python3 - "$IMG" "$lba" "$secs" "$out" <<'PY'
import sys
img, lba, secs, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
with open(img, 'rb') as f:
    f.seek(lba * 512)
    data = f.read(secs * 512)
with open(out, 'wb') as f:
    f.write(data)
PY
}

echo "[p15] phase mount (VFS aliases)"
python3 "$ROOT/tools/regress/p15_cfg_data.py" "$IMG" "$WORK/mount" mount | tee "$EVID/mount.txt"
cp "$WORK/mount/serial.txt" "$EVID/serial-mount.txt"

echo "[p15] e2fsck P4 after in-kernel mkfs/write"
extract_part p4 519000 5000 "$WORK/p4-mkfs.part"
e2fsck -fn "$WORK/p4-mkfs.part" 2>&1 | tee "$EVID/e2fsck-p4.txt"

echo "[p15] e2fsck after create"
extract_part cfg 472000 16384 "$WORK/cfg-create.part"
extract_part data 488500 30000 "$WORK/data-create.part"
e2fsck -fn "$WORK/cfg-create.part" 2>&1 | tee "$EVID/e2fsck-create-cfg.txt"
e2fsck -fn "$WORK/data-create.part" 2>&1 | tee "$EVID/e2fsck-create-data.txt"

echo "[p15] phase check (reboot same image)"
python3 "$ROOT/tools/regress/p15_cfg_data.py" "$IMG" "$WORK/check" check | tee "$EVID/check.txt"
cp "$WORK/check/serial.txt" "$EVID/serial-check.txt"

echo "[p15] e2fsck after reboot"
extract_part cfg 472000 16384 "$WORK/cfg-check.part"
extract_part data 488500 30000 "$WORK/data-check.part"
e2fsck -fn "$WORK/cfg-check.part" 2>&1 | tee "$EVID/e2fsck-check-cfg.txt"
e2fsck -fn "$WORK/data-check.part" 2>&1 | tee "$EVID/e2fsck-check-data.txt"

echo "[p15] phase fsck --fix (P1 free count deliberately corrupted by driver)"
python3 "$ROOT/tools/regress/p15_cfg_data.py" "$IMG" "$WORK/fsck" fsck | tee "$EVID/fsck-fix.txt"
cp "$WORK/fsck/serial.txt" "$EVID/serial-fsck-fix.txt"
extract_part p1 13000 458752 "$WORK/p1-fsckfix.part"
e2fsck -fn "$WORK/p1-fsckfix.part" 2>&1 | tee "$EVID/e2fsck-fsckfix-p1.txt"

echo "[p15] phase accounts (user/group registry + auth)"
python3 "$ROOT/tools/regress/p15_cfg_data.py" "$IMG" "$WORK/accounts" accounts | tee "$EVID/accounts.txt"
cp "$WORK/accounts/serial.txt" "$EVID/serial-accounts.txt"

echo "[p15] phase accounts-reboot (persistence + delete/group guard)"
python3 "$ROOT/tools/regress/p15_cfg_data.py" "$IMG" "$WORK/accounts-reboot" accounts-reboot | tee "$EVID/accounts-reboot.txt"
cp "$WORK/accounts-reboot/serial.txt" "$EVID/serial-accounts-reboot.txt"
extract_part p1 13000 458752 "$WORK/p1-accounts.part"
e2fsck -fn "$WORK/p1-accounts.part" 2>&1 | tee "$EVID/e2fsck-accounts-p1.txt"

(cd "$WORK" && sha256sum p15-3part.img cfg-check.part data-check.part p4-mkfs.part p1-fsckfix.part p1-accounts.part) > "$EVID/sha256.txt"
echo "P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)"
