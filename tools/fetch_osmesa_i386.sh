#!/bin/bash
# fetch_osmesa_i386.sh —— 取 M2-06 探针要用的 i386 预编译 Mesa/OSMesa 运行库
#
# 只解包、不装系统（没有 root）：所有 .so 落到 $OUT，再由 tools/install_osmesa_img.py
# 写进测试镜像的 /usr/lib/i386-linux-gnu。
#
# 版本刻意选 Debian **jessie** 的 mesa 10.3.2：classic swrast，依赖只有
# libglapi / libc / libstdc++ / libgcc，**不拖 LLVM**。
# 试过 bullseye 的 20.3.5（gallium llvmpipe）：硬依赖 libLLVM-11.so.1（75 MB），
# 现内核 mmap arena 只有 56 MB，加载即失败（OPEN-M2-06-01）。
# jessie 已归档，只能走 archive.debian.org（文件名带 +deb8u1）。
set -euo pipefail
OUT=${HEPU_OSMESA_LIB:-$HOME/hepu-cache/osmesa10}
DEBS=${HEPU_OSMESA_DEBS:-$HOME/hepu-cache/debs}
BASE=https://archive.debian.org/debian/pool/main

mkdir -p "$OUT" "$DEBS"
FILES=(
  "m/mesa/libosmesa6_10.3.2-1+deb8u1_i386.deb"
  "m/mesa/libglapi-mesa_10.3.2-1+deb8u1_i386.deb"
)
for f in "${FILES[@]}"; do
  n=$(basename "$f")
  [ -s "$DEBS/$n" ] || curl -sSL --max-time 180 -o "$DEBS/$n" "$BASE/$f"
  dpkg-deb -x "$DEBS/$n" "$OUT"
done

# libstdc++/libgcc：宿主 i386 sysroot 里已有同 ABI 的更版本，直接借（向下兼容）。
for cand in "$HOME/hepu-cache/i386root/usr/lib/i386-linux-gnu" \
            "$HOME/hepu-cache/i386root/lib/i386-linux-gnu"; do
  [ -d "$cand" ] || continue
  for lib in libstdc++.so.6 libstdc++.so.6.0.28 libgcc_s.so.1; do
    if [ -e "$cand/$lib" ] && [ ! -e "$OUT/usr/lib/i386-linux-gnu/$lib" ]; then
      cp -f "$cand/$lib" "$OUT/usr/lib/i386-linux-gnu/" 2>/dev/null || true
    fi
  done
done

echo "[osmesa] 解包完成: $OUT"
ls -l "$OUT"/usr/lib/i386-linux-gnu/libOSMesa.so.8