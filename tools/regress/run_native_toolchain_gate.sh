#!/bin/bash
# 原生工具链门禁统一启动/串口日志脚本（P0-5）
#
# 用法：
#   tools/regress/run_native_toolchain_gate.sh <img> <log> [shot_sec] [total_sec] [marker]
#
# 环境变量：
#   HEPU_SNAPSHOT=on|off   off 时写盘持久化（用于 G1 跨启动产物验证）；默认 on
#
# 说明：QEMU/工具链默认使用仓库父目录的 .toolchain/pkg；可用 QEMU64 等变量覆盖。
# 所有门禁日志统一输出到调用方给定 <log> 与 <log>.serial.txt，不依赖宿主代跑验收。
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
IMG="${1:?usage: run_native_toolchain_gate.sh <img> <log> [shot_sec] [total_sec] [marker]}"
LOG="${2:?usage: run_native_toolchain_gate.sh <img> <log> [shot_sec] [total_sec] [marker]}"
SHOT="${3:-20}"
TOTAL="${4:-45}"
MARKER="${5:-[SELFTEST] /sdlinput_cmd}"
PKG="$(cd "$ROOT/.." && pwd)/.toolchain/pkg"

export QEMU64="${QEMU64:-$PKG/root2/usr/bin/qemu-system-x86_64}"
export QEMU_DATADIR="${QEMU_DATADIR:-$PKG/datadir}"
export QEMU_MODULE_DIR="${QEMU_MODULE_DIR:-$PKG/root2/usr/lib/x86_64-linux-gnu/qemu}"
export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-$PKG/root2/lib/x86_64-linux-gnu:$PKG/root2/usr/lib/x86_64-linux-gnu}"
export PATH="${PATH}:$PKG/root2/usr/bin"
export HEPU_SNAPSHOT="${HEPU_SNAPSHOT:-on}"

rm -f /tmp/hepu64-*.sock
cd "$ROOT"
python3 tools/regress/probe_shot.py "$IMG" "$LOG" "$SHOT" "$TOTAL" "$MARKER"
