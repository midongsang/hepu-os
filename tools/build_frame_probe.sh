#!/bin/bash
# 构建 P3-0 的 32 位 Xash 帧提交探针（无需宿主 32 位 libc 开发包）。
# 用法: bash tools/build_frame_probe.sh [输出路径]
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-/tmp/xash-frame-probe.so}
gcc -m32 -O2 -fPIC -shared -nostdlib -fno-stack-protector -fno-builtin \
    -Wl,-z,notext -o "$OUT" tools/frame_probe.c
file "$OUT"
readelf -h "$OUT" | grep -E "Class|Machine"