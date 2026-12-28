#!/bin/bash
# Hepu OS 快速启动验证脚本 — 打包 + 代理 + QEMU + 截图 一键完成
# 每次运行使用独立临时目录、动态 NAT 端口与自身子进程 PID（按 PID 精确回收）。
# 用法: bash tools/run_hepu.sh [wait_seconds]
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WAIT="${1:-110}"
RUN=$(mktemp -d "${TMPDIR:-/tmp}/hepu-run.XXXXXX") || { echo "无法创建临时目录"; exit 1; }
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
cleanup() {
    if [ "${HEPU_KEEP_RUNNING:-0}" = 1 ]; then
        CLEANED=1
        echo "保留 QEMU pid=$QEMU_PID, NAT pid=$NAT_PID, 运行目录 $RUN"
    else
        stop_own
        echo "运行目录: $RUN"
    fi
}
trap cleanup EXIT
trap 'stop_own; exit 130' INT
trap 'stop_own; exit 143' TERM

echo "[1/5] 打包镜像..."
if [ -n "${HEPU_IMG:-}" ] && [ -f "${HEPU_IMG:-}" ]; then
    IMG="$HEPU_IMG"
else
    if ! HEPU_IMG="$IMG" HEPU_BUILD_DIR="$RUN/hepu64_build" bash "$ROOT/tools/make_single_img64.sh" >/dev/null 2>&1; then
        echo "打包失败"; exit 1
    fi
fi
[ -f "$IMG" ] || { echo "打包失败"; exit 1; }
echo "    镜像 OK: $IMG"

echo "[2/5] 重建 datadir..."
mkdir -p "$RUN/hepu_qemu_dd"
cp "$ROOT/tools/firmware/"* "$ROOT/tools/fwroms/"* "$RUN/hepu_qemu_dd/" 2>/dev/null || true

echo "[3/5] 启动 NAT 代理..."
NAT_PORT=$(python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
)
[ -n "$NAT_PORT" ] || { echo "    无法分配本机端口"; exit 1; }
HEPU_NAT_PORT="$NAT_PORT" HEPU_NAT_LOG="$RUN/nat.log" \
    nohup python3 "$ROOT/tools/mini_nat_proxy.py" >"$RUN/nat_console.log" 2>&1 &
NAT_PID=$!
printf '%s\n' "$NAT_PID" > "$RUN/nat.pid"
sleep 2
if kill -0 "$NAT_PID" 2>/dev/null; then
    echo "    代理 OK (pid=$NAT_PID, port=$NAT_PORT)"
else
    echo "    代理 FAIL"; tail -20 "$RUN/nat_console.log" 2>/dev/null
fi

echo "[4/5] 启动 QEMU..."
QEMU_BIN="${HEPU_QEMU_BIN:-}"
if [ -z "$QEMU_BIN" ] && [ -x "$ROOT/tools/bin/qemu-system-x86_64" ]; then
    QEMU_BIN="$ROOT/tools/bin/qemu-system-x86_64"
fi
[ -n "$QEMU_BIN" ] || QEMU_BIN=$(command -v qemu-system-x86_64 2>/dev/null || true)
[ -n "$QEMU_BIN" ] && [ -x "$QEMU_BIN" ] || { echo "    找不到 qemu-system-x86_64"; exit 1; }
if [ -d "$ROOT/tools/qemu_libs/usr/lib/x86_64-linux-gnu" ]; then
    export LD_LIBRARY_PATH="$ROOT/tools/qemu_libs/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
QEMU_L_ARGS=(-L "$RUN/hepu_qemu_dd")
if [ ! -f "$RUN/hepu_qemu_dd/bios-256k.bin" ] && [ -n "${HEPU_QEMU_DATADIR:-}" ]; then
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
echo "    QEMU bg pid=$QEMU_PID"

echo "[5/5] 等待 $WAIT 秒后截图..."
sleep "$WAIT"
python3 -c 'import socket,sys,time; s=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM); s.connect(sys.argv[1]); s.sendall(("screendump "+sys.argv[2]+"\n").encode()); time.sleep(0.5); s.close()' "$RUN/hmon.sock" "$RUN/s0.ppm" || echo "截图命令失败"
sleep 2
if convert "$RUN/s0.ppm" "$RUN/s0.png" 2>/dev/null; then
    echo "截图 OK: $RUN/s0.png"
else
    echo "截图失败(monitor 未就绪?)"
fi
grep -a "WX\|DESKTOP64\|EXCEPTION" "$RUN/qemu_wx9.log" 2>/dev/null | tail -5
echo "完成。运行目录: $RUN"
