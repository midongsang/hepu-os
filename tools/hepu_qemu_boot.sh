#!/bin/bash
# ============================================================================
# 赫普OS 64位 QEMU 启动回归助手 (V0.33)
# 用途: 拉起 64 位镜像, 抓串口日志, 可选注入按键/命令, 输出可判定结论
# 用法:
#   bash tools/hepu_qemu_boot.sh [--sec N] [--key KEY] [--cmd CMD]
#                               [--image IMG] [--log FILE] [--cpu CPU]
# 例:
#   bash tools/hepu_qemu_boot.sh --sec 30 --cmd "exec /bin/linux_pie_demo.elf"
# 退出码: 0=正常 1=QEMU提前挂掉
# ============================================================================
set -u
cd "$(dirname "$0")/.."

SEC=25
IMAGE="${HEPU_IMG:-}"
LOG=""
KEYS=""
CMD=""
CPU=""

while [ $# -gt 0 ]; do
    case "$1" in
        --sec)   SEC="$2"; shift 2 ;;
        --image) IMAGE="$2"; shift 2 ;;
        --log)   LOG="$2"; shift 2 ;;
        --key)   KEYS="$KEYS $2"; shift 2 ;;
        --cmd)   CMD="$2"; shift 2 ;;
        --cpu)   CPU="$2"; shift 2 ;;
        *) echo "unknown arg: $1"; exit 2 ;;
    esac
done

RUN_DIR=$(mktemp -d "${TMPDIR:-/tmp}/hepu-qemu-boot.XXXXXX") || { echo "[BOOT] 无法创建临时目录"; exit 1; }
[ -n "$IMAGE" ] || IMAGE="${TMPDIR:-/tmp}/hepu64_single.img"
[ -n "$LOG" ] || LOG="$RUN_DIR/hepu_serial.log"
MON="${HEPU_MON_SOCK:-$RUN_DIR/hepu_mon.sock}"
QEMU_OUT="$RUN_DIR/hepu_qemu_out.log"
QEMU_PID=""
CLEANED=0
cleanup() {
    [ "$CLEANED" = 1 ] && return
    CLEANED=1
    if [ -n "${QEMU_PID:-}" ]; then
        if [ "${HEPU_KEEP_QEMU:-0}" = 1 ] && kill -0 "$QEMU_PID" 2>/dev/null; then
            echo "[BOOT] 保留 QEMU 运行 pid=$QEMU_PID (运行目录 $RUN_DIR)"
        else
            kill -TERM "$QEMU_PID" 2>/dev/null || true
            for _ in 1 2 3 4 5; do kill -0 "$QEMU_PID" 2>/dev/null || break; sleep 0.1; done
            kill -KILL "$QEMU_PID" 2>/dev/null || true
        fi
        wait "$QEMU_PID" 2>/dev/null || true
        QEMU_PID=""
    fi
    if [ "${HEPU_KEEP_QEMU:-0}" = 1 ] || [ "${HEPU_KEEP_RUN:-0}" = 1 ]; then
        echo "[BOOT] 保留运行目录: $RUN_DIR"
    else
        rm -rf "$RUN_DIR"
    fi
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM

# QEMU 查找：优先系统安装的，其次项目内打包的。
# V0.33: 沙箱环境会周期性重置，apt 装的 qemu 与项目内 tools/qemu/ 打包副本
#        都可能被抹掉，所以这里逐个探测，并在都不可用时给出明确的恢复指引。
QEMU=""
for cand in "$(command -v qemu-system-x86_64 2>/dev/null)" \
            "$PWD/tools/qemu/x/usr/bin/qemu-system-x86_64"; do
    if [ -n "$cand" ] && [ -x "$cand" ]; then QEMU="$cand"; break; fi
done
if [ -z "$QEMU" ]; then
    echo "[BOOT] 找不到 qemu-system-x86_64。"
    echo "       沙箱重置会抹掉 apt 安装的包 —— 跑 'bash tools/env_restore.sh' 一键恢复。"
    exit 1
fi

# BIOS 固件：优先项目内的 bios-256k.bin；没有就让 QEMU 用自带的 seabios
# （QEMU 7.2 自带 /usr/share/seabios/bios-256k.bin，不指定 -bios 即可）。
FW=tools/firmware/bios-256k.bin
BIOS_ARG=""
[ -f "$FW" ] && BIOS_ARG="-bios $FW"

[ -f "$IMAGE" ] || { echo "[BOOT] 镜像不存在: $IMAGE"; exit 1; }
rm -f "$LOG" "$MON"

CPU_ARG=""
[ -n "$CPU" ] && CPU_ARG="-cpu $CPU"
QEMU_L_ARGS=()
[ -n "${HEPU_QEMU_DATADIR:-}" ] && QEMU_L_ARGS=(-L "$HEPU_QEMU_DATADIR")

"$QEMU" "${QEMU_L_ARGS[@]}" \
    -m 512M \
    $CPU_ARG \
    $BIOS_ARG \
    -drive format=raw,file="$IMAGE",snapshot=on \
    -vga std -display none \
    -net none \
    -monitor unix:"$MON",server,nowait \
    -serial file:"$LOG" \
    >"$QEMU_OUT" 2>&1 </dev/null &
QEMU_PID=$!

sleep 1
if ! kill -0 "$QEMU_PID" 2>/dev/null; then
    echo "[BOOT] QEMU 启动失败 (pid=$QEMU_PID)"
    cat "$QEMU_OUT" 2>/dev/null
    wait "$QEMU_PID" 2>/dev/null || true
    QEMU_PID=""
    exit 1
fi
echo "[BOOT] qemu pid=$QEMU_PID, 等待 ${SEC}s${CPU:+ (cpu=$CPU)}, run_dir=$RUN_DIR"

# 按键 / 命令注入（等 stage2 菜单过去、桌面起来之后再打）
if [ -n "$KEYS" ] || [ -n "$CMD" ]; then
    sleep 8
    python3 - "$MON" "$KEYS" "$CMD" <<'PYEOF'
import os, socket, sys, time
mon, keys, cmd = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(mon)
except Exception as e:
    print("[BOOT] monitor 连接失败:", e); sys.exit(0)

def sk(k, d=0.12):
    s.sendall(f'sendkey {k}\n'.encode()); time.sleep(d)

for k in keys.split():
    sk(k, 0.8)

if cmd:
    # 等桌面/终端起来再敲命令
    time.sleep(float(os.environ.get('HepuCmdDelay', '14')))
    for ch in cmd:
        sk('spc' if ch == ' ' else ch, 0.05)
    sk('ret', 1.2)
s.close()
PYEOF
fi

sleep "$SEC"

if ! kill -0 "$QEMU_PID" 2>/dev/null; then
    echo "[BOOT] QEMU 已退出（异常）"
    tail -40 "$LOG" 2>/dev/null
    exit 1
fi
echo "[BOOT] QEMU 存活"
echo "===== 串口日志尾部 ====="
tail -${TAIL:-60} "$LOG" 2>/dev/null
echo "===== 日志文件: $LOG ====="
