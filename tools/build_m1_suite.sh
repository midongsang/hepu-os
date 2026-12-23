#!/usr/bin/env bash
# M1 验收套件构建：用宿主 gcc/glibc 编译 6 个动态 ELF 探针。
# 探针只依赖 libc.so.6 + ld-linux-x86-64.so.2，二者已在 rootfs 里。
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$ROOT/user/apps/linux_m1
OUT=$ROOT/user/build/linux_m1
mkdir -p "$OUT"

build_one() {
    name=$1; shift
    gcc -O2 -pthread "$@" -o "$OUT/$name.elf" "$SRC/$name.c"
    echo "  built $name.elf"
}

build_one pthread_test
build_one futex_stress
build_one generic_spin
build_one smp_spin
build_one smp_spin_wait
build_one smp_spin_multi
build_one smp_spin_orphan
build_one smp_spin_sleep_cancel
build_one smp_spin_block_cancel
build_one smp_spin_tlb
build_one smp_spin_fork_ap
build_one dlopen_test
build_one tls_test
build_one sock_test
build_one proc_test
build_one fork_test
if gcc -m32 -O2 -fPIE -pie -o "$OUT/hello32.elf" "$SRC/hello32.c" 2>/dev/null; then
    echo "  built hello32.elf (i386 glibc)"
else
    echo "  skip hello32.elf (no i686 toolchain)"
fi
if gcc -m32 -nostdlib -fno-pic -c "$SRC/raw32.S" -o /tmp/raw32_m1.o 2>/dev/null && \
   ld -m elf_i386 -pie --no-dynamic-linker -e _start -o "$OUT/raw32.elf" /tmp/raw32_m1.o 2>/dev/null; then
    echo "  built raw32.elf (i386 static-pie, no libc)"
else
    echo "  skip raw32.elf (no i686 toolchain)"
fi
if gcc -m32 -nostdlib -static -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
   -Wl,--build-id=none -Wl,-Ttext-segment=0x50000000 -Wl,-e,_start \
   -o "$OUT/fb32.elf" "$SRC/fb32.c" "$SRC/fb32_sys.S" 2>/dev/null; then
    echo "  built fb32.elf (i386 raw fbdev probe)"
else
    echo "  skip fb32.elf (no i686 toolchain)"
fi
# M2-04：/dev/input/* 输入探针（evdev + mice 三字节包），不依赖 SDL。
if [ -n "${HEPU_I386_SYSROOT:-}" ] && [ -d "${HEPU_I386_SYSROOT}" ]; then
    GCCLIB2=$(find "${HEPU_I386_SYSROOT}/usr/lib/gcc/i686-linux-gnu" -name libgcc.a 2>/dev/null | head -1)
    if gcc -m32 --sysroot="${HEPU_I386_SYSROOT}" -B"$(dirname "$GCCLIB2")/" \
       -I"${HEPU_I386_SYSROOT}/usr/include" \
       -I"${HEPU_I386_SYSROOT}/usr/include/i386-linux-gnu" \
       -nostdlib -static -fno-builtin -fno-pic -fno-stack-protector \
       -fno-asynchronous-unwind-tables -O2 \
       -Wl,--build-id=none -Wl,-Ttext-segment=0x50000000 -Wl,-e,_start \
       -o "$OUT/inputtest.elf" "$SRC/inputtest.c" "$SRC/rawlibc.c" \
       "$SRC/fb32_sys.S" "$SRC/sdl_start.S" "$GCCLIB2" 2>/tmp/hepu_inputtest_build.log; then
        echo "  built inputtest.elf (i386 evdev/mice probe)"
    else
        echo "  skip inputtest.elf (link failed: /tmp/hepu_inputtest_build.log)"
    fi
else
    echo "  skip inputtest.elf (set HEPU_I386_SYSROOT)"
