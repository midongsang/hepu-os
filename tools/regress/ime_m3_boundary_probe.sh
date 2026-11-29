#!/bin/bash
# ============================================================================
# M3 候选条边界鼠标命中：最大化 Editor，长行把光标推到右侧/底部，候选条钳制后鼠标点选。
#
# 依赖 qmp_click.py 和 qmp_type.py：只发绝对鼠标/键盘事件，不直接改窗口坐标。
# 说明：100% 桌面下窗口管理器把窗口底部钳在底栏上方；本探针验证用户可达的
# “窗口铺满屏幕”场景，断言候选条不越出 8px 屏幕边距，并点中候选。
#
# 校准：Editor 单行起始 x≈157，单个 'w' 前进约 28.7px。51 个 'w' 使行尾
# 停在 x≈1620，既让候选条触发右侧钳制，又给“你好”留出约 32px 可见空间。
#
# 用法: bash tools/regress/ime_m3_boundary_probe.sh <输出目录>
# ============================================================================
set -eu
source "$(dirname "$0")/env.sh"
source "$REGRESS_DIR/lib_qemu.sh"

OUT="${1:?用法: ime_m3_boundary_probe.sh <输出目录>}"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
SER="$OUT/ser.log"
INST="$RUN/inst/ime-m3-boundary"
MON="$INST/mon.sock"; QMP="$INST/qmp.sock"; PID="$INST/qemu.pid"; FD="$INST/V.fd"
VNCPORT=5931
mkdir -p "$INST"; rm -f "$SER" "$MON" "$QMP" "$PID" "$FD"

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
  -monitor unix:"$MON",server,nowait -qmp unix:"$QMP",server,nowait \
  -serial file:"$SER" -usb -device usb-kbd -device usb-tablet \
  -vga std -nic none -daemonize -pidfile "$PID" 2>&1 | head -2

# 解锁并进桌面（沿用 M3 编辑器探针的固定账户夹具）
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

# 打开抽屉 -> Editor；点桌面收起抽屉。
python3 "$REGRESS_DIR/qmp_click.py" "$QMP" 20 300 1920 1080 click
sleep 2
python3 "$REGRESS_DIR/qmp_click.py" "$QMP" 144 252 1920 1080 click
sleep 3
python3 "$REGRESS_DIR/qmp_click.py" "$QMP" 1600 600 1920 1080 click
sleep 1

# 用标题栏最大化按钮把 Editor 铺满 1920×1024。默认窗口 x=664,w=640，
# 最大化按钮中心 x=w.x+w.width-44+12=1272，避开最小化按钮右边界 1260。
python3 "$REGRESS_DIR/qmp_click.py" "$QMP" 1272 212 1920 1080 click
sleep 3
q_dump "$OUT/00-maximized.png.ppm" "$OUT/00-maximized.png" || exit 3

find_bar() {
  # 识别候选条：0x12161D 的实心圆角矩形；输出 x y w h 和像素数。
  local PNG="$1" TXT="$2"
  python3 - "$PNG" "$TXT" <<'PY'
from PIL import Image
import sys
png, txt = sys.argv[1], sys.argv[2]
im = Image.open(png).convert("RGB")
w, h = im.size
pix = im.load()
target = (0x12, 0x16, 0x1D)
xs, ys = [], []
for y in range(h):
    for x in range(w):
        if pix[x, y] == target:
            xs.append(x); ys.append(y)
if not xs:
    open(txt, "w").write("found=0\n")
    print("bar not found"); sys.exit(5)
x0, x1 = min(xs), max(xs); y0, y1 = min(ys), max(ys)
with open(txt, "w") as f:
    f.write(f"found=1\nx={x0}\ny={y0}\nw={x1-x0+1}\nh={y1-y0+1}\ncount={len(xs)}\n")
print(f"bar x={x0} y={y0} w={x1-x0+1} h={y1-y0+1} count={len(xs)}")
PY
}

assert_bar() {
  local TXT="$1" NAME="$2"
  python3 - "$TXT" "$NAME" <<'PY'
import sys
vals = {}
for line in open(sys.argv[1]):
    if "=" in line:
        k, v = line.strip().split("=", 1); vals[k] = v
if vals.get("found") != "1":
    print("FAIL: no candidate bar"); sys.exit(6)
x, y, w, h = (int(vals[k]) for k in ("x", "y", "w", "h"))
if x < 8 or y < 8 or x + w > 1920 - 8 or y + h > 1080 - 8:
    print(f"FAIL: {sys.argv[2]} bar out of margin: {x},{y},{w},{h}"); sys.exit(6)
if sys.argv[2] in ("right", "bottom") and x < 1340:
    print(f"FAIL: {sys.argv[2]} bar not right-clamped: x={x}"); sys.exit(6)
print(f"PASS: {sys.argv[2]} bar inside margin x={x} y={y} w={w} h={h} right={x+w} bottom={y+h}")
PY
}

