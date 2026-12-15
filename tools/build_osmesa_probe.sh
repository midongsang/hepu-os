#!/bin/bash
# build_osmesa_probe.sh —— M2-06 探针构建：把 OSMesa 三角形探针编成 i386 动态 ELF
#
# 依赖（都是 Debian i386 现成包解出来的，不自己编 Mesa）：
#   $HEPU_OSMESA_LIB/lib/i386-linux-gnu/libOSMesa.so.8   见 tools/fetch_osmesa_i386.sh
# 用法：
#   HEPU_I386_SYSROOT=~/hepu-cache/i386sys bash tools/build_osmesa_probe.sh
set -euo pipefail

SYSROOT=${HEPU_I386_SYSROOT:-$HOME/hepu-cache/i386sys}
OSMESA=${HEPU_OSMESA_LIB:-$HOME/hepu-cache/osmesa}
SRC=${HEPU_OSMESA_SRC:-$(dirname "$0")/../user/apps/linux_m1/gl_osmesa_tri.c}
OUT=${HEPU_OUT:-$HOME/hepu-cache/gltri.elf}

[ -d "$SYSROOT" ] || { echo "缺 i386 sysroot: $SYSROOT"; exit 1; }
L=""
for cand in "$OSMESA"/usr/lib/i386-linux-gnu/libOSMesa.so.8 "$OSMESA"/lib/i386-linux-gnu/libOSMesa.so.8; do
  [ -e "$cand" ] && { L=$cand; break; }
done
[ -n "$L" ] || { echo "缺 libOSMesa.so.8（先跑 tools/fetch_osmesa_i386.sh）"; exit 1; }

LIBGCC=$(dirname "$(find "$SYSROOT" -name libgcc.a | head -1)")
gcc -m32 --sysroot="$SYSROOT" -B"$LIBGCC"/ \
  -O2 -fno-pie -no-pie \
  -Wl,-Ttext-segment=0x50000000 -Wl,--build-id=none \
  -Wl,--allow-shlib-undefined \
  -o "$OUT" "$SRC" \
  -L"$(dirname "$L")" -l:libOSMesa.so.8 -lm

echo "[osmesa-probe] ok: $OUT"
readelf -d "$OUT" | grep NEEDED || true