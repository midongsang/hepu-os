#!/bin/dash
# HepuOS Xash3D / CS 1.6 会话启动脚本（G0）
# 用法：/usr/bin/xash-session.sh [app_dir]
# 规范布局：/data/apps/cs16/{xash,hlds2,manifest.json,bin/...}
# 兼容旧测试布局：/root/xash + /root/hlds2
# 注意：不要用 root 脚本改系统目录；本脚本只清理自己的 X 会话并释放锁。

set -u

LOG_PREFIX="[XASH-SESSION]"
# P2 多核实测：llvmpipe 是 Xorg 内进程内线程；默认按在线 CPU 数自动开
# 多线程，但 Xorg/Xash 都被固定在 CPU0，多个 worker 在单核上只会增加
# 线程切换/同步。默认改为 1（仍可由宿主环境覆盖），且必须在启动 Xorg 前 export。
# P3-2 A/B auto: deliberately do not set LP_NUM_THREADS (llvmpipe auto)
export LIBGL_ALWAYS_SOFTWARE=1
export GALLIUM_DRIVER=llvmpipe
APP_ROOT="${1:-/data/apps/cs16}"
XORG_BIN="${XORG_BIN:-/usr/lib/xorg/Xorg}"
XORG_CONF="${XORG_CONF:-/etc/X11/xorg.conf}"
XORG_LOG="${XORG_LOG:-/tmp/xorg.log}"
XORG_DISPLAY="${XORG_DISPLAY:-:0}"
# 默认参数须保持在 HEPU_EXEC_MAX_ARGC=16 以内（含 argv0 与末尾 -log <path> 2）。
# +maxplayers 8 是 G2 关键：Xash 本地监听服务器默认 maxplayers=1，会导致队伍
# 容量为 0、无法选队/职业，进而看不到 HUD 与第一人称武器模型。
XASH_ARGS="${XASH_ARGS:--game cstrike -fullscreen -width 1024 -height 768 -nosound +maxplayers 8 +map de_dust}"

# 兼容：初始 G0 尚未迁移到 /data/apps/cs16 时，使用旧测试根下的路径。
if [ -d "$APP_ROOT/xash" ]; then
    XASH_DIR="$APP_ROOT/xash"
    BASE_DIR="$APP_ROOT/hlds2"
    CFG_DIR="${HEPKG_CFG_ROOT:-/cfg}/cs16"
elif [ -d /root/xash ]; then
    XASH_DIR=/root/xash
    BASE_DIR=/root/hlds2
    CFG_DIR="${HEPKG_CFG_ROOT:-/cfg}/cs16"
    echo "$LOG_PREFIX legacy app layout /root/xash (app_dir=$APP_ROOT missing)"
else
    echo "$LOG_PREFIX ERROR: app not installed (expected $APP_ROOT/xash or /root/xash)"
    exit 2
fi

XASH_BIN="$XASH_DIR/xash3d"
if [ ! -f "$XORG_BIN" ]; then
    echo "$LOG_PREFIX ERROR: Xorg not found: $XORG_BIN"
    exit 3
fi
if [ ! -f "$XASH_BIN" ]; then
    echo "$LOG_PREFIX ERROR: xash3d not found: $XASH_BIN"
    exit 4
fi
if [ ! -d "$BASE_DIR/cstrike" ]; then
    echo "$LOG_PREFIX ERROR: cstrike resources missing: $BASE_DIR/cstrike"
    exit 5
fi
if [ ! -f "$XORG_CONF" ]; then
    echo "$LOG_PREFIX ERROR: xorg config missing: $XORG_CONF"
    exit 6
fi

bb_rm() {
    # 首选 hepu-rm：测试根分区没有 /bin/rm，且 /bin/busybox 当前无法被 HepuOS exec。
    # 之前只剩 busybox 回退，rm 静默失败，导致 /tmp/.X0-lock 残留、下次启动
    # Xorg 报 "Server is already active for display 0"。
    if [ -f /usr/bin/hepu-rm ]; then /usr/bin/hepu-rm -rf "$@"
    elif [ -f /bin/rm ]; then /bin/rm -rf "$@"
    elif [ -f /bin/busybox ]; then /bin/busybox rm -rf "$@"
    fi
}
bb_sleep() {
    if [ -f /bin/sleep ]; then /bin/sleep "$1"
    elif [ -f /bin/busybox ]; then /bin/busybox sleep "$1"
    fi
}
bb_mkdir_p() {
    if [ -f /bin/mkdir ]; then /bin/mkdir -p "$1" 2>/dev/null && return 0; fi
    if [ -f /bin/busybox ]; then /bin/busybox mkdir -p "$1" 2>/dev/null && return 0; fi
    return 1
}

# 清掉上次异常退出留下的锁/socket（旧测试盘曾因 .X0-lock 导致 Xorg 直接退出）。
bb_rm /tmp/.X0-lock /tmp/.X11-unix/X0 "$XORG_LOG" 2>/dev/null

X_PID=""
cleanup() {
    rc=$?
    trap - EXIT INT TERM HUP
    if [ -n "$X_PID" ]; then
        if kill -0 "$X_PID" 2>/dev/null; then
            kill "$X_PID" 2>/dev/null
            wait "$X_PID" 2>/dev/null
        fi
    fi
    bb_rm /tmp/.X0-lock /tmp/.X11-unix/X0 2>/dev/null
    echo "$LOG_PREFIX cleanup done"
    echo "$LOG_PREFIX exit rc=$rc"
    exit "$rc"
}
trap cleanup EXIT INT TERM HUP

export DISPLAY="$XORG_DISPLAY"
export HOME=/tmp
echo "$LOG_PREFIX start display=$XORG_DISPLAY xash=$XASH_BIN basedir=$BASE_DIR"
# G2 注意: HepuOS exec 会换用户槽 PID, dash 的 $! (fork 子 pid) 与 Xorg
# 实际占 fb owner 的 PID 不一致, cleanup 的 kill "$X_PID" 在 QEMU 2GB 实测
# 找不到 Xorg(加 -terminate 也未触发退出)。桌面会话的兜底在 desktop64.c:
# hepu_exec 返回后若仍有 fb owner, 终止该遗留进程并释放前台。独立 shell
# 调用本脚本时的 Xorg 残留清理仍是缺口, 见状态文档。
# P3-1：Xorg 的 dbus-core 在无 system bus 时每 10s 重连并打一条 (EE)；
# HepuOS 没有 dbus daemon，把 Xorg 日志/stdio 移到 /tmp/xorg.log 而不是
# /dev/ttyS0，避免周期性噪声污染串口。Xorg 启动失败仍保留日志路径供排查。
"$XORG_BIN" -ac "$XORG_DISPLAY" -config "$XORG_CONF" -logfile "$XORG_LOG" \
    -verbose 3 -noreset -novtswitch -listen tcp -nolisten local \
    >/dev/null 2>&1 &
X_PID=$!
echo "$LOG_PREFIX xorg pid=$X_PID"

# 等 X socket 可用；/bin/xwait 是现有测试盘中的 XOpenDisplay 轮询小工具。
if [ -f /bin/xwait ]; then
    /bin/xwait
    wrc=$?
    if [ "$wrc" -ne 0 ]; then
        echo "$LOG_PREFIX ERROR: xwait rc=$wrc (Xorg pid=$X_PID log=$XORG_LOG)"
        exit 7
    fi
else
    # 回退：最多等 30 秒检查 unix socket（没有 xwait 的镜像用）
    i=0
    while [ "$i" -lt 30 ]; do
        if [ -S /tmp/.X11-unix/X0 ]; then break; fi
        if ! kill -0 "$X_PID" 2>/dev/null; then
            echo "$LOG_PREFIX ERROR: Xorg exited before display became ready"
            exit 7
        fi
        bb_sleep 1
        i=$((i + 1))
    done
    if [ "$i" -ge 30 ]; then
        echo "$LOG_PREFIX ERROR: timed out waiting for X display"
        exit 7
    fi
fi
if ! kill -0 "$X_PID" 2>/dev/null; then
    echo "$LOG_PREFIX ERROR: Xorg died after ready"
    exit 7
fi
echo "$LOG_PREFIX x ready"

# 应用配置目录（规范：/cfg/cs16）；旧盘无 /cfg 时退到 /tmp。
if [ -d "${HEPKG_CFG_ROOT:-/cfg}" ]; then
    if bb_mkdir_p "$CFG_DIR"; then XASH_HOME="$CFG_DIR"; else XASH_HOME=/tmp; fi
else
    XASH_HOME=/tmp
fi
export HOME="$XASH_HOME"
export LD_LIBRARY_PATH="$XASH_DIR:$BASE_DIR:/usr/lib/i386-linux-gnu"
export XASH3D_BASEDIR="$BASE_DIR"
export XASH3D_EXTRAS_PAK1="$XASH_DIR/valve/extras.pk3"
export LIBGL_ALWAYS_SOFTWARE=1
export GALLIUM_DRIVER=llvmpipe
export SDL_JOYSTICK_DISABLE_UDEV=1
export SDL_HIDAPI_JOYSTICK_DISABLE_UDEV=1

cd "$XASH_DIR" || exit 8
XASH_LOG="${XASH_LOG:-$XASH_HOME/xash_engine.log}"
# P3-0：若镜像内置 32 位帧探针，则仅对 xash3d 进程预加载；缺失时保持原启动路径。
FRAME_PROBE="${XASH_FRAME_PROBE:-/usr/lib/xash-frame-probe.so}"
echo "$LOG_PREFIX launching xash3d args=$XASH_ARGS"
# shellcheck disable=SC2086
if [ -f "$FRAME_PROBE" ]; then
    echo "$LOG_PREFIX frame probe=$FRAME_PROBE"
    LD_PRELOAD="$FRAME_PROBE${LD_PRELOAD:+:$LD_PRELOAD}" \
        "$XASH_BIN" $XASH_ARGS -log "$XASH_LOG" 2
else
    "$XASH_BIN" $XASH_ARGS -log "$XASH_LOG" 2
fi
xrc=$?
echo "$LOG_PREFIX xash exited rc=$xrc"
exit "$xrc"
