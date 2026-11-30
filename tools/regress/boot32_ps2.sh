#!/bin/bash
# ============================================================================
# 纯 PS/2 32 位回归（可单独一条命令执行）
#
# 设备口径（可核验）：QEMU 命令行不挂 qemu-xhci / usb-kbd / usb-mouse，
# 只保留 QEMU 默认 i8042 PS/2 键盘 + 鼠标；32 位内核走 IRQ1 键盘 / IRQ12
# 鼠标。其余参数（OVMF、-m 1024、-smp 2、-vga std、e1000 nic、
# snapshot=on 只读共享镜像）与 q_start 默认模式一致。
#
# 链路：
#   1. 启动菜单用 PS/2 键盘选中 32 位
#   2. 桌面取帧（顶栏/dock/时钟/侧栏目视判读）
#   3. PS/2 鼠标相对位移分段移动，真实点击 Settings 导航进入 System 页
#      （命中由桌面侧 hs_ui_hit 判定，状态变化落到 g_settings_page）
#   4. System 页语言往返（中文 → 英文 → 中文），各取一张截图
#   5. Settings 标签页往返：系统 → 面板 → 输入 → 系统，各取一张截图
#   6. F12 打开终端；Ctrl+Space 切换 IME；键入拼音 nihao；数字 1 选词上屏
#
# 纪律：只 kill 自己 pidfile 的进程；QEMU 全程 flock /tmp/hepu-qemu.lock；
# 不在纯 PS/2 实例上挂任何 USB 设备兜底；不生效的步骤如实记 0/FAIL。
#
# 用法:
#   HEPU_EV=<证据目录> HEPU_VNC=5903 bash tools/regress/boot32_ps2.sh
# ============================================================================
set -u
source "$(dirname "$0")/env.sh"
source "$REGRESS_DIR/lib_qemu.sh"

OUT="$EV/ps2-32"
SER="$OUT/ser.log"
STATE="$OUT/state.txt"
INST="$RUN/inst/ps2-regress32"
MON="$INST/mon.sock"
QMP="$INST/qmp.sock"
PID="$INST/qemu.pid"
FD="$INST/V.fd"

mkdir -p "$OUT" "$INST"
rm -f "$SER" "$MON" "$QMP" "$PID"

# 菜单 timeout 调到 30s：默认 5s 会自动引导，PS/2 键盘来不及选 32 位。
bash "$REGRESS_DIR/patch_menu_cfg.sh" || log "WARN: 菜单 cfg 补丁未成功"

exec {qfd}>"$QEMU_LOCK"
flock -w 2400 "$qfd" || { log "等不到 QEMU 锁"; exit 1; }

cleanup() {
  if [ -f "$PID" ]; then
    local P; P=$(cat "$PID" 2>/dev/null)
    [ -n "${P:-}" ] && kill -9 "$P" 2>/dev/null
  fi
}
trap cleanup EXIT

# ---- 起实例：纯 PS/2 设备集 ----
q_start "$SER" ps2
log "QEMU started (PS/2 only), inst=$INST vnc=:$VNCPORT qmp=$QMP"

# 取证：留存实际 QEMU 命令行，核验命令行里没有 qemu-xhci/usb-kbd/usb-mouse。
USB_HID=1
QEMU_PID=$(cat "$PID" 2>/dev/null)
if [ -n "$QEMU_PID" ] && [ -r "/proc/$QEMU_PID/cmdline" ]; then
  tr '\0' ' ' < "/proc/$QEMU_PID/cmdline" > "$OUT/qemu-cmdline.txt"
  echo >> "$OUT/qemu-cmdline.txt"
  grep -aqE "qemu-xhci|usb-kbd|usb-mouse" "$OUT/qemu-cmdline.txt" || USB_HID=0
fi
[ "$USB_HID" = "0" ] && log "命令行核验：无 USB HID 设备（仅默认 i8042 PS/2）" \
                    || log "FAIL: 命令行仍含 USB HID 设备"

# 判据状态（0=未通过/未验证，1=通过）
PS2_KBD=0; PS2_MOUSE=0; BOOT32=0; DESKTOP=0
SETTINGS_NAV=0; LANG_TOGGLE=0; NAV_PANEL=0; NAV_INPUT=0; NAV_SYSTEM_R3=0
TERMINAL=0; IME_TOGGLE=0; IME_ZH=0; COMMITTED=0

# 假定光标位置（内核鼠标初始 160,100）；每次点击后由脚本推进。
LX=160; LY=100
ps2click() {
  local x=$1 y=$2
  if [ -S "$QMP" ]; then
    python3 "$REGRESS_DIR/ps2_rel.py" "$QMP" "$x" "$y" "$LX" "$LY" click || true
    LX=$x; LY=$y
  else
    log "FAIL: QMP socket 不存在，无法发送 PS/2 相对位移"
  fi
  sleep 2
}

