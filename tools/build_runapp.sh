#!/bin/sh
# Build hepu-runapp (musl static, Linux ABI compatible ELF for HepuOS).
set -eu
PROJECT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-"$PROJECT/build_x86_64/hepu-runapp"}
CC=${HEPU_MUSL_GCC:-}
if [ -z "$CC" ]; then
    for c in musl-gcc /home/user/hepu-cache/musl64/bin/musl-gcc; do
        if command -v "$c" >/dev/null 2>&1 || [ -x "$c" ]; then CC=$c; break; fi
    done
fi
if [ -z "$CC" ]; then
    echo "[build_runapp] SKIP: musl-gcc not found (set HEPU_MUSL_GCC)" >&2
    exit 0
fi
mkdir -p "$(dirname "$OUT")"
NOTE_O="$PROJECT/build_x86_64/gnu_abi_note_runapp.o"
gcc -c "$PROJECT/tools/hug/gnu_abi_note.S" -o "$NOTE_O"
"$CC" -static -O2 -Wall -Wextra -no-pie -Wl,-Ttext-segment=0x40000000 \
    -o "$OUT" "$PROJECT/tools/runapp/hepu_runapp.c" "$NOTE_O"
echo "[build_runapp] built $OUT ($(stat -c%s "$OUT") bytes)"
