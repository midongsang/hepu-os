#!/usr/bin/env bash
# HepuOS 一键演示启动器
#
# 目标：不构建、不写系统文件，用现成 Release 镜像把桌面或保护模式拉起来。
# 运行时文件全部放在仓库 .run/ 下。
#
# 用法:
#   bash tools/demo.sh                 # 自动找最新 dist 镜像，UEFI 优先
#   bash tools/demo.sh --legacy        # 走 Legacy BIOS 镜像
#   bash tools/demo.sh --text          # 启动菜单选“保护模式”，只进文本终端
#   bash tools/demo.sh --shot 75       # 等桌面后截图到 .run/demo-*/screenshot.png
#   bash tools/demo.sh --img dist/v0.69.1/hepu64_uefi.img
#
# 依赖:
#   qemu-system-x86_64；UEFI 模式还需要 OVMF_CODE / OVMF_VARS。
#   Ubuntu/Debian: sudo apt install qemu-system-x86 ovmf
set -u

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
RUN_ROOT=${HEPU_DEMO_RUN_DIR:-"$ROOT/.run/demo"}
IMG=""
MODE="auto"                 # auto | uefi | legacy
TEXT_MODE=0
SHOT=0
SHOT_AFTER=75
SHOT_TIMEOUT=120
DISPLAY_MODE=""
DRY_RUN=0
MEMORY=1024
SMP=2

usage() {
    cat <<'EOF'
HepuOS 一键演示启动器

用法:
  bash tools/demo.sh                 # 自动找最新 dist 镜像，UEFI 优先
  bash tools/demo.sh --legacy        # 走 Legacy BIOS 镜像
  bash tools/demo.sh --text          # 启动菜单选“保护模式”，只进文本终端
  bash tools/demo.sh --shot 75       # 等桌面后截图到 .run/demo-*/screenshot.png
  bash tools/demo.sh --img dist/v0.69.1/hepu64_uefi.img

选项:
  --img PATH        使用指定镜像
  --uefi            强制 UEFI（默认优先）
  --legacy          强制 Legacy BIOS
  --text            启动保护模式（文本 80x25）
  --shot [SEC]      等桌面后截图并退出，最多等 SEC 秒，默认 75
  --timeout SEC     保护模式等待上限，默认 120 秒
  --display MODE    gtk/sdl/curses/none，默认自动
  --memory MB       内存，默认 1024
  --smp N           CPU 数，默认 2
  --dry-run         只打印将执行的 QEMU 命令
  -h, --help        显示本帮助

依赖:
  qemu-system-x86_64；UEFI 模式还需要 OVMF_CODE / OVMF_VARS。
  Ubuntu/Debian: sudo apt install qemu-system-x86 ovmf
EOF
}

die() {
    printf 'demo: %s\n' "$*" >&2
    exit 2
}

need_value() {
    [ $# -ge 2 ] || die "$1 需要一个参数"
}

while [ $# -gt 0 ]; do
    case "$1" in
        --img)
            need_value "$@"; IMG=$2; shift 2 ;;
        --img=*)
            IMG=${1#*=}; shift ;;
        --uefi)
            MODE=uefi; shift ;;
        --legacy|--bios)
            MODE=legacy; shift ;;
        --text)
            TEXT_MODE=1; shift ;;
        --shot)
            SHOT=1; shift
            if [ $# -gt 0 ] && [[ "$1" =~ ^[0-9]+$ ]]; then
                SHOT_AFTER=$1; shift
            fi ;;
        --shot=*)
            SHOT=1; SHOT_AFTER=${1#*=}; shift ;;
        --timeout)
            need_value "$@"; SHOT_TIMEOUT=$2; shift 2 ;;
        --timeout=*)
            SHOT_TIMEOUT=${1#*=}; shift ;;
        --display)
            need_value "$@"; DISPLAY_MODE=$2; shift 2 ;;
        --display=*)
            DISPLAY_MODE=${1#*=}; shift ;;
        --memory)
            need_value "$@"; MEMORY=$2; shift 2 ;;
        --smp)
            need_value "$@"; SMP=$2; shift 2 ;;
        --dry-run)
            DRY_RUN=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            die "未知参数: $1（用 --help 查看用法）" ;;
    esac
done

