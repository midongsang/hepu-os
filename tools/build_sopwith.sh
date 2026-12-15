#!/bin/bash
# build_sopwith.sh - 用 HepuOS 的 SDL 1.2 静态库把 sopwith（真·现成游戏，GPL）编成 i386 动态 ELF
#
# 为什么这么做：Debian 预编译的 sopwith 二进制 NEEDED libSDL-1.2.so.0，撞上"我方 .so 没有
# verdef 时 ld.so 把 GLIBC_2.x 版本需求错认到 libSDL 上"的加载器问题（见 OPEN-M2-05b-01）。
# 从源码重编可以把 SDL 静态链进来，NEEDED 只剩 libc.so.6 —— 这条组合已在动态 graywin 上验证可用。
#
# 环境变量：
#   HEPU_I386_SYSROOT  编译 sysroot（默认 ~/hepu-cache/i386sys）
#   HEPU_SDL_BUILD     SDL 源码树，需已 make 出 build/.libs/libSDL.a（默认 ~/hepu-cache/SDL-1.2.15）
#   HEPU_GAME_SRC      sopwith 源码目录（默认 ~/hepu-cache/game/sopwith-1.8.4）
#   HEPU_OUT           输出 ELF（默认 ~/hepu-cache/sopwith.elf）
set -euo pipefail

SYSROOT=${HEPU_I386_SYSROOT:-$HOME/hepu-cache/i386sys}
SDL=${HEPU_SDL_BUILD:-$HOME/hepu-cache/SDL-1.2.15}
GAME=${HEPU_GAME_SRC:-$HOME/hepu-cache/game/sopwith-1.8.4}
OUT=${HEPU_OUT:-$HOME/hepu-cache/sopwith.elf}

[ -f "$SDL/build/.libs/libSDL.a" ] || { echo "缺 libSDL.a: $SDL"; exit 1; }
[ -d "$GAME/src" ] || { echo "缺 sopwith 源码: $GAME"; exit 1; }
LIBGCC=$(dirname "$(find "$SYSROOT" -name libgcc.a | head -1)")
cd "$GAME"

# 说明：
#  -idirafter /usr/include 是补 sysroot 里缺的 linux/errno.h 与 asm/socket.h（i386 sysroot 未带内核头）。
# 不链 rawlibc：走 glibc（ld-linux.so.2 + libc.so.6），这条路已由 graywin 动态版验证。
gcc -m32 --sysroot="$SYSROOT" -B"$LIBGCC"/ \
  -I. -Isrc -I"$SDL/include" -DHAVE_CONFIG_H \
  -O2 -fno-pie -no-pie \
  -idirafter /usr/include -idirafter /usr/include/x86_64-linux-gnu \
  -Wl,-Ttext-segment=0x50000000 -Wl,--build-id=none \
  -o "$OUT" \
  src/sw*.c src/tcpcomm.c src/video.c src/sdl/video.c src/sdl/timer.c src/sdl/pcsound.c \
  "$SDL/build/.libs/libSDL.a" -lm

echo "[sopwith] ok: $OUT"
readelf -d "$OUT" | grep NEEDED || true