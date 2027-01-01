#!/usr/bin/env bash
# 准备 P0 性能基线镜像副本：注入 /bin/perf_probe.elf，并跳过 OOBE/开机锁屏。
# 用法：bash tools/build_perf_image.sh <base.img> <out.img> <perf_probe.elf>
# 只改输出副本，不动输入镜像；QEMU 基线运行用 snapshot=on。
set -eu
BASE=${1:?base image}
OUT=${2:?output image}
PROBE=${3:?perf probe elf}
PART=$(mktemp /tmp/hepu-perf-part.XXXXXX)
TMP=$(mktemp -d /tmp/hepu-perf-cfg.XXXXXX)
trap 'rm -f "$PART"; rm -rf "$TMP"' EXIT

cp --sparse=always "$BASE" "$OUT"
dd if="$OUT" of="$PART" bs=512 skip=13000 count=458752 status=none

HASH=$(python3 -c 'import hashlib; print(hashlib.sha256(b"hepu").hexdigest())')
printf 'user=hepu\nrole=2\nhash=%s\nadminhash=%s\n' "$HASH" "$HASH" > "$TMP/account.conf"
printf 'oobe_done=1\nlock=0\nlang=zh\nutc_offset_min=480\n' > "$TMP/system.conf"
printf 'zh\n' > "$TMP/lang.conf"

for path in /bin/perf_probe.elf /account.conf /system.conf /lang.conf; do
    debugfs -w -R "rm $path" "$PART" >/dev/null 2>&1 || true
done
debugfs -w -R "write $PROBE /bin/perf_probe.elf" "$PART" >/dev/null
echo "set_inode_field /bin/perf_probe.elf mode 0100755" | debugfs -w "$PART" >/dev/null
debugfs -w -R "write $TMP/account.conf /account.conf" "$PART" >/dev/null
debugfs -w -R "write $TMP/system.conf /system.conf" "$PART" >/dev/null
debugfs -w -R "write $TMP/lang.conf /lang.conf" "$PART" >/dev/null

dd if="$PART" of="$OUT" bs=512 seek=13000 conv=notrunc status=none
sha256sum "$OUT"
