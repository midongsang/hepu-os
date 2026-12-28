#!/bin/bash
# 快速重建并启动 Hepu OS 测试环境
# 每次运行使用独立临时目录与本进程子 PID（按 PID 精确回收，使用 mktemp 目录）。
# 用法: bash tools/quick_run.sh [wait_sec]
set -u
cd "$(dirname "$0")/.."
ROOT="$PWD"
RUN=$(mktemp -d "${TMPDIR:-/tmp}/hepu-quick-run.XXXXXX") || { echo "无法创建临时目录"; exit 1; }
IMG="$RUN/hepu64_single.img"
NAT_PID=""
QEMU_PID=""
CLEANED=0

stop_own() {
    [ "$CLEANED" = 1 ] && return
    CLEANED=1
    for pid in "${QEMU_PID:-}" "${NAT_PID:-}"; do
        [ -n "$pid" ] || continue
        kill -TERM "$pid" 2>/dev/null || true
        for _ in 1 2 3 4 5; do kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
        kill -KILL "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
    QEMU_PID=""; NAT_PID=""
}
trap 'stop_own; exit 130' INT
trap 'stop_own; exit 143' TERM

echo "[1/4] 构建镜像..."
if [ -n "${HEPU_IMG:-}" ] && [ -f "${HEPU_IMG:-}" ]; then
    # 已有镜像直接只读挂 snapshot=on，避免并发复制/覆盖。
    IMG="$HEPU_IMG"
else
    if ! HEPU_IMG="$IMG" HEPU_BUILD_DIR="$RUN/hepu64_build" bash tools/make_single_img64.sh >/dev/null 2>&1; then
        echo "  镜像构建失败"; exit 1
    fi
fi
[ -f "$IMG" ] || { echo "  镜像不存在: $IMG"; exit 1; }
echo "  镜像 OK: $IMG"

echo "[2/4] 重建 datadir..."
mkdir -p "$RUN/datadir"
cp tools/firmware/* tools/fwroms/* "$RUN/datadir/" 2>/dev/null || true
echo "  datadir OK"

echo "[3/4] 启动 NAT 代理..."
NAT_PORT=$(python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
)
[ -n "$NAT_PORT" ] || { echo "  无法分配本机端口"; exit 1; }
HEPU_NAT_PORT="$NAT_PORT" HEPU_NAT_LOG="$RUN/nat.log" \
    nohup python3 tools/mini_nat_proxy.py >"$RUN/proxy.log" 2>&1 &
NAT_PID=$!
printf '%s\n' "$NAT_PID" > "$RUN/nat.pid"
sleep 1
if kill -0 "$NAT_PID" 2>/dev/null; then
    echo "  proxy OK (port $NAT_PORT, pid=$NAT_PID)"
else
    echo "  proxy FAIL"; tail -20 "$RUN/proxy.log" 2>/dev/null
fi

echo "[4/4] 启动 QEMU..."
QEMU_BIN="${HEPU_QEMU_BIN:-}"
if [ -z "$QEMU_BIN" ] && [ -x "$ROOT/tools/bin/qemu-system-x86_64" ]; then
    QEMU_BIN="$ROOT/tools/bin/qemu-system-x86_64"
fi
[ -n "$QEMU_BIN" ] || QEMU_BIN=$(command -v qemu-system-x86_64 2>/dev/null || true)
[ -n "$QEMU_BIN" ] && [ -x "$QEMU_BIN" ] || { echo "  找不到 qemu-system-x86_64"; stop_own; exit 1; }
if [ -d "$ROOT/tools/qemu_libs/usr/lib/x86_64-linux-gnu" ]; then
    export LD_LIBRARY_PATH="$ROOT/tools/qemu_libs/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
QEMU_L_ARGS=(-L "$RUN/datadir")
if [ ! -f "$RUN/datadir/bios-256k.bin" ] && [ -n "${HEPU_QEMU_DATADIR:-}" ]; then
    QEMU_L_ARGS=(-L "$HEPU_QEMU_DATADIR")
fi
nohup "$QEMU_BIN" "${QEMU_L_ARGS[@]}" -m 256 \
  -drive file="$IMG",format=raw,snapshot=on -display none -vga std \
  -monitor unix:"$RUN/hmon.sock",server,nowait \
  -serial file:"$RUN/qemu_wx9.log" \
  -netdev socket,id=n1,connect=127.0.0.1:"$NAT_PORT" -device e1000,netdev=n1 \
  -cpu max >"$RUN/qemu_wx9.out" 2>&1 &
QEMU_PID=$!
printf '%s\n' "$QEMU_PID" > "$RUN/qemu.pid"
echo "  QEMU 已启动 (pid=$QEMU_PID, 运行目录 $RUN)"
echo "  等待 ${1:-100}s 进入桌面后可用: printf 'screendump $RUN/x.ppm\\n' | timeout 8 nc -U $RUN/hmon.sock"
echo "  回收本次进程: kill \$(cat $RUN/qemu.pid) \$(cat $RUN/nat.pid)"
if [ "${HEPU_CLEANUP:-0}" = 1 ]; then
    sleep "${HEPU_CLEANUP_WAIT:-1}"
    stop_own
    if [ "${HEPU_KEEP_RUN:-0}" != 1 ]; then rm -rf "$RUN"; fi
else
    CLEANED=1  # 正常退出保留本次后台实例，交由用户按 pid 文件回收
fi