fi
# M2-02：SDL 1.2 fbcon 首帧探针。需要 i386 sysroot + fbcon-only libSDL.a，
# 先跑 tools/build_sdl12_fbcon.sh 得到 $HEPU_SDL_STATIC。
if [ -n "${HEPU_SDL_STATIC:-}" ] && [ -f "${HEPU_SDL_STATIC}" ] && \
   [ -n "${HEPU_I386_SYSROOT:-}" ] && [ -d "${HEPU_I386_SYSROOT}" ] && \
   [ -f "${HEPU_I386_SYSROOT}/usr/include/i386-linux-gnu/gnu/stubs-32.h" ]; then
    GCCLIB=$(find "${HEPU_I386_SYSROOT}/usr/lib/gcc/i686-linux-gnu" -name libgcc.a 2>/dev/null | head -1)
    if [ -n "$GCCLIB" ] && gcc -m32 --sysroot="${HEPU_I386_SYSROOT}" \
       -B"$(dirname "$GCCLIB")/" \
       -I"${HEPU_I386_SYSROOT}/usr/include" \
       -I"${HEPU_I386_SYSROOT}/usr/include/i386-linux-gnu" \
       -nostdlib -static -fno-builtin -fno-pic -fno-stack-protector \
       -fno-asynchronous-unwind-tables -O2 \
       -Wl,--build-id=none -Wl,-Ttext-segment=0x50000000 -Wl,-e,_start \
       -o "$OUT/sdlfb.elf" "$SRC/sdlfb.c" "$SRC/rawlibc.c" "$SRC/fb32_sys.S" \
       "$SRC/sdl_start.S" "${HEPU_SDL_STATIC}" "$GCCLIB" 2>/tmp/hepu_sdlfb_build.log; then
        echo "  built sdlfb.elf (i386 raw SDL 1.2 fbcon probe)"
        gcc -m32 --sysroot="${HEPU_I386_SYSROOT}" -B"$(dirname "$GCCLIB")/" \
           -I"${HEPU_I386_SYSROOT}/usr/include" \
           -I"${HEPU_I386_SYSROOT}/usr/include/i386-linux-gnu" \
           -nostdlib -static -fno-builtin -fno-pic -fno-stack-protector \
           -fno-asynchronous-unwind-tables -O2 -DSDLFB_EXIT_AFTER_FRAME \
           -Wl,--build-id=none -Wl,-Ttext-segment=0x50000000 -Wl,-e,_start \
           -o "$OUT/sdlfb_once.elf" "$SRC/sdlfb.c" "$SRC/rawlibc.c" "$SRC/fb32_sys.S" \
           "$SRC/sdl_start.S" "${HEPU_SDL_STATIC}" "$GCCLIB" 2>/dev/null \
           && echo "  built sdlfb_once.elf (one frame then exit)"
        gcc -m32 --sysroot="${HEPU_I386_SYSROOT}" -B"$(dirname "$GCCLIB")/" \
           -I"${HEPU_I386_SYSROOT}/usr/include" \
           -I"${HEPU_I386_SYSROOT}/usr/include/i386-linux-gnu" \
           -nostdlib -static -fno-builtin -fno-pic -fno-stack-protector \
           -fno-asynchronous-unwind-tables -O2 \
           -Wl,--build-id=none -Wl,-Ttext-segment=0x50000000 -Wl,-e,_start \
           -o "$OUT/sdlinput.elf" "$SRC/sdlinput.c" "$SRC/rawlibc.c" "$SRC/fb32_sys.S" \
           "$SRC/sdl_start.S" "${HEPU_SDL_STATIC}" "$GCCLIB" 2>/tmp/hepu_sdlinput_build.log \
           && echo "  built sdlinput.elf (SDL keyboard/mouse probe)" \
           || echo "  skip sdlinput.elf (link failed: /tmp/hepu_sdlinput_build.log)"
    else
        echo "  skip sdlfb.elf (link failed: /tmp/hepu_sdlfb_build.log)"
    fi
else
    echo "  skip sdlfb.elf (set HEPU_I386_SYSROOT and HEPU_SDL_STATIC)"
fi
gcc -O2 -fPIC -shared -o "$OUT/libm1probe.so" "$SRC/libm1probe.c"
echo "built libm1probe.so"
ls -l "$OUT"
