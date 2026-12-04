#!/bin/bash
# window_layout_matrix.sh — L7 布局审计 + 分辨率/缩放/模式矩阵。
#
# 用法：
#   bash tools/regress/window_layout_matrix.sh [输出目录]
#
# 输出目录默认 docs/status/evidence-window-layout-l7-2026-12-04。
# 生成：
#   ui_layout_audit.json    静态审计结果
#   window_layout_matrix.csv/json/md  612 个矩阵单元格
#   layout_matrix.log       本次完整输出
#
# 这是静态 DIP 几何矩阵，不启动 QEMU；运行时交互取证单独放在证据目录。
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:-$ROOT/docs/status/evidence-window-layout-l7-2026-12-04}"
mkdir -p "$OUT" || exit 1
cd "$ROOT" || exit 1

FAIL=0
python3 tools/audit_ui_layout.py --json >"$OUT/ui_layout_audit.json" 2>"$OUT/ui_layout_audit.err"
[ -s "$OUT/ui_layout_audit.err" ] || rm -f "$OUT/ui_layout_audit.err"
AUDIT_RC=$?
python3 tools/audit_ui_layout.py
[ $AUDIT_RC -eq 0 ] || FAIL=1

python3 tools/window_layout_matrix.py --out-dir "$OUT"
MATRIX_RC=$?
[ $MATRIX_RC -eq 0 ] || FAIL=1

{
  echo "audit_rc=$AUDIT_RC"
  echo "matrix_rc=$MATRIX_RC"
  echo "cells=$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d["total"], d["failures"])' "$OUT/window_layout_matrix.json" 2>/dev/null || echo unknown)"
} | tee "$OUT/layout_matrix.log"

if [ $FAIL -eq 0 ]; then
  echo "LAYOUT-MATRIX: PASS"
  exit 0
else
  echo "LAYOUT-MATRIX: FAIL"
  exit 1
fi
