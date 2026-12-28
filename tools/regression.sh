#!/bin/bash
# ============================================================================
# 赫普OS 自动回归脚本 (E-43)
# 用法: bash tools/regression.sh [qemu_boot_seconds]
# 流程: 启动 QEMU -> 等 shell -> 跑 ktest(全部 KUnit+压力) -> schtest(调度压力)
#       -> 检查 QEMU 存活/canary -> 输出回归结论
# 依赖: python3 + QEMU 环境(与开发环境一致)
# ============================================================================
set -u
cd "$(dirname "$0")/.."
BOOT_SECONDS="${1:-188}"
PASS=0; FAIL=0

log() { echo "[REGR] $*"; }
fail() { log "FAIL: $*"; FAIL=$((FAIL+1)); }
ok()   { log "ok: $*"; PASS=$((PASS+1)); }

RUN_DIR=$(mktemp -d "${TMPDIR:-/tmp}/hepu-regression.XXXXXX") || { log "FAIL: mktemp"; exit 1; }
MON="$RUN_DIR/hmon.sock"
LOG="$RUN_DIR/hserial.log"
QEMU_OUT="$RUN_DIR/qemu_out.log"
QEMU_PID=""
CLEANED=0
cleanup() {
    [ "$CLEANED" = 1 ] && return
    CLEANED=1
    if [ -n "${QEMU_PID:-}" ]; then
        kill -TERM "$QEMU_PID" 2>/dev/null || true
        for _ in 1 2 3 4 5; do kill -0 "$QEMU_PID" 2>/dev/null || break; sleep 0.1; done
        kill -KILL "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
        QEMU_PID=""
    fi
    if [ "${HEPU_KEEP_RUN:-0}" = 1 ]; then
        log "保留运行目录: $RUN_DIR"
    else
        rm -rf "$RUN_DIR"
    fi
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM

# 1) 启动 QEMU（只回收本次子进程，不复用固定 /tmp 路径）
QEMU_BIN="${HEPU_QEMU_BIN:-}"
[ -n "$QEMU_BIN" ] || QEMU_BIN="$PWD/tools/qemu/x/usr/bin/qemu-system-x86_64"
if [ ! -x "$QEMU_BIN" ]; then
    QEMU_BIN=$(command -v qemu-system-x86_64 2>/dev/null || true)
fi
[ -n "$QEMU_BIN" ] && [ -x "$QEMU_BIN" ] || { fail "找不到 qemu-system-x86_64"; exit 1; }
for oldlib in "$PWD/tools/qemu/x/usr/lib/x86_64-linux-gnu" "$PWD/tools/qemu/x/usr/lib" "$PWD/tools/qemu/x/lib/x86_64-linux-gnu"; do
    [ -d "$oldlib" ] && LD_LIBRARY_PATH="$oldlib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
done
export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-}"
QEMU_DATADIR="${HEPU_QEMU_DATADIR:-}"
[ -n "$QEMU_DATADIR" ] || QEMU_DATADIR="$PWD/tools/qemu/x/usr/share/qemu"
QEMU_L_ARGS=()
[ -d "$QEMU_DATADIR" ] && QEMU_L_ARGS=(-L "$QEMU_DATADIR")
"$QEMU_BIN" "${QEMU_L_ARGS[@]}" -m 256M -nic none -vga std \
  -display none -kernel build_v250/kernel.elf -hda build/ext2disk.img \
  -monitor unix:"$MON",server,nowait -serial file:"$LOG" \
  >"$QEMU_OUT" 2>&1 < /dev/null &
QEMU_PID=$!
log "QEMU started pid=$QEMU_PID, waiting ${BOOT_SECONDS}s for shell (run_dir=$RUN_DIR)..."
sleep "$BOOT_SECONDS"
if ! kill -0 "$QEMU_PID" 2>/dev/null; then fail "QEMU died before shell"; exit 1; fi
ok "QEMU alive after boot"

# 2) 交互 helper (python)
python3 - "$MON" <<'PYEOF'
import socket, sys, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(sys.argv[1])
def sk(k, d=0.09):
    s.sendall(f'sendkey {k}\n'.encode()); time.sleep(d)
def line(txt):
    for ch in txt:
        sk('spc' if ch == ' ' else ch)
    sk('ret', 0.6)
line('ktest'); time.sleep(8)
line('schtest'); time.sleep(17)
line('ps'); time.sleep(1)
line('canary'); time.sleep(1.5)
s.close()
PYEOF

# 3) 屏幕断言
SCR=$(python3 tools/vgaread.py "$MON" 2>/dev/null)
echo "$SCR" | grep -q "ISR 6" && fail "ISR 6 (invalid opcode) during regression" || ok "no ISR 6"
echo "$SCR" | grep -q "halted" && fail "kernel halted" || ok "no halt"
echo "$SCR" | grep -q "ALL PASS" && ok "ktest all pass" || fail "ktest did not report ALL PASS"
echo "$SCR" | grep -q "1 ok, 0 overflow" && ok "canary ok" || fail "canary not ok"
echo "$SCR" | grep -q "kmalloc_stress" && ok "stress suite ran" || fail "stress suite not shown"

# 4) 收尾
cleanup
log "=========== REGRESSION RESULT: PASS=$PASS FAIL=$FAIL ==========="
[ "$FAIL" -eq 0 ] && exit 0 || exit 1
