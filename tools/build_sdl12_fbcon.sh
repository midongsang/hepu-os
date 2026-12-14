#!/usr/bin/env bash
# M2-02：构建 fbcon-only 的 32 位 SDL 1.2 静态库。
#
# 目的：HepuOS 的 M2-02 探针不依赖 glibc（glibc i386 的 syscall wrapper 会走
# 不存在的 __kernel_vsyscall/vDSO），所以 SDL 必须静态链接，并且只保留 fbcon
# 后端，去掉 X11/ALSA/pthread/timer/loadso 等依赖。
#
# 依赖（Ubuntu/Debian 宿主）：
#   sudo dpkg --add-architecture i386
#   sudo apt-get install libc6-dev:i386 libgcc-11-dev:i386 gcc-multilib
# 产物：$HEPU_SDL_BUILD/build/.libs/libSDL.a
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SYSROOT=${HEPU_I386_SYSROOT:-/tmp/i386sys}
BUILD=${HEPU_SDL_BUILD:-/tmp/SDL-1.2.15}
SRC_URL=${HEPU_SDL_SRC_URL:-http://archive.ubuntu.com/ubuntu/pool/universe/libs/libsdl1.2/libsdl1.2_1.2.15+dfsg2.orig.tar.gz}
RIVA_URL=${HEPU_SDL_RIVA_URL:-https://raw.githubusercontent.com/libsdl-org/SDL-1.2/main/src/video/fbcon/riva_mmio.h}

if [ ! -f "$SYSROOT/usr/include/i386-linux-gnu/gnu/stubs-32.h" ]; then
    echo "缺少 i386 sysroot：$SYSROOT（先装 libc6-dev:i386，或用 HEPU_I386_SYSROOT 指定）" >&2
    exit 1
fi

if [ ! -d "$BUILD" ]; then
    mkdir -p "$BUILD"
    echo "[sdl] 下载 SDL 1.2.15 源码 ..."
    curl -fsSL "$SRC_URL" -o /tmp/sdl12.tar.gz
    tar -xzf /tmp/sdl12.tar.gz -C "$BUILD" --strip-components=1
fi

# DFSG 源码包缺 riva_mmio.h（fbcon 的 riva 驱动头），从上游补回。
if [ ! -f "$BUILD/src/video/fbcon/riva_mmio.h" ]; then
    curl -fsSL "$RIVA_URL" -o "$BUILD/src/video/fbcon/riva_mmio.h"
fi

if [ ! -f "$BUILD/Makefile" ]; then
    echo "[sdl] configure fbcon-only static ..."
    (
        cd "$BUILD"
        CFLAGS="-O2 -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
-I$SYSROOT/usr/include -I$SYSROOT/usr/include/i386-linux-gnu \
-I/usr/include -I/usr/include/x86_64-linux-gnu" \
        ./configure \
            --disable-shared --enable-static \
            --disable-audio --disable-joystick --disable-cdrom \
            --disable-threads --disable-timers --disable-loadso \
            --disable-video-x11 --disable-video-dga --disable-video-directfb \
            --disable-video-ps3 --enable-video-fbcon \
            --host=i686-linux-gnu --build=i686-linux-gnu \
            LDFLAGS="-static" \
            CC="gcc -m32 --sysroot=$SYSROOT -B$SYSROOT/usr/lib/gcc/i686-linux-gnu/11/"
    )
fi

make -C "$BUILD" -j"${HEPU_SDL_JOBS:-4}" >/tmp/hepu_sdl_build.log 2>&1 || {
    echo "SDL 构建失败，日志：/tmp/hepu_sdl_build.log" >&2
    tail -30 /tmp/hepu_sdl_build.log >&2
    exit 1
}

LIB="$BUILD/build/.libs/libSDL.a"
[ -f "$LIB" ] || { echo "未找到 $LIB" >&2; exit 1; }
echo "[sdl] $LIB"
