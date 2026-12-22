#!/usr/bin/env bash
# HepuOS 64 位运行时门禁（P0-2）
#
# 和 tools/gate.sh 的区别：gate.sh 只编译 64 位 + 启动 32 位 QEMU；
# 这里真的启动 64 位内核，进入 shell/用户 shell/桌面，跑 fork/waitpid
# 和外部命令。任何一段失败都返回非 0。
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TC=$(dirname "$ROOT")/.toolchain/pkg/root2
DD=$(dirname "$ROOT")/.toolchain/pkg/datadir
IMG=${HEPU_GATE_IMG:-/tmp/hepu64_gate.img}
BUILD=${HEPU_GATE_BUILD:-/tmp/hepu64_gate_build}
RUNDIR=${HEPU_GATE_RUNDIR:-/tmp/hepu64_gate_run}
JOBS=${HEPU_GATE_JOBS:-2}

export QEMU64=${QEMU64:-$TC/usr/bin/qemu-system-x86_64}
export QEMU_DATADIR=${QEMU_DATADIR:-$DD}
export QEMU_MODULE_DIR=${QEMU_MODULE_DIR:-$TC/usr/lib/x86_64-linux-gnu/qemu}
export LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PATH="$TC/usr/bin:$PATH"

mkdir -p "$RUNDIR"

if [ "${HEPU_GATE_SKIP_BUILD:-0}" != "1" ]; then
    echo "[gate64] build 64-bit kernel"
    if ! make -C "$ROOT/kernel/arch/x86_64" -j"$JOBS"; then
        echo "GATE64: FAIL: 64-bit kernel build"
        exit 1
    fi
    echo "[gate64] build user programs"
    if ! make -C "$ROOT/user" -j"$JOBS"; then
        echo "GATE64: FAIL: user build"
        exit 1
    fi
    echo "[gate64] build single image"
    if ! HEPU_IMG="$IMG" HEPU_BUILD_DIR="$BUILD" bash "$ROOT/tools/make_single_img64.sh"; then
        echo "GATE64: FAIL: image build"
        exit 1
    fi
fi

if [ ! -f "$IMG" ]; then
    echo "GATE64: FAIL: image not found: $IMG"
    exit 1
fi

rc=0
run_case() {
    local mode=$1 smp=$2 label=$3
    echo "[gate64] $label (mode=$mode smp=$smp)"
    if ! python3 "$ROOT/tools/regress/gate64.py" \
        --mode "$mode" --smp "$smp" --img "$IMG" \
        --workdir "$RUNDIR/${label}"; then
        rc=1
    fi
}

# UP 是这次 P0-3 的关键：-smp 1 下父进程阻塞 waitpid 不能再关中断自旋。
run_case shell 1 shell-up
run_case shell 2 shell-smp2
run_case desktop 2 desktop-smp2

# H0 安全基线门禁（默认关闭，不改变既有 G3 流程）。
# HEPU_GATE_H0=1 时追加：主机 RSA 畸形签名探针 + ring3 负向探针。
if [ "${HEPU_GATE_H0:-0}" = "1" ]; then
    rsa_bin="$ROOT/build_x86_64/h0_rsa_probe"
    if [ ! -x "$rsa_bin" ]; then
        mkdir -p "$ROOT/build_x86_64"
        if ! gcc -O2 -Wall -Wextra \
            -I "$ROOT/tools/probes/h0_rsa_stubs" -I "$ROOT/kernel/include" \
            "$ROOT/tools/probes/h0_rsa_probe.c" "$ROOT/kernel/crypto/rsa.c" \
            -o "$rsa_bin"; then
            echo "GATE64: H0 FAIL: RSA probe build"
            rc=1
        fi
    fi
    if [ -x "$rsa_bin" ]; then
        echo "[gate64] H0 security (expect=${HEPU_GATE_H0_EXPECT:-baseline})"
        if ! python3 "$ROOT/tools/probes/h0_security_gate.py" \
            --img "$IMG" --workdir "$RUNDIR/h0-security" --rsa "$rsa_bin" \
            --expect "${HEPU_GATE_H0_EXPECT:-baseline}"; then
            rc=1
        fi
    fi
fi

if [ "$rc" -eq 0 ]; then
    echo "GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)"
else
    echo "GATE64: FAIL"
fi
exit "$rc"
