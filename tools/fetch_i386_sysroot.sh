#!/usr/bin/env bash
# 取 i386 编译 sysroot（头文件 + libgcc），供 M2-02/M2-03 探针与 SDL 静态库构建。
# /tmp 会被环境清理；重跑本脚本即可恢复：
#   bash tools/fetch_i386_sysroot.sh [/tmp/i386sys]
#
# 只需要 dpkg-deb + curl，不要求宿主开 i386 多架构（不跑 apt install :i386）。
set -eu
DEST=${1:-/tmp/i386sys}
BASE=http://archive.ubuntu.com/ubuntu/pool/main
LIBGCC11=$(ls /tmp/libgcc-11-dev_*_i386.deb 2>/dev/null | head -1 || true)

rm -rf "$DEST"
mkdir -p "$DEST" /tmp/i386debs

fetch() {  # $1=文件名 $2=URL
    [ -f "/tmp/i386debs/$1" ] || curl -fSL -o "/tmp/i386debs/$1" "$2"
    dpkg-deb -x "/tmp/i386debs/$1" "$DEST"
}

fetch libc6-dev_2.35-0ubuntu3_i386.deb \
    "$BASE/g/glibc/libc6-dev_2.35-0ubuntu3_i386.deb"
fetch libc6_2.35-0ubuntu3_i386.deb \
    "$BASE/g/glibc/libc6_2.35-0ubuntu3_i386.deb"
fetch libgcc-s1_12-20220319-1ubuntu1_i386.deb \
    "$BASE/g/gcc-12/libgcc-s1_12-20220319-1ubuntu1_i386.deb"
fetch libgcc-11-dev_11.2.0-19ubuntu1_i386.deb \
    "$BASE/g/gcc-11/libgcc-11-dev_11.2.0-19ubuntu1_i386.deb"

test -f "$DEST/usr/include/i386-linux-gnu/gnu/stubs-32.h"
test -n "$(find "$DEST/usr/lib/gcc/i686-linux-gnu" -name libgcc.a 2>/dev/null | head -1)"
echo "[i386sys] sysroot at $DEST"