[[ "$SHOT_AFTER" =~ ^[0-9]+$ ]] || die "--shot 秒数必须是整数"
[[ "$SHOT_TIMEOUT" =~ ^[0-9]+$ ]] || die "--timeout 必须是整数"
[[ "$MEMORY" =~ ^[0-9]+$ ]] || die "--memory 必须是整数"
[[ "$SMP" =~ ^[0-9]+$ ]] || die "--smp 必须是整数"

find_qemu() {
    local cand
    if [ -n "${QEMU64:-}" ] && [ -x "$QEMU64" ]; then
        printf '%s\n' "$QEMU64"
        return 0
    fi
    cand=$(command -v qemu-system-x86_64 2>/dev/null || true)
    if [ -n "$cand" ] && [ -x "$cand" ]; then
        printf '%s\n' "$cand"
        return 0
    fi
    if [ -x "$ROOT/tools/bin/qemu-system-x86_64" ]; then
        printf '%s\n' "$ROOT/tools/bin/qemu-system-x86_64"
        return 0
    fi
    return 1
}

latest_image() {
    local name=$1 path
    path=$(find "$ROOT/dist" -type f -name "$name" -printf '%T@\t%p\n' 2>/dev/null \
        | sort -nr | head -n 1 | cut -f 2-)
    [ -n "$path" ] && printf '%s\n' "$path"
}

find_ovmf() {
    local code vars
    if [ -n "${OVMF_CODE:-}" ] || [ -n "${OVMF_VARS:-}" ]; then
        [ -n "${OVMF_CODE:-}" ] && [ -n "${OVMF_VARS:-}" ] \
            || die "OVMF_CODE 和 OVMF_VARS 必须同时设置"
        [ -f "$OVMF_CODE" ] || die "OVMF_CODE 不存在: $OVMF_CODE"
        [ -f "$OVMF_VARS" ] || die "OVMF_VARS 不存在: $OVMF_VARS"
        OVMF_CODE_PATH=$OVMF_CODE
        OVMF_VARS_PATH=$OVMF_VARS
        return 0
    fi

    # 系统 OVMF 优先；本地 .vm-assets 只作为本仓库测试环境的兜底。
    for code in \
        /usr/share/OVMF/OVMF_CODE_4M.fd \
        /usr/share/OVMF/OVMF_CODE.fd \
        /usr/share/edk2/ovmf/OVMF_CODE.fd \
        /usr/share/edk2/x64/OVMF_CODE.fd \
        /usr/share/edk2/x64/OVMF_CODE.4m.fd \
        /usr/share/qemu/OVMF_CODE.fd \
        "$ROOT/../.vm-assets/OVMF_CODE_4M.fd" \
        "$ROOT/.vm-assets/OVMF_CODE_4M.fd"
    do
        vars=${code/OVMF_CODE/OVMF_VARS}
        if [ -f "$code" ] && [ -f "$vars" ]; then
            OVMF_CODE_PATH=$code
            OVMF_VARS_PATH=$vars
            return 0
        fi
    done
    return 1
}

resolve_image() {
    local found
    if [ -n "$IMG" ]; then
        [ -f "$IMG" ] || die "镜像不存在: $IMG"
        case "$(basename "$IMG")" in
            *uefi*|*UEFI*) IMG_KIND=uefi ;;
            *) IMG_KIND=legacy ;;
        esac
        if [ "$MODE" = uefi ] && [ "$IMG_KIND" != uefi ]; then
            die "--uefi 需要 hepu64_uefi.img，当前是 $IMG"
        fi
        if [ "$MODE" = legacy ] && [ "$IMG_KIND" = uefi ]; then
            die "--legacy 需要 hepu64_single.img，当前是 $IMG"
        fi
        return 0
    fi

    if [ "$MODE" = legacy ]; then
        found=$(latest_image hepu64_single.img)
        [ -n "$found" ] || die "dist/ 下没有 hepu64_single.img；请从 Release 下载，或用 --img 指定"
        IMG=$found
        IMG_KIND=legacy
        return 0
    fi

    found=$(latest_image hepu64_uefi.img)
    if [ -n "$found" ]; then
        IMG=$found
        IMG_KIND=uefi
        return 0
    fi
    if [ "$MODE" = auto ]; then
        found=$(latest_image hepu64_single.img)
        if [ -n "$found" ]; then
            IMG=$found
            IMG_KIND=legacy
            printf 'demo: dist/ 里没有 UEFI 镜像，回退到 Legacy: %s\n' "$IMG" >&2
            return 0
        fi
    fi
    die "dist/ 下没有 hepu64_uefi.img；请从 Release 下载，或用 --img 指定"
}

QEMU=$(find_qemu) || {
    if [ "$DRY_RUN" -eq 1 ]; then
        QEMU=qemu-system-x86_64
    else
        cat >&2 <<'EOF'
demo: 找不到 qemu-system-x86_64。

Ubuntu/Debian 安装：
  sudo apt install qemu-system-x86 ovmf

安装后重新执行：
  bash tools/demo.sh
EOF
        exit 2
    fi
}

resolve_image

if [ "$IMG_KIND" = uefi ]; then
    if ! find_ovmf; then
        cat >&2 <<'EOF'
demo: 找不到 OVMF 固件（UEFI 模式需要 OVMF_CODE + OVMF_VARS）。

Ubuntu/Debian 安装：
  sudo apt install ovmf qemu-system-x86

如果只装了 Legacy BIOS，可先用：
  bash tools/demo.sh --legacy

也可以用 OVMF_CODE / OVMF_VARS 指定固件路径。
EOF
        exit 2
    fi
else
    OVMF_CODE_PATH=""
    OVMF_VARS_PATH=""
fi

if [ -d "$ROOT/tools/qemu_libs/usr/lib/x86_64-linux-gnu" ]; then
    export LD_LIBRARY_PATH="$ROOT/tools/qemu_libs/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

DATADIR=""
if [ "$QEMU" = "$ROOT/tools/bin/qemu-system-x86_64" ] && [ -d "$ROOT/tools/firmware" ]; then
    DATADIR="$ROOT/tools/firmware"
fi

STAMP=$(date +%Y%m%d-%H%M%S)
RUN="$RUN_ROOT/$STAMP-$$"
SERIAL="$RUN/serial.log"
MON="$RUN/monitor.sock"
VARS="$RUN/OVMF_VARS.fd"
QEMU_LOG="$RUN/qemu.log"

if [ "$DRY_RUN" -eq 0 ]; then
    mkdir -p "$RUN"
    if [ -n "$OVMF_VARS_PATH" ]; then
        cp -- "$OVMF_VARS_PATH" "$VARS"
        chmod u+w "$VARS"
    fi
fi

if [ -z "$DISPLAY_MODE" ]; then
    if [ "$SHOT" -eq 1 ]; then
        DISPLAY_MODE=none
    elif [ "$TEXT_MODE" -eq 1 ]; then
        if [ -t 1 ]; then DISPLAY_MODE=curses; else DISPLAY_MODE=none; fi
    elif [ -n "${DISPLAY:-}" ]; then
        DISPLAY_MODE=gtk
    else
        DISPLAY_MODE=none
    fi
fi

CMD=("$QEMU")
[ -n "$DATADIR" ] && CMD+=(-L "$DATADIR")
if [ "$IMG_KIND" = uefi ]; then
    CMD+=(
        -drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE_PATH"
        -drive "if=pflash,format=raw,file=$VARS"
    )
else
    CMD+=(-boot c)
fi
CMD+=(
    -drive "format=raw,file=$IMG,file.locking=off,snapshot=on"
    -m "$MEMORY"
    -smp "$SMP"
    -rtc base=localtime
    -vga std
    -display "$DISPLAY_MODE"
    -serial "file:$SERIAL"
    -monitor "unix:$MON,server,nowait"
    -nic none
)

print_cmd() {
    printf '  %q' "${CMD[@]}"
    printf '\n'
}

if [ "$DRY_RUN" -eq 1 ]; then
    echo "镜像: $IMG"
    echo "类型: $IMG_KIND"
    echo "QEMU: $QEMU"
    [ -n "$OVMF_CODE_PATH" ] && echo "OVMF_CODE: $OVMF_CODE_PATH"
    [ -n "$OVMF_VARS_PATH" ] && echo "OVMF_VARS: $OVMF_VARS_PATH"
    echo "显示: $DISPLAY_MODE"
    echo "运行目录: $RUN"
    printf '命令:'
    print_cmd
    exit 0
fi

