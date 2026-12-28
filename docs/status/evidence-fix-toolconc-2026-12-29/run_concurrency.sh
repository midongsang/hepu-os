#!/bin/bash
# 两路并发实跑 + 静态扫描 + 无关进程哨兵验证（2026-12-29 OPEN-TOOL-CONCURRENCY-01）
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
CHAT=$(dirname "$ROOT")
TC="$CHAT/.toolchain/pkg/root2"
DD="$CHAT/.toolchain/pkg/datadir"
export PATH="$TC/usr/bin:$PATH"
export LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QEMU_MODULE_DIR="$TC/usr/lib/x86_64-linux-gnu/qemu"
export HEPU_QEMU_DATADIR="${HEPU_QEMU_DATADIR:-$DD}"
export HEPU_IMG="${HEPU_IMG:-$ROOT/dist/v0.69.1/hepu64_single.img}"
OUT="$HERE"
SUMMARY="$OUT/concurrency-summary.txt"
SCAN_FILES="tools/ext2_meta_guard.sh tools/hepu_qemu_boot.sh tools/mount_full_test.sh tools/quick_run.sh tools/regression.sh tools/regress32.sh tools/regress_linux.sh tools/run_hepu.sh tools/stress_long.sh tools/start_qemu.sh"
: > "$SUMMARY"
fail=0
log() { echo "$*" | tee -a "$SUMMARY"; }
mark_fail() { fail=1; log "FAIL: $*"; }

cd "$ROOT" || exit 1

# 1) 静态扫描：修复前 HEAD 对照 vs 修复后 10 个脚本
: > "$OUT/before-scan.txt"
for f in $SCAN_FILES; do
    git show "HEAD:$f" 2>/dev/null | grep -nE '\b(pkill|pgrep|killall)\b|/tmp/' | sed "s|^|$f:|" >> "$OUT/before-scan.txt" || true
done
: > "$OUT/after-scan.txt"
for f in $SCAN_FILES; do
    grep -nHE '\b(pkill|pgrep|killall)\b|/tmp/' "$f" >> "$OUT/after-scan.txt" 2>/dev/null || true
done
if [ -s "$OUT/after-scan.txt" ]; then mark_fail "after-scan 仍有命中"; else log "PASS static-scan: 10 scripts 0 matches"; fi
log "before-scan lines: $(wc -l < "$OUT/before-scan.txt")"
git grep -nE '\b(pkill|pgrep|killall)\b|/tmp/' -- 'tools/*.sh' 'tools/*.py' > "$OUT/after-repo-scan.txt" 2>/dev/null || true

# 2) 哨兵：同进程名但不属于本次脚本的 sleep，旧 pkill/pgrep 会误杀；新脚本必须不碰
SENT_DIR=$(mktemp -d "${TMPDIR:-/tmp}/hepu-sentinel.XXXXXX") || exit 1
cp /bin/sleep "$SENT_DIR/qemu-system-i386"
cp /bin/sleep "$SENT_DIR/qemu-system-x86_64"
"$SENT_DIR/qemu-system-i386" 180 &
S1=$!
"$SENT_DIR/qemu-system-x86_64" 180 &
S2=$!
sleep 0.3

# 3) 两路并发：mount_full_test.sh
HEPU_KEEP_RUN=1 bash tools/mount_full_test.sh > "$OUT/mount-a.txt" 2>&1 & P1=$!
HEPU_KEEP_RUN=1 bash tools/mount_full_test.sh > "$OUT/mount-b.txt" 2>&1 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
if [ "$R1" = 0 ] && [ "$R2" = 0 ] && grep -q "MOUNT-FULL: PASS" "$OUT/mount-a.txt" && grep -q "MOUNT-FULL: PASS" "$OUT/mount-b.txt"; then
    log "PASS mount_full_test x2: rc=0/0 both MOUNT-FULL: PASS"
else
    mark_fail "mount_full_test x2 rc=$R1/$R2"
fi
M1=$(sed -n 's/.*保留运行目录: //p' "$OUT/mount-a.txt" | head -1)
M2=$(sed -n 's/.*保留运行目录: //p' "$OUT/mount-b.txt" | head -1)
log "  mount run_dirs: $M1 | $M2"
[ -n "$M1" ] && [ -n "$M2" ] && [ "$M1" != "$M2" ] || mark_fail "mount run_dir 未隔离"
[ -d "$M1" ] && [ -d "$M2" ] && rm -rf "$M1" "$M2"

# 4) 两路并发：hepu_qemu_boot.sh（各自默认日志/monitor/临时目录，不互相杀）
HEPU_KEEP_RUN=1 bash tools/hepu_qemu_boot.sh --sec 5 --image "$HEPU_IMG" > "$OUT/boot-a.txt" 2>&1 & P1=$!
HEPU_KEEP_RUN=1 bash tools/hepu_qemu_boot.sh --sec 5 --image "$HEPU_IMG" > "$OUT/boot-b.txt" 2>&1 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
if [ "$R1" = 0 ] && [ "$R2" = 0 ] && grep -q "QEMU 存活" "$OUT/boot-a.txt" && grep -q "QEMU 存活" "$OUT/boot-b.txt"; then
    log "PASS hepu_qemu_boot x2: rc=0/0 both QEMU 存活"
else
    mark_fail "hepu_qemu_boot x2 rc=$R1/$R2"
fi
B1=$(sed -n 's/.*qemu pid=\([0-9]*\).*/\1/p' "$OUT/boot-a.txt" | head -1)
B2=$(sed -n 's/.*qemu pid=\([0-9]*\).*/\1/p' "$OUT/boot-b.txt" | head -1)
BD1=$(sed -n 's/.*run_dir=//p' "$OUT/boot-a.txt" | head -1)
BD2=$(sed -n 's/.*run_dir=//p' "$OUT/boot-b.txt" | head -1)
log "  boot pids: $B1 | $B2 ; run_dirs: $BD1 | $BD2"
[ -n "$B1" ] && [ -n "$B2" ] && [ "$B1" != "$B2" ] || mark_fail "boot pid 未隔离"
[ -n "$BD1" ] && [ -n "$BD2" ] && [ "$BD1" != "$BD2" ] || mark_fail "boot run_dir 未隔离"
kill -0 "$B1" 2>/dev/null && mark_fail "boot pid $B1 未回收" || log "  boot pid $B1 cleaned"
kill -0 "$B2" 2>/dev/null && mark_fail "boot pid $B2 未回收" || log "  boot pid $B2 cleaned"
[ -n "$BD1" ] && rm -rf "$BD1"; [ -n "$BD2" ] && rm -rf "$BD2"

# 5) 两路并发：run_hepu.sh（动态 NAT 端口、每路独立目录、截图后只回收自身进程）
bash tools/run_hepu.sh 2 > "$OUT/runhepu-a.txt" 2>&1 & P1=$!
bash tools/run_hepu.sh 2 > "$OUT/runhepu-b.txt" 2>&1 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
if [ "$R1" = 0 ] && [ "$R2" = 0 ] && grep -q "截图 OK:" "$OUT/runhepu-a.txt" && grep -q "截图 OK:" "$OUT/runhepu-b.txt"; then
    log "PASS run_hepu x2: rc=0/0 both 截图 OK"
else
    mark_fail "run_hepu x2 rc=$R1/$R2"