assert_commit_changed() {
  # 点选候选后，编辑行末尾应新增“你好”：比较提交前后同一行区域，
  # 变化像素必须超过阈值；该断言不依赖临时串口日志。
  local BEFORE="$1" AFTER="$2" RECT="$3" NAME="$4"
  python3 - "$BEFORE" "$AFTER" "$RECT" "$NAME" <<'PY'
from PIL import Image
import sys
before, after, rect, name = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
x0, y0, x1, y1 = (int(v) for v in rect.split(","))
a = Image.open(before).convert("RGB").crop((x0, y0, x1, y1))
b = Image.open(after).convert("RGB").crop((x0, y0, x1, y1))
changed = 0
for pa, pb in zip(a.getdata(), b.getdata()):
    if max(abs(pa[i] - pb[i]) for i in range(3)) > 10:
        changed += 1
if changed < 40:
    print(f"FAIL: {name} commit changed only {changed} px"); sys.exit(7)
print(f"PASS: {name} commit changed {changed} px")
PY
}

click_first_candidate() {
  local TXT="$1"
  local coords
  coords=$(python3 - "$TXT" <<'PY'
import sys
vals = {}
for line in open(sys.argv[1]):
    if "=" in line:
        k, v = line.strip().split("=", 1); vals[k] = v
print(int(vals["x"]) + 12, int(vals["y"]) + 40)
PY
)
  set -- $coords
  python3 "$REGRESS_DIR/qmp_click.py" "$QMP" "$1" "$2" 1920 1080 click
}

# ---- 场景 1：最大化窗口，长行把光标推到右侧，候选条右侧钳制 ----
python3 "$REGRESS_DIR/qmp_click.py" "$QMP" 100 800 1920 1080 click
sleep 1
q_sendkey ret
sleep 1
WORDS=$(printf 'w%.0s' $(seq 1 51))
python3 "$REGRESS_DIR/qmp_type.py" "$QMP" "$WORDS" 1 0.20
sleep 1
q_sendkey ctrl-spc
sleep 2
python3 "$REGRESS_DIR/qmp_type.py" "$QMP" "ni" 1 0.20
sleep 2
q_dump "$OUT/01-right-bar.png.ppm" "$OUT/01-right-bar.png" || exit 3
find_bar "$OUT/01-right-bar.png" "$OUT/01-right-bar.txt" || exit 4
assert_bar "$OUT/01-right-bar.txt" "right" || exit 4
click_first_candidate "$OUT/01-right-bar.txt"
sleep 2
q_dump "$OUT/02-right-committed.png.ppm" "$OUT/02-right-committed.png" || exit 3
assert_commit_changed "$OUT/01-right-bar.png" "$OUT/02-right-committed.png" "1450,250,1800,305" "right"

# ---- 场景 2：同一最大化窗口滚到末行，候选条贴近底边，鼠标点选 ----
for i in $(seq 1 48); do q_sendkey ret; done
q_sendkey ctrl-spc
sleep 1
python3 "$REGRESS_DIR/qmp_type.py" "$QMP" "$WORDS" 1 0.20
sleep 1
q_sendkey ctrl-spc
sleep 2
python3 "$REGRESS_DIR/qmp_type.py" "$QMP" "ni" 1 0.20
sleep 2
q_dump "$OUT/03-bottom-bar.png.ppm" "$OUT/03-bottom-bar.png" || exit 3
find_bar "$OUT/03-bottom-bar.png" "$OUT/03-bottom-bar.txt" || exit 4
assert_bar "$OUT/03-bottom-bar.txt" "bottom" || exit 4
click_first_candidate "$OUT/03-bottom-bar.txt"
sleep 2
q_dump "$OUT/04-bottom-committed.png.ppm" "$OUT/04-bottom-committed.png" || exit 3
assert_commit_changed "$OUT/03-bottom-bar.png" "$OUT/04-bottom-committed.png" "1450,925,1800,985" "bottom"

echo "IME M3 BOUNDARY PROBE DONE: $OUT"
