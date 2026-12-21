#!/usr/bin/env bash
# G3 门禁：赫普OS 桌面 -> CS 1.6 (Xash3D) de_dust -> 退出 -> 桌面恢复
#
# 用法：
#   HEPU_XASH_GATE_IMG=/path/to/hepu-g2.img bash tools/gate_xash_desktop.sh
#   bash tools/gate_xash_desktop.sh --img /path/to/hepu-g2.img --workdir /tmp/g2_gate_run
#
# 说明：不依赖 3GB 游戏镜像的默认 CI；需要自带 CS 资源的测试镜像（当前由本地缓存构建）。
# 运行产物：workdir/serial.log、summary.json、report.txt 与各阶段截图。
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
exec python3 "$ROOT/tools/gate_xash_desktop.py" "$@"