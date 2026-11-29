#!/bin/bash
# ============================================================================
# M4 桌面中文 UI 取证：
#   EN Settings -> 点 System 页语言行切到中文（同窗口立即刷新）
#   -> 桌面/抽屉/控制中心/Input 页/About 字体样张。
# 用法: bash tools/regress/l10n_m4_probe.sh <输出目录>
# ============================================================================
set -u
source "$(dirname "$0")/env.sh"
source "$REGRESS_DIR/lib_qemu.sh"

OUT="${1:?用法: l10n_m4_probe.sh <输出目录>}"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
SER="$OUT/ser.log"
INST="$RUN/inst/l10n-m4"
MON="$INST/mon.sock"; QMP="$INST/qmp.sock"; PID="$INST/qemu.pid"; FD="$INST/V.fd"
VNCPORT=5910
mkdir -p "$INST"; rm -f "$SER" "$MON" "$QMP" "$PID"

exec {qfd}>"$QEMU_LOCK"
flock -w 2400 "$qfd" || { log "等不到 QEMU 锁"; exit 1; }
cleanup() { [ -f "$PID" ] && kill -9 "$(cat "$PID" 2>/dev/null)" 2>/dev/null; }
trap cleanup EXIT

cp -f "$V/OVMF_VARS_4M.fd" "$FD"
qemu-system-x86_64 -L "$CHAT/.toolchain/pkg/datadir" \
  -rtc base=2026-11-27T12:00:00 \
  -drive if=pflash,format=raw,readonly=on,file="$V/OVMF_CODE_4M.fd" \
  -drive if=pflash,format=raw,file="$FD" \
  -drive format=raw,file="$IMG",file.locking=off,snapshot=on \
  -m 1024 -smp 2 -vnc 127.0.0.1:$VNCPORT \
  -monitor unix:$MON,server,nowait -qmp unix:$QMP,server,nowait \
  -serial file:"$SER" -usb -device usb-kbd -device usb-tablet \
  -vga std -nic none -daemonize -pidfile "$PID" 2>&1 | head -2

click() { python3 "$REGRESS_DIR/qmp_click.py" "$QMP" "$1" "$2" 1920 1080 click; }
rclick() { python3 "$REGRESS_DIR/qmp_click.py" "$QMP" "$1" "$2" 1920 1080 right; }
shot() { q_dump "$OUT/$1.ppm" "$OUT/$1.png" || exit 3; }

q_sendkey ret
if ! q_wait_for "lock -> login" 20 "$SER"; then q_wait_for "login -> desktop" 20 "$SER" || true; fi
q_sendkey ret
q_wait_for "login: auth failed" 8 "$SER" || true
sleep 1
q_send_text "$FIXTURE_PASSWORD"
sleep 2
q_sendkey ret
q_wait_for "login -> desktop" 30 "$SER" || { log "FAIL: 解锁失败"; exit 3; }
q_wait_for "Desktop running" 30 "$SER" || { log "FAIL: 桌面未运行"; exit 3; }
sleep 12

# 启动后 Settings 已在桌面（与 M3 Settings 取证同一夹具）；直接切 System 页
shot 00-settings-default

# System 页（英文基线）
click 780 292; sleep 2
shot 01-system-en

# Language 行：同窗口切到中文，不重启
click 950 412; sleep 3
shot 02-system-zh-inplace

# 切换后逐页确认 Settings 全部页面中文
click 780 228; sleep 2
shot 03-appearance-zh
click 780 260; sleep 2
shot 04-panels-zh
click 780 356; sleep 2
shot 05-display-zh
click 780 388; sleep 2
shot 06-accounts-zh
click 780 420; sleep 2
shot 07-battery-zh
click 780 452; sleep 2
shot 08-input-zh
# About 页（12/16/24/36px 字体样张）
click 780 324; sleep 2
shot 09-about-font-zh

# 关闭 Settings（右上 X），得到中文桌面
click 1181 188; sleep 2
shot 10-desktop-zh

# 抽屉中文应用名
click 20 300; sleep 2
shot 11-drawer-zh
# 指针移出抽屉
click 258 72; sleep 3

# 控制中心
click 1843 24; sleep 2
shot 12-control-quick-zh
# Devices / Audio 两页
click 1595 113; sleep 2
shot 13-control-devices-zh
click 1595 166; sleep 2
shot 14-control-audio-zh
click 1843 24; sleep 2

# 顶栏电源菜单
click 1873 24; sleep 2
shot 15-power-menu-zh
# 点空白关闭电源菜单，再取桌面右键菜单
click 1600 600; sleep 1
rclick 1200 600; sleep 2
shot 16-context-menu-zh
click 1600 600; sleep 1

echo "M4 L10N PROBE DONE: $OUT"
