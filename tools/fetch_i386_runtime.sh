#!/usr/bin/env bash
# 取 i386 glibc 运行时（ld-linux.so.2 + libc.so.6），供 M1-06 镜像打包。
# /tmp 会被环境清理；重跑本脚本即可恢复：
#   bash tools/fetch_i386_runtime.sh
set -eu
DEST=${1:-/tmp/i386root}
DEB=/tmp/libc6_2.35-0ubuntu3_i386.deb
URL=http://archive.ubuntu.com/ubuntu/pool/main/g/glibc/libc6_2.35-0ubuntu3_i386.deb
if [ ! -f "$DEB" ]; then
    echo "[i386] downloading libc6 i386"
    curl -fSL -o "$DEB" "$URL"
fi
rm -rf "$DEST"
mkdir -p "$DEST"
dpkg-deb -x "$DEB" "$DEST"
test -f "$DEST/lib/i386-linux-gnu/ld-linux.so.2"
test -f "$DEST/lib/i386-linux-gnu/libc.so.6"
echo "[i386] runtime at $DEST"
