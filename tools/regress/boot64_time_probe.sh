#!/bin/bash
# ============================================================================
# 64 位冷启动时间取证：QEMU 启动 -> bootloader banner -> 内核接管 -> 桌面 running。
#
# 口径：
#   - 不按菜单键，走 5 秒默认菜单超时（默认项为 64 位），避免把人工按键时间混进启动时间。
#   - t0 是 QEMU 进程启动前；各标记来自串口，轮询间隔 150ms，因此分辨率约 ±150ms。
#   - 这不是真机启动时间；QEMU/TCG 结果单独标注。
#
# 用法: bash tools/regress/boot64_time_probe.sh <输出目录> [次数]
# ============================================================================
set -u
source "$(dirname "$0")/env.sh"
OUT="${1:?用法: boot64_time_probe.sh <输出目录> [次数]}"
RUNS="${2:-3}"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
exec {qfd}>"$QEMU_LOCK"
flock -w 2400 "$qfd" || { log "等不到 QEMU 锁"; exit 1; }

LAST_PID=""
cleanup() {
  if [ -n "$LAST_PID" ] && [ -f "$LAST_PID" ]; then
    kill -9 "$(cat "$LAST_PID" 2>/dev/null)" 2>/dev/null || true
  fi
}
trap cleanup EXIT

run_one() {
  local n="$1"
  local D="$RUN/inst/boottime-$n"
  local SER="$D/ser.log"
  local PID="$D/qemu.pid"
  local FD="$D/V.fd"
  local PORT=$((5920 + n))
  mkdir -p "$D"; rm -f "$SER" "$PID" "$FD"
  cp -f "$V/OVMF_VARS_4M.fd" "$FD"
  LAST_PID="$PID"
  local t0 tb tk td now i
  t0=$(date +%s%N)
  qemu-system-x86_64 -L "$CHAT/.toolchain/pkg/datadir" \
    -rtc base=2026-11-27T12:00:00 \
    -drive if=pflash,format=raw,readonly=on,file="$V/OVMF_CODE_4M.fd" \
    -drive if=pflash,format=raw,file="$FD" \
    -drive format=raw,file="$IMG",file.locking=off,snapshot=on \
    -m 1024 -smp 2 -vnc 127.0.0.1:$PORT \
    -serial file:"$SER" -usb -device usb-kbd -device usb-tablet \
    -vga std -nic none -daemonize -pidfile "$PID" 2>"$D/qemu.err"
  local rc=$?
  if [ $rc -ne 0 ]; then
    echo "run $n: qemu start failed rc=$rc" | tee -a "$OUT/probe.log"
    return 3
  fi
  tb=0; tk=0; td=0
  for i in $(seq 1 800); do
    now=$(date +%s%N)
    if [ -f "$SER" ]; then
      if [ "$tb" -eq 0 ] && grep -aFq "HepuBoot UEFI v0.08" "$SER"; then
        tb=$now
      fi
      if [ "$tk" -eq 0 ] && grep -aFq "=== HepuOS 64-bit Kernel booting ===" "$SER"; then
        tk=$now
      fi
      if [ "$td" -eq 0 ] && grep -aFq "[DESKTOP64] Desktop running" "$SER"; then
        td=$now
        break
      fi
    fi
    sleep 0.15
  done
  kill -9 "$(cat "$PID" 2>/dev/null)" 2>/dev/null || true
  LAST_PID=""
  cp -f "$SER" "$OUT/run$n-ser.log" 2>/dev/null || true
  if [ "$tb" -eq 0 ] || [ "$tk" -eq 0 ] || [ "$td" -eq 0 ]; then
    echo "run $n: marker missing tb=$tb tk=$tk td=$td" | tee -a "$OUT/probe.log"
    return 4
  fi
  {
    printf 'event\tms_since_qemu_start\n'
    printf 'qemu_start\t0\n'
    printf 'bootloader_banner\t%d\n' "$(( (tb - t0) / 1000000 ))"
    printf 'kernel_entry\t%d\n' "$(( (tk - t0) / 1000000 ))"
    printf 'desktop_running\t%d\n' "$(( (td - t0) / 1000000 ))"
    printf 'bootloader_to_kernel\t%d\n' "$(( (tk - tb) / 1000000 ))"
    printf 'kernel_to_desktop\t%d\n' "$(( (td - tk) / 1000000 ))"
  } > "$OUT/run$n.tsv"
  echo "run $n: banner=$(( (tb - t0) / 1000000 ))ms kernel=$(( (tk - t0) / 1000000 ))ms desktop=$(( (td - t0) / 1000000 ))ms" | tee -a "$OUT/probe.log"
  sleep 2
}

for n in $(seq 1 "$RUNS"); do
  run_one "$n" || exit $?
done

python3 - "$OUT" "$RUNS" <<'PY'
import json, statistics, sys
out, runs = sys.argv[1], int(sys.argv[2])
rows = []
for n in range(1, runs + 1):
    d = {}
    with open(f"{out}/run{n}.tsv", encoding="utf-8") as f:
        next(f)
        for line in f:
            k, v = line.rstrip("\n").split("\t")
            d[k] = int(v)
    rows.append(d)

def stat(key):
    vals = [r[key] for r in rows]
    return {"values": vals, "min": min(vals), "median": statistics.median(vals), "max": max(vals)}

summary = {
    "environment": "QEMU/TCG, 1024MB, 2 vCPU, snapshot ext2 image, no NIC",
    "metric": "QEMU process start -> serial marker",
    "runs": rows,
    "bootloader_banner_ms": stat("bootloader_banner"),
    "kernel_entry_ms": stat("kernel_entry"),
    "desktop_running_ms": stat("desktop_running"),
    "bootloader_to_kernel_ms": stat("bootloader_to_kernel"),
    "kernel_to_desktop_ms": stat("kernel_to_desktop"),
}
with open(f"{out}/summary.json", "w", encoding="utf-8") as f:
    json.dump(summary, f, ensure_ascii=False, indent=2)
with open(f"{out}/SUMMARY.md", "w", encoding="utf-8") as f:
    f.write("# 64-bit QEMU cold boot timing\n\n")
    f.write("QEMU/TCG, 1024MB, 2 vCPU, snapshot ext2 image, no NIC. ")
    f.write("QEMU process start -> serial marker; polling 150ms. Not hardware.\n\n")
    f.write("| run | bootloader banner | kernel entry | desktop running |\n")
    f.write("|---|---:|---:|---:|\n")
    for i, r in enumerate(rows, 1):
        f.write(f"| {i} | {r['bootloader_banner']} ms | {r['kernel_entry']} ms | {r['desktop_running']} ms |\n")
    f.write("\n| span | min | median | max |\n")
    f.write("|---|---:|---:|---:|\n")
    for label, key in [("QEMU start -> desktop", "desktop_running_ms"),
                       ("banner -> kernel", "bootloader_to_kernel_ms"),
                       ("kernel -> desktop", "kernel_to_desktop_ms")]:
        s = summary[key]
        f.write(f"| {label} | {s['min']} ms | {s['median']} ms | {s['max']} ms |\n")
print(open(f"{out}/SUMMARY.md", encoding="utf-8").read())
PY

log "boot timing done -> $OUT"
