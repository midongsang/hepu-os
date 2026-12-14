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
gcc -O2 -fPIC -shared -o "$OUT/libm1probe.so" "$SRC/libm1probe.c"
echo "built libm1probe.so"
ls -l "$OUT"
