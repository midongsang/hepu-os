#!/bin/bash
# ============================================================================
# 32 位全链路取证：菜单 -> down+ret 选 Hepu OS 32-bit -> 加载屏 -> 锁屏(若有) -> 桌面
# 每个状态 4 帧；32 位在本树兜底关闭锁屏，若确实无锁屏页，如实记为 N/A，不伪装。
# 用法: bash tools/regress/boot32.sh
# ============================================================================
set -u
source "$(dirname "$0")/env.sh"
source "$REGRESS_DIR/lib_qemu.sh"

OUT="$EV/frames32"
SER="$OUT/ser.log"
mkdir -p "$OUT"

exec {qfd}>"$QEMU_LOCK"
flock -w 2400 "$qfd" || { log "等不到 QEMU 锁"; exit 1; }

# 32 位内核只接 i8042 PS/2 键盘/鼠标（IRQ1/IRQ12），USB HID 在 32 位没有
# 消费方；本回归入口走纯 PS/2 设备集（q_start 第二参 ps2），不再挂 qemu-xhci/
# usb-kbd/usb-mouse。其余脚本仍保留默认 USB 设备集，语义不变。
q_start "$SER" ps2
log "QEMU started (PS/2 only), inst=$INST vnc=:$VNCPORT"

# ---- 1) 菜单 4 帧 ----
sleep 7
for i in 1 2 3 4; do
  log "menu frame $i"
  q_dump "$OUT/menu_$i.ppm" "$OUT/menu_$i.png"
  sleep 1.2
done

# ---- 2) 选择 32 位：菜单代码对数字键 '2' 即时选中 MODE_32 并引导（无需 ret）----
q_sendkey 2; sleep 1.5

# ---- 3) 加载屏 4 帧 ----
for i in 1 2 3 4; do
  log "loading frame $i"
  q_dump "$OUT/loading_$i.ppm" "$OUT/loading_$i.png"
  sleep 1.0
done

# ---- 4) 等待 32 位内核早期标记 ----
if q_wait_for "SERIAL.*16550|INITRD|elastic free" 70 "$SER"; then
  log "32-bit kernel marker hit"
else
  log "WARN: 32-bit 内核标记 70s 内未出现（可能菜单选择未生效或内核未起）"
fi

# ---- 5) 桌面优先取帧：32 用户态早期可能崩溃，先抓桌面再探锁屏 ----
DESKTOP_MARKER=0
if q_wait_for "elastic free desktop init done|Desktop running" 60 "$SER"; then
  DESKTOP_MARKER=1
  log "32-bit desktop marker hit"
fi
q_wait_for "first frame via registry" 8 "$SER" || true

DESKTOP_FRAMES=0
for i in 1 2 3 4; do
  if ! q_alive; then log "QEMU 已退出，停止取帧"; break; fi
  if q_dump "$OUT/desktop_$i.ppm" "$OUT/desktop_$i.png"; then
    DESKTOP_FRAMES=$i
  fi
  sleep 1.5
done

# ---- 6) 锁屏：32 位本树兜底关闭锁屏；短窗口探测，有则截，无则记 N/A ----
LOCK_HIT=0
if q_wait_for "booting to lock" 5 "$SER"; then
  LOCK_HIT=1
  log "32-bit lock marker hit"
  sleep 3
  for i in 1 2 3 4; do
    q_alive || break
    log "lock frame $i"
    q_dump "$OUT/lock_$i.ppm" "$OUT/lock_$i.png"
    sleep 2
  done
  q_sendkey space; sleep 2.5
  q_sendkey ret;   sleep 1.5
  q_sendkey ret;   sleep 2
else
  log "32-bit 无锁屏页（lock marker 缺席），lock 状态记 N/A"
fi

# 检测二次引导（崩溃重启回灌菜单）：串口出现两次 32-bit 引导标记
BOOT_COUNT=$(grep -ac "32-bit" "$SER" 2>/dev/null || echo 0)
CRASHED=0
q_alive || CRASHED=1

{
  echo "LOCK_HIT=$LOCK_HIT"
  echo "DESKTOP_MARKER=$DESKTOP_MARKER"
  echo "DESKTOP_FRAMES=$DESKTOP_FRAMES"
  echo "BOOT_COUNT=$BOOT_COUNT"
  echo "CRASHED=$CRASHED"
} > "$OUT/state.txt"
q_stop
cp -f "$SER" "$OUT/ser.log" 2>/dev/null || true
log "32-bit chain done -> $OUT"
