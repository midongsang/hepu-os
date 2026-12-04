#!/bin/bash
# ============================================================================
# TLS 端到端测试 —— 测试信任锚注入 / 清理
#
# 主分支的 TLS 自检代码在 HEPU_TLS_E2E_SELFTEST 构建里包含
# kernel/include/tls12_trusted_ca_test.h（而不是生产头
# kernel/include/tls12_trusted_ca.h）。本脚本只生成/删除测试头，
# 不触碰仓库默认空锚，测试 CA 不会进入默认构建。
#
# 用法：
#   bash tools/tls_e2e/inject_trusted_ca.sh inject
#   bash tools/tls_e2e/inject_trusted_ca.sh restore
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
RUNTIME="${HEPU_TLS_RUNTIME:-/tmp/hepu-tls-e2e}"
CERT_DIR="${HEPU_TLS_CERT_DIR:-$RUNTIME/certs}"
TEST_ANCHOR="$ROOT/kernel/include/tls12_trusted_ca_test.h"
SSL="env -u LD_LIBRARY_PATH openssl"

case "${1:-}" in
  restore)
    rm -f "$TEST_ANCHOR"
    # 删除所有受 HEPU_TLS_E2E_SELFTEST 宏影响的对象：测试构建的宏只加在
    # CFLAGS 上，make 不会因宏变化自动重编；若残留，下一次默认构建可能
    # 继续带测试信任锚，甚至因 selftest 对象被删而链接失败。
    rm -f \
      "$ROOT/build_x86_64/tls12_client.o" \
      "$ROOT/build_x86_64/tls12_e2e_selftest.o" \
      "$ROOT/build_x86_64/kernel_main_64.o"
    echo "[anchor] 已删除测试信任锚: $TEST_ANCHOR"
    ;;
  inject)
    [ -f "$CERT_DIR/ca.crt" ] || { echo "缺少 $CERT_DIR/ca.crt，先跑 gen_certs.sh"; exit 2; }
    DER="$RUNTIME/ca.der"
    $SSL x509 -in "$CERT_DIR/ca.crt" -outform DER -out "$DER"
    python3 - "$DER" "$TEST_ANCHOR" <<'PY'
import sys
from pathlib import Path
der_path, out_path = sys.argv[1], sys.argv[2]
data = Path(der_path).read_bytes()
body = ",\n".join(
    "    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 12])
    for i in range(0, len(data), 12)
)
Path(out_path).write_text(
    "#ifndef TLS12_TRUSTED_CA_TEST_H\n"
    "#define TLS12_TRUSTED_CA_TEST_H\n"
    "/* 由 tools/tls_e2e/inject_trusted_ca.sh 临时生成，仅 TLS_E2E_SELFTEST 构建使用 */\n"
    "static const uint8_t tls12_trusted_ca_der[] = {\n"
    f"{body}\n"
    "};\n"
    f"static const uint32_t tls12_trusted_ca_der_len = {len(data)};\n"
    "#endif\n"
)
print("[anchor] 注入测试信任锚 DER %d 字节 -> %s" % (len(data), out_path))
PY
    ;;
  *)
    echo "用法: $0 inject | restore"; exit 2 ;;
esac