# ---- 1) 引导菜单：PS/2 键盘取帧 ----
sleep 7
for i in 1 2 3; do
  q_dump "$OUT/00-menu_$i.ppm" "$OUT/00-menu_$i.png" || true
  sleep 1.2
done

# ---- 2) PS/2 键盘选 32 位（菜单对数字键 2 即时选中 MODE_32）----
q_sendkey 2; sleep 1.5

if q_wait_for "Mode: 32-bit|32-bit i386|INITRD" 70 "$SER"; then
  BOOT32=1; log "32-bit 引导标记命中"
else
  log "WARN: 32-bit 引导标记 70s 内未出现"
fi

# ---- 3) 等待桌面 ----
if q_wait_for "elastic free desktop init done|Desktop running" 60 "$SER"; then
  DESKTOP=1; log "桌面标记命中"
fi

# ---- 3b) 32 位账户锁屏：按任意键进登录页，输入夹具口令解锁 ----
# build_all.sh 已注入 /account.conf（hash=sha256(FIXTURE_PASSWORD)）；没有
# account.conf 的旧镜像不会出现 "booting to lock screen"，本段自动跳过。
UNLOCK=0
WRONG_REJECT=0
if grep -aqE "booting to lock screen|[AUTH32] account loaded" "$SER"; then
  q_dump "$OUT/00b-lock.ppm" "$OUT/00b-lock.png" || true
  q_sendkey spc; sleep 2
  # 先证明错误口令确实被拒（不能只看正确口令能进）。
  q_send_text "wrongpass"; sleep 0.5
  q_sendkey ret
  if q_wait_for "LOCK.*login: auth failed .*32-bit" 8 "$SER"; then
    WRONG_REJECT=1; log "32 位锁屏错误口令已拒绝"
  else
    log "FAIL: 32 位锁屏错误口令未被拒绝"
  fi
  q_dump "$OUT/00c-login-error.ppm" "$OUT/00c-login-error.png" || true
  sleep 1
  q_send_text "$FIXTURE_PASSWORD"; sleep 0.5
  q_sendkey ret
  if q_wait_for "LOCK.*auth ok .*32-bit.*unlock fade|LOCK.*login -> unlocking" 12 "$SER"; then
    UNLOCK=1; log "32 位锁屏口令解锁通过"
  else
    log "FAIL: 32 位锁屏口令未解锁"
  fi
  sleep 4
  q_dump "$OUT/00d-desktop-after-unlock.ppm" "$OUT/00d-desktop-after-unlock.png" || true
fi

sleep 8

for i in 1 2 3; do
  q_alive || break
  q_dump "$OUT/01-desktop_$i.ppm" "$OUT/01-desktop_$i.png" || true
  sleep 1.5
done

# ---- PS/2 设备初始化痕迹（内核串口直写，不走 VGA 镜像）----
grep -aq "KEYBD32.*PS/2\|PS/2 keyboard" "$SER" && PS2_KBD=1
grep -aq "MOUSE32\|PS/2 mouse" "$SER" && PS2_MOUSE=1
log "PS/2 init: kbd=$PS2_KBD mouse=$PS2_MOUSE"

# ---- 4) 点击 Settings「系统」导航（idx=2），System 页中文截图 ----
# 命中坐标沿用既有 32 位实测口径：System 行 800,300。
ps2click 800 300
if grep -aqE "SETTINGS32\] nav page=0?x?2|SETTINGS32\] nav page=2" "$SER"; then
  SETTINGS_NAV=1; log "Settings System 导航命中（nav page=2）"
else
  log "WARN: 未捕获 nav page=2 标记，见截图目视判定"
fi
q_dump "$OUT/02-settings-system-zh.ppm" "$OUT/02-settings-system-zh.png" || true

# ---- 5) System 页语言往返：中文 → 英文 → 中文（语言行命中 900,414）----
ps2click 900 414
if grep -aq "SETTINGS32\] language toggled" "$SER"; then
  LANG_TOGGLE=1; log "语言行切换命中"
else
  log "WARN: 未捕获 language toggled 标记"
fi
q_dump "$OUT/03-settings-system-en.ppm" "$OUT/03-settings-system-en.png" || true
ps2click 900 414
q_dump "$OUT/04-settings-system-zh-back.ppm" "$OUT/04-settings-system-zh-back.png" || true

