#!/usr/bin/env bash
# 正式版本发布门禁：只验证最终发布资产，不重建源码。
#
# 用法:
#   HEPU_RELEASE_IMG=/path/hepu64_single.img \
#   HEPU_RELEASE_UEFI_IMG=/path/hepu64_uefi.img \
#   bash tools/release_gate.sh
#
# 判定:
#   1) Legacy 发布镜像连续跑 3 次 64 位运行时门禁（shell UP/SMP2 + desktop SMP2）
#   2) UEFI 发布镜像从干净 OVMF 变量存储连续 3 次进入 64 位图形桌面
#   3) check_docs 0 error
# 任一项失败返回非 0；0.68.0 及以后正式发布必须全过才能打 tag。
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
IMG=${HEPU_RELEASE_IMG:?需要 HEPU_RELEASE_IMG 指向 Legacy 发布镜像}
UEFI_IMG=${HEPU_RELEASE_UEFI_IMG:?需要 HEPU_RELEASE_UEFI_IMG 指向 UEFI 发布镜像}
RUNS=${HEPU_RELEASE_GATE_RUNS:-10}
UEFI_RUNS=${HEPU_RELEASE_UEFI_RUNS:-3}
OUT=${HEPU_RELEASE_GATE_OUT:-/tmp/hepu-release-gate-$(date +%Y%m%d-%H%M%S)}

TC=${HEPU_TOOLCHAIN:-$(dirname "$ROOT")/.toolchain/pkg/root2}
DD=${HEPU_DATADIR:-$(dirname "$ROOT")/.toolchain/pkg/datadir}
export QEMU64=${QEMU64:-$TC/usr/bin/qemu-system-x86_64}
export QEMU_DATADIR=${QEMU_DATADIR:-$DD}
export QEMU_MODULE_DIR=${QEMU_MODULE_DIR:-$TC/usr/lib/x86_64-linux-gnu/qemu}
export LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PATH="$TC/usr/bin:$PATH"

OVMF_CODE=${OVMF_CODE:-$(dirname "$ROOT")/.vm-assets/OVMF_CODE_4M.fd}
OVMF_VARS=${OVMF_VARS:-$(dirname "$ROOT")/.vm-assets/OVMF_VARS_4M.fd}

mkdir -p "$OUT"
echo "RELEASE-GATE: legacy=$IMG"
echo "RELEASE-GATE: uefi=$UEFI_IMG"
echo "RELEASE-GATE: out=$OUT"

sha256sum "$IMG" "$UEFI_IMG" | tee "$OUT/SHA256SUMS"

fail() {
    echo "RELEASE-GATE: FAIL: $*"
    exit 1
}

for i in $(seq 1 "$RUNS"); do
    echo "[release-gate] legacy run $i/$RUNS"
    HEPU_GATE_SKIP_BUILD=1 \
    HEPU_GATE_IMG="$IMG" \
    HEPU_GATE_RUNDIR="$OUT/legacy-run-$i" \
    HEPU_GATE_JOBS=2 \
    bash "$ROOT/tools/gate64.sh" > "$OUT/legacy-run-$i.log" 2>&1 \
        || fail "legacy run $i failed (see $OUT/legacy-run-$i.log)"
done

echo "[release-gate] uefi clean-vars runs $UEFI_RUNS"
python3 "$ROOT/tools/regress/uefi_release_gate.py" \
    --img "$UEFI_IMG" \
    --workdir "$OUT/uefi" \
    --runs "$UEFI_RUNS" \
    --ovmf-code "$OVMF_CODE" \
    --ovmf-vars-template "$OVMF_VARS" \
    > "$OUT/uefi.log" 2>&1 \
    || fail "UEFI cold boot failed (see $OUT/uefi.log)"

echo "[release-gate] docs consistency"
python3 "$ROOT/tools/check_docs.py" > "$OUT/check_docs.log" 2>&1 \
    || fail "check_docs failed (see $OUT/check_docs.log)"

echo "RELEASE-GATE: PASS"
echo "RELEASE-GATE: evidence=$OUT"