QEMU_PID=""
cleanup() {
    if [ -n "$QEMU_PID" ] && kill -0 "$QEMU_PID" 2>/dev/null; then
        kill "$QEMU_PID" 2>/dev/null || true
        wait "$QEMU_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT INT TERM

monitor_send() {
    python3 - "$MON" "$1" <<'PY'
import socket
import sys
import time

path, command = sys.argv[1], sys.argv[2]
sock = None
for _ in range(50):
    try:
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sock.settimeout(1.0)
        sock.connect(path)
        break
    except OSError:
        if sock is not None:
            sock.close()
        sock = None
        time.sleep(0.1)
if sock is None:
    sys.exit(1)
try:
    try:
        sock.recv(4096)
    except socket.timeout:
        pass
    sock.sendall((command + "\n").encode())
    time.sleep(0.15)
finally:
    sock.close()
PY
}

serial_has() {
    [ -f "$SERIAL" ] && grep -aqE "$1" "$SERIAL" 2>/dev/null
}

wait_for_serial() {
    local pattern=$1 deadline=$2
    local end=$((SECONDS + deadline))
    while [ "$SECONDS" -lt "$end" ]; do
        if serial_has "$pattern"; then
            return 0
        fi
        if [ -n "$QEMU_PID" ] && ! kill -0 "$QEMU_PID" 2>/dev/null; then
            return 1
        fi
        sleep 1
    done
    return 1
}

start_qemu() {
    "${CMD[@]}" >"$QEMU_LOG" 2>&1 &
    QEMU_PID=$!
    sleep 0.5
    if ! kill -0 "$QEMU_PID" 2>/dev/null; then
        echo "demo: QEMU 启动失败，日志如下：" >&2
        sed -n '1,80p' "$QEMU_LOG" >&2
        exit 1
    fi
}

enter_text_mode() {
    local i
    for i in 1 2 3 4 5 6; do
        sleep 1
        if serial_has '\[BOOT\] Mode:|\[PROTECT\]'; then
            return 0
        fi
        monitor_send "sendkey 3" 2>/dev/null || true
        if serial_has '\[BOOT\] Mode:|\[PROTECT\]'; then
            return 0
        fi
    done
    return 1
}

capture_screen() {
    local ppm="$RUN/screenshot.ppm"
    local png="$RUN/screenshot.png"
    monitor_send "screendump $ppm" 2>/dev/null || true
    local i
    for i in $(seq 1 50); do
        [ -s "$ppm" ] && break
        sleep 0.1
    done
    if [ ! -s "$ppm" ]; then
        echo "demo: 截图失败（QEMU monitor 没有产出 screendump）" >&2
        return 1
    fi
    if command -v convert >/dev/null 2>&1; then
        convert "$ppm" "$png" >/dev/null 2>&1 && rm -f "$ppm" && {
            echo "截图: $png"
            return 0
        }
    fi
    echo "截图: $ppm"
    return 0
}

if [ "$SHOT" -eq 0 ] && [ "$TEXT_MODE" -eq 0 ]; then
    echo "镜像: $IMG"
    echo "类型: $IMG_KIND"
    echo "运行目录: $RUN"
    exec "${CMD[@]}"
fi

start_qemu
echo "镜像: $IMG"
echo "类型: $IMG_KIND"
echo "运行目录: $RUN"

if [ "$TEXT_MODE" -eq 1 ]; then
    if enter_text_mode; then
        echo "已请求保护模式（文本终端）"
    else
        echo "demo: 没有确认到保护模式标记，继续等待串口日志" >&2
    fi
    if ! wait_for_serial '\[PROTECT\]' "$SHOT_TIMEOUT"; then
        echo "demo: 保护模式未在 ${SHOT_TIMEOUT} 秒内出现，串口尾部：" >&2
        tail -n 40 "$SERIAL" 2>/dev/null >&2 || true
        exit 1
    fi
    echo "保护模式已启动"
fi

if [ "$SHOT" -eq 1 ]; then
    if [ "$TEXT_MODE" -eq 0 ]; then
        if wait_for_serial '\[DESKTOP64\]|\[Hepu Desktop\]|\[SERVICES\] gui active' "$SHOT_AFTER"; then
            sleep 2
        else
            echo "demo: 未在 ${SHOT_AFTER}s 内检测到桌面标记，直接截图" >&2
        fi
    else
        sleep 2
    fi
    capture_screen
    monitor_send "quit" 2>/dev/null || true
    exit 0
fi

# --text 交互模式：保持 curses/显示窗口，直到用户退出 QEMU。
wait "$QEMU_PID"