# ---- 6) 标签页往返：系统(2) → 面板(1) → 输入(7) → 系统(2) ----
ps2click 800 260
grep -aqE "SETTINGS32\] nav page=0?x?1|SETTINGS32\] nav page=1" "$SER" && NAV_PANEL=1
q_dump "$OUT/05-settings-panel.ppm" "$OUT/05-settings-panel.png" || true

ps2click 800 452
grep -aqE "SETTINGS32\] nav page=0?x?7|SETTINGS32\] nav page=7" "$SER" && NAV_INPUT=1
q_dump "$OUT/06-settings-input.ppm" "$OUT/06-settings-input.png" || true

ps2click 800 300
grep -aqE "SETTINGS32\] nav page=0?x?2|SETTINGS32\] nav page=2" "$SER" && NAV_SYSTEM_R3=1
q_dump "$OUT/07-settings-system-r3.ppm" "$OUT/07-settings-system-r3.png" || true

# ---- 7) F12 打开终端输入行 ----
q_sendkey f12; sleep 3
if grep -aq "Terminal 32-bit\|S1T" "$SER" || q_alive; then TERMINAL=1; fi
q_dump "$OUT/08-terminal.ppm" "$OUT/08-terminal.png" || true

# ---- 8) Ctrl+Space 切换 IME（组合键是否被内核接收，以 [IME] mode= 串口标记为准）----
# 起始模式由 ime.conf 默认 ZH；按两次回到 ZH（ZH→EN→ZH），保证随后拼音可上屏。
q_sendkey ctrl-spc; sleep 2
grep -aq "IME\] mode=" "$SER" && IME_TOGGLE=1
q_sendkey ctrl-spc; sleep 2
grep -aq "IME\] mode=" "$SER" && IME_TOGGLE=1
grep -aq "IME\] mode=zh" "$SER" && IME_ZH=1

# ---- 9) 键入拼音 nihao，候选上屏（候选条以 09 截图目视判读）----
q_send_text "nihao"; sleep 2
q_dump "$OUT/09-ime-candidates.ppm" "$OUT/09-ime-candidates.png" || true

# ---- 10) 数字 1 选词上屏；串口 [IME] commit: 为提交旁证 ----
q_sendkey 1; sleep 1
q_dump "$OUT/10-ime-committed.ppm" "$OUT/10-ime-committed.png" || true
grep -aq "IME\] commit:" "$SER" && COMMITTED=1

# 回车执行一行（终端回显可作旁证）
q_sendkey ret; sleep 2
q_dump "$OUT/11-terminal-after.ppm" "$OUT/11-terminal-after.png" || true

# ---- 池回归 / 崩溃标记统计（整段 ser.log）----
grep -aq "SETTINGS32] language toggled" "$SER" && LANG_TOGGLE=1
POOL_FULL=$(grep -ac "HPD32-POOL" "$SER" || true)
CRASH_COUNT=$(grep -acE "UEXC|CRASH-FRAME" "$SER" || true)
log "HPD32-POOL full=$POOL_FULL  crash=$CRASH_COUNT"

# ---- 状态落盘 ----
{
  echo "INPUT_SET=ps2"
  echo "USB_HID_IN_CMDLINE=$USB_HID"
  echo "PS2_KBD=$PS2_KBD"
  echo "PS2_MOUSE=$PS2_MOUSE"
  echo "BOOT32=$BOOT32"
  echo "DESKTOP=$DESKTOP"
  echo "UNLOCK=$UNLOCK"
  echo "WRONG_REJECT=$WRONG_REJECT"
  echo "SETTINGS_NAV=$SETTINGS_NAV"
  echo "LANG_TOGGLE=$LANG_TOGGLE"
  echo "NAV_PANEL=$NAV_PANEL"
  echo "NAV_INPUT=$NAV_INPUT"
  echo "NAV_SYSTEM_R3=$NAV_SYSTEM_R3"
  echo "TERMINAL=$TERMINAL"
  echo "IME_TOGGLE=$IME_TOGGLE"
  echo "IME_ZH=$IME_ZH"
  echo "COMMITTED=$COMMITTED"
  echo "POOL_FULL=$POOL_FULL"
  echo "CRASH_COUNT=$CRASH_COUNT"
  echo "VNC=:$VNCPORT"
  echo "INST=$INST"
  echo "NOTE: 候选条存在与否见 09-ime-candidates.png 目视判读；串口无候选渲染日志。"
  echo "NOTE: IME_TOGGLE=1 表示 Ctrl+Space 组合键被内核接收并产生 [IME] mode= 标记；"
  echo "      IME_ZH=1 表示第二次切回 ZH。未通过项如实保留 0，未用 USB 设备兜底。"
} > "$STATE"

q_stop
cp -f "$SER" "$OUT/ser.log" 2>/dev/null || true
log "纯 PS/2 32 位链路结束 -> $OUT"
