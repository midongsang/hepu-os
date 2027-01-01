#!/usr/bin/env bash
# 构建 P0 性能基线探针（独立于 user/Makefile，不触碰用户 WIP）。
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-/tmp/hepu-perf-probe.elf}
TMP=$(mktemp -d /tmp/hepu-perf-probe-build.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
gcc -m64 -march=x86-64 -mtune=generic -ffreestanding -fcf-protection=none \
    -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -nodefaultlibs \
    -O2 -Wall -Wextra \
    -I"$ROOT/user" -I"$ROOT/kernel/include" \
    -c "$ROOT/tools/perf_probe.c" -o "$TMP/perf_probe.o"
ld -m elf_x86_64 -nostdlib -static -T "$ROOT/user/user.ld" \
   -o "$OUT" "$TMP/perf_probe.o"
echo "built $OUT"
