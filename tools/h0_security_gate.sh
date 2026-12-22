#!/usr/bin/env bash
# H0 安全基线门禁（独立运行；不改变 gate64/G3 默认流程）
#
# 构建 kernel64 + user + 单镜像，运行：
#   1) 主机侧 RSA 畸形签名探针（链接 kernel/crypto/rsa.c）
#   2) QEMU serial shell 内 ring3 文件权限 / MAP_PHYS / 栈与 .data 执行探针
#
# 用法：
#   bash tools/h0_security_gate.sh                    # VULN 基线（H0 原始未修复 HEAD）
#   HEPU_H0_EXPECT=h1 bash tools/h0_security_gate.sh  # H1 文件权限闸门验收：
#                                                     #   H0 文件权限项拒绝、MAP_PHYS 仍 VULN，
#                                                     #   H1 正向/属性 5 项全 PASS
#   HEPU_H0_EXPECT=h2 bash tools/h0_security_gate.sh  # H1 + H2 验收：
#                                                     #   MAP_PHYS 返回 EPERM 并进入审计环，
#                                                     #   NX / RSA 仍按路线保持待修
#   HEPU_H0_EXPECT=h3 bash tools/h0_security_gate.sh  # H1 + H2 + H3 验收：
#                                                     #   栈/.data 取指与 .text 写入均被
#                                                     #   页保护 #PF(0x15/0x7) 杀死
#   HEPU_H0_EXPECT=h4 bash tools/h0_security_gate.sh  # H1–H4 验收（RSA 定长/最短
#                                                     #   填充断言 + CSPRNG 加密填充）
#   HEPU_H0_EXPECT=secure bash tools/h0_security_gate.sh  # H1–H4 全修复后期望全部 SECURE
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TC=$(dirname "$ROOT")/.toolchain/pkg/root2
DD=$(dirname "$ROOT")/.toolchain/pkg/datadir
IMG=${HEPU_H0_IMG:-/tmp/hepu64_h0.img}
BUILD=${HEPU_H0_BUILD:-/tmp/hepu64_h0_build}
RUNDIR=${HEPU_H0_RUNDIR:-/tmp/hepu64_h0_run}
JOBS=${HEPU_H0_JOBS:-2}
EXPECT=${HEPU_H0_EXPECT:-baseline}

export QEMU64=${QEMU64:-$TC/usr/bin/qemu-system-x86_64}
export QEMU_DATADIR=${QEMU_DATADIR:-$DD}
export QEMU_MODULE_DIR=${QEMU_MODULE_DIR:-$TC/usr/lib/x86_64-linux-gnu/qemu}
export LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PATH="$TC/usr/bin:$PATH"

mkdir -p "$RUNDIR" "$ROOT/build_x86_64"

if [ "${HEPU_H0_SKIP_BUILD:-0}" != "1" ]; then
    echo "[h0-gate] build 64-bit kernel"
    if ! make -C "$ROOT/kernel/arch/x86_64" -j"$JOBS"; then
        echo "H0-GATE: FAIL: kernel build"
        exit 1
    fi
    echo "[h0-gate] build user programs"
    if ! make -C "$ROOT/user" -j"$JOBS"; then
        echo "H0-GATE: FAIL: user build"
        exit 1
    fi
    echo "[h0-gate] build single image"
    if ! HEPU_IMG="$IMG" HEPU_BUILD_DIR="$BUILD" bash "$ROOT/tools/make_single_img64.sh"; then
        echo "H0-GATE: FAIL: image build"
        exit 1
    fi
fi

RSA_BIN="$ROOT/build_x86_64/h0_rsa_probe"
if [ "${HEPU_H0_SKIP_RSA_BUILD:-0}" != "1" ]; then
    echo "[h0-gate] build RSA host probe"
    if ! gcc -O2 -Wall -Wextra \
        -I "$ROOT/tools/probes/h0_rsa_stubs" -I "$ROOT/kernel/include" \
        "$ROOT/tools/probes/h0_rsa_probe.c" "$ROOT/kernel/crypto/rsa.c" \
        -o "$RSA_BIN"; then
        echo "H0-GATE: FAIL: RSA probe build"
        exit 1
    fi
fi

if [ ! -f "$IMG" ]; then
    echo "H0-GATE: FAIL: image not found: $IMG"
    exit 1
fi
if [ ! -x "$RSA_BIN" ]; then
    echo "H0-GATE: FAIL: RSA probe not found: $RSA_BIN"
    exit 1
fi

python3 "$ROOT/tools/probes/h0_security_gate.py" \
    --img "$IMG" --workdir "$RUNDIR" --rsa "$RSA_BIN" --expect "$EXPECT"