fi
RA1=$(sed -n 's/.*代理 OK (pid=\([0-9]*\), port=\([0-9]*\)).*/\1 \2/p' "$OUT/runhepu-a.txt" | head -1)
RA2=$(sed -n 's/.*代理 OK (pid=\([0-9]*\), port=\([0-9]*\)).*/\1 \2/p' "$OUT/runhepu-b.txt" | head -1)
RQ1=$(sed -n 's/.*QEMU bg pid=\([0-9]*\).*/\1/p' "$OUT/runhepu-a.txt" | head -1)
RQ2=$(sed -n 's/.*QEMU bg pid=\([0-9]*\).*/\1/p' "$OUT/runhepu-b.txt" | head -1)
RD1=$(sed -n 's/.*运行目录: //p' "$OUT/runhepu-a.txt" | head -1)
RD2=$(sed -n 's/.*运行目录: //p' "$OUT/runhepu-b.txt" | head -1)
log "  runhepu nat/port: $RA1 | $RA2 ; qemu pids: $RQ1 | $RQ2 ; dirs: $RD1 | $RD2"
NP1=${RA1%% *}; NP2=${RA2%% *}; PORT1=${RA1##* }; PORT2=${RA2##* }
[ -n "$NP1" ] && [ -n "$NP2" ] && [ "$PORT1" != "$PORT2" ] || mark_fail "run_hepu NAT 端口未隔离"
for pid in "$NP1" "$NP2" "$RQ1" "$RQ2"; do
    kill -0 "$pid" 2>/dev/null && mark_fail "run_hepu 子进程 $pid 未回收" || true
done
[ -n "$RD1" ] && [ -n "$RD2" ] && [ "$RD1" != "$RD2" ] || mark_fail "run_hepu 运行目录未隔离"
[ -n "$RD1" ] && [ -f "$RD1/s0.png" ] && log "  screenshot A: $(wc -c < "$RD1/s0.png") bytes"
[ -n "$RD2" ] && [ -f "$RD2/s0.png" ] && log "  screenshot B: $(wc -c < "$RD2/s0.png") bytes"

# 6) 两路并发：quick_run.sh（HEPU_CLEANUP=1 时回收自身 QEMU+NAT）
HEPU_CLEANUP=1 HEPU_CLEANUP_WAIT=2 HEPU_KEEP_RUN=1 bash tools/quick_run.sh > "$OUT/quick-a.txt" 2>&1 & P1=$!
HEPU_CLEANUP=1 HEPU_CLEANUP_WAIT=2 HEPU_KEEP_RUN=1 bash tools/quick_run.sh > "$OUT/quick-b.txt" 2>&1 & P2=$!
wait $P1; R1=$?; wait $P2; R2=$?
if [ "$R1" = 0 ] && [ "$R2" = 0 ] && grep -q "QEMU 已启动" "$OUT/quick-a.txt" && grep -q "QEMU 已启动" "$OUT/quick-b.txt"; then
    log "PASS quick_run x2: rc=0/0 both QEMU 已启动"
else
    mark_fail "quick_run x2 rc=$R1/$R2"
fi
QA1=$(sed -n 's/.*proxy OK (port \([0-9]*\), pid=\([0-9]*\)).*/\1 \2/p' "$OUT/quick-a.txt" | head -1)
QA2=$(sed -n 's/.*proxy OK (port \([0-9]*\), pid=\([0-9]*\)).*/\1 \2/p' "$OUT/quick-b.txt" | head -1)
QQ1=$(sed -n 's/.*QEMU 已启动 (pid=\([0-9]*\), 运行目录 \(.*\)).*/\1 \2/p' "$OUT/quick-a.txt" | head -1)
QQ2=$(sed -n 's/.*QEMU 已启动 (pid=\([0-9]*\), 运行目录 \(.*\)).*/\1 \2/p' "$OUT/quick-b.txt" | head -1)
log "  quick proxy/port: $QA1 | $QA2 ; qemu: $QQ1 | $QQ2"
QPORT1=${QA1%% *}; QP1=${QA1##* }; QPORT2=${QA2%% *}; QP2=${QA2##* }
[ -n "$QPORT1" ] && [ -n "$QPORT2" ] && [ "$QPORT1" != "$QPORT2" ] || mark_fail "quick_run NAT 端口未隔离"
QQP1=${QQ1%% *}; QQD1=${QQ1#* }
QQP2=${QQ2%% *}; QQD2=${QQ2#* }
for pid in "$QP1" "$QP2" "$QQP1" "$QQP2"; do
    kill -0 "$pid" 2>/dev/null && mark_fail "quick_run 子进程 $pid 未回收" || true
done
[ -n "$QQD1" ] && rm -rf "$QQD1"; [ -n "$QQD2" ] && rm -rf "$QQD2"
[ -n "$RD1" ] && rm -rf "$RD1"; [ -n "$RD2" ] && rm -rf "$RD2"

# 7) 哨兵存活检查
if kill -0 "$S1" 2>/dev/null && kill -0 "$S2" 2>/dev/null; then
    log "PASS sentinel: unrelated qemu-system-i386/$S1 and qemu-system-x86_64/$S2 survived"
else
    mark_fail "sentinel 被杀: $S1/$S2"
fi
kill -TERM "$S1" "$S2" 2>/dev/null || true
wait "$S1" 2>/dev/null || true; wait "$S2" 2>/dev/null || true
rm -rf "$SENT_DIR"

if [ "$fail" = 0 ]; then
    log "RESULT: PASS"
    exit 0
else
    log "RESULT: FAIL"
    exit 1
fi
