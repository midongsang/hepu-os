#!/bin/bash
# HEPU QEMU 稳定启动脚本（旧交互 helper）
# 每次运行使用独立 mktemp 目录与自身子进程 PID，不写固定 /tmp 路径。
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1
RUN=$(mktemp -d "${TMPDIR:-/tmp}/hepu-start-qemu.XXXXXX") || { echo "无法创建临时目录"; exit 1; }
QEMU_BIN="${HEPU_QEMU_BIN:-}"
if [ -z "$QEMU_BIN" ] && [ -x "$PWD/tools/qemu/x/usr/bin/qemu-system-x86_64" ]; then
    QEMU_BIN="$PWD/tools/qemu/x/usr/bin/qemu-system-x86_64"
fi
[ -n "$QEMU_BIN" ] || QEMU_BIN=$(command -v qemu-system-x86_64 2>/dev/null || true)
[ -n "$QEMU_BIN" ] && [ -x "$QEMU_BIN" ] || { echo "找不到 qemu-system-x86_64"; exit 1; }
if [ -d "$PWD/tools/qemu/x/usr/lib/x86_64-linux-gnu" ]; then
    export LD_LIBRARY_PATH="$PWD/tools/qemu/x/usr/lib/x86_64-linux-gnu:$PWD/tools/qemu/x/usr/lib:$PWD/tools/qemu/x/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
QEMU_L_ARGS=()
[ -d "$PWD/tools/qemu/x/usr/share/qemu" ] && QEMU_L_ARGS=(-L "$PWD/tools/qemu/x/usr/share/qemu")
[ -n "${HEPU_QEMU_DATADIR:-}" ] && QEMU_L_ARGS=(-L "$HEPU_QEMU_DATADIR")
nohup "$QEMU_BIN" "${QEMU_L_ARGS[@]}" -m 256M -nic none -vga std -display none \
  -kernel build_v250/kernel.elf -hda build/ext2disk.img \
  -monitor unix:"$RUN/hmon.sock",server,nowait \
  -serial file:"$RUN/hserial.log" >"$RUN/qemu_out.log" 2>&1 < /dev/null &
QEMU_PID=$!
printf '%s\n' "$QEMU_PID" > "$RUN/qemu.pid"
sleep 3
if kill -0 "$QEMU_PID" 2>/dev/null; then
    echo "QEMU alive pid=$QEMU_PID run_dir=$RUN"
else
    echo "QEMU exited (pid=$QEMU_PID, see $RUN/qemu_out.log)"
fi
