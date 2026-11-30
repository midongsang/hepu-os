#!/bin/bash
# ============================================================================
# 32 位账户密码闭环：锁屏校验 + Accounts 改密 + 写盘 + 重启后新旧口令对照
#
# 依赖 build_all.sh 注入的 /account.conf（user=dev role=2 hash=sha256(hepu123)）。
# 本脚本只操作自己的 QEMU 实例与 pidfile；QEMU 全机 flock；PS/2 输入。
#
# 用法:
#   HEPU_EV=<证据目录> HEPU_VNC=5904 bash tools/regress/boot32_auth.sh
# ============================================================================
set -u
source "$(dirname "$0")/env.sh"
source "$REGRESS_DIR/lib_qemu.sh"

OUT="$EV/auth-32"
SER="$OUT/ser.log"
STATE="$OUT/state.txt"
INST="$RUN/inst/auth-regress32"
MON="$INST/mon.sock"
QMP="$INST/qmp.sock"
PID="$INST/qemu.pid"
FD="$INST/V.fd"
mkdir -p "$OUT" "$INST"
rm -f "$SER" "$MON" "$QMP" "$PID"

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

q_start "$SER" ps2
log "QEMU started (PS/2 only), inst=$INST vnc=:$VNCPORT"

# 计算并记录串口行号，system_reset 后只在新追加的行里找判据，避免旧标记
# 让“重启后旧口令被拒/新口令通过”变成假阳性。
SER_SINCE=0
q_wait_since() {
  local RE="$1" MAX="${2:-10}" i TMP="$OUT/.tail.tmp"
  for i in $(seq 1 "$MAX"); do
    sleep 1
    tail -n +$((SER_SINCE + 1)) "$SER" 2>/dev/null | tr -d '\000' > "$TMP"
    grep -aqE "$RE" "$TMP" && return 0
  done
  return 1
}

# 1) 启动 + 选 32 位
sleep 7
q_sendkey 2; sleep 1.5
if q_wait_for "Mode: 32-bit|32-bit i386" 70 "$SER"; then log "32-bit 引导"; else log "FAIL: 32-bit 未引导"; fi
q_wait_for "elastic free desktop init done|Desktop running" 60 "$SER" || true
q_wait_for "LOCK.*booting to lock screen .*32-bit" 20 "$SER" || log "FAIL: 未进锁屏"

# 2) 锁屏 -> 登录页 -> 错误口令必须被拒
q_dump "$OUT/01-lock.ppm" "$OUT/01-lock.png" || true
q_sendkey spc; sleep 2
q_send_text "wrongpass"; sleep 0.5; q_sendkey ret
WRONG_REJECT=0
q_wait_for "LOCK.*login: auth failed .*32-bit" 8 "$SER" && WRONG_REJECT=1
q_dump "$OUT/02-login-error.ppm" "$OUT/02-login-error.png" || true

# 3) 正确旧口令解锁
q_send_text "$FIXTURE_PASSWORD"; sleep 0.5; q_sendkey ret
UNLOCK=0
q_wait_for "LOCK.*auth ok .*32-bit.*unlock fade" 12 "$SER" && UNLOCK=1
sleep 10
q_dump "$OUT/03-desktop.ppm" "$OUT/03-desktop.png" || true

# 4) Settings -> Accounts -> Change password
ps2_click() {
  local x=$1 y=$2
  python3 "$REGRESS_DIR/ps2_rel.py" "$QMP" "$x" "$y" "${LX:-160}" "${LY:-100}" click || true
  LX=$x; LY=$y
  sleep 2
}
LX=160; LY=100
# 桌面默认已打开 Settings；左侧 Accounts 行 y≈395，按钮在页面 y≈306。
ps2_click 800 395
q_dump "$OUT/04-accounts.ppm" "$OUT/04-accounts.png" || true
ACCT_MODE=0
for P in "900 306" "920 300" "940 310" "880 306" "960 306"; do
  set -- $P
  ps2_click "$1" "$2"
  if q_wait_for "ACCT.*password input mode on" 2 "$SER"; then ACCT_MODE=1; break; fi
done
q_dump "$OUT/05-password-input.ppm" "$OUT/05-password-input.png" || true
q_send_text "hepu456"; sleep 0.5; q_sendkey ret
ACCT_SAVE=0
q_wait_for "AUTH32.*account.conf saved" 10 "$SER" && ACCT_SAVE=1
q_dump "$OUT/06-password-saved.ppm" "$OUT/06-password-saved.png" || true

# 5) system_reset -> 重新选 32 位 -> 锁屏：旧口令应拒、新口令应过。
SER_SINCE=$(wc -l < "$SER")
python3 - "$MON" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); time.sleep(0.2)
s.sendall(b"system_reset\n"); time.sleep(0.2); s.close()
PY
log "system_reset issued (ser line=$SER_SINCE)"
sleep 7
q_sendkey 2; sleep 1.5
BOOT2=0
q_wait_since "Mode: 32-bit|32-bit i386" 70 && BOOT2=1
q_wait_since "LOCK.*booting to lock screen .*32-bit" 30 || log "FAIL: 重启后未进锁屏"

OLD_REJECT=0
q_sendkey spc; sleep 2
q_send_text "$FIXTURE_PASSWORD"; sleep 0.5; q_sendkey ret
q_wait_since "LOCK.*login: auth failed .*32-bit" 8 && OLD_REJECT=1
q_dump "$OUT/07-reboot-old-rejected.ppm" "$OUT/07-reboot-old-rejected.png" || true

NEW_ACCEPT=0
q_send_text "hepu456"; sleep 0.5; q_sendkey ret
q_wait_since "LOCK.*auth ok .*32-bit.*unlock fade" 12 && NEW_ACCEPT=1
sleep 8
q_dump "$OUT/08-reboot-new-accepted.ppm" "$OUT/08-reboot-new-accepted.png" || true

{
  echo "BOOT32=1"
  echo "WRONG_REJECT=$WRONG_REJECT"
  echo "UNLOCK=$UNLOCK"
  echo "ACCT_MODE=$ACCT_MODE"
  echo "ACCT_SAVE=$ACCT_SAVE"
  echo "BOOT2=$BOOT2"
  echo "OLD_REJECT=$OLD_REJECT"
  echo "NEW_ACCEPT=$NEW_ACCEPT"
  echo "NOTE: 口令 hepu123/hepu456 为本回归夹具，不是发行版默认口令。"
  echo "NOTE: 仅 QEMU 合成环境，不代表真机已验证。"
} | tee "$STATE"

q_stop
log "32 位账户密码闭环结束 -> $OUT"
