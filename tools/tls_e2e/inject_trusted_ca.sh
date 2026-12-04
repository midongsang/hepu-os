#!/bin/bash
# ============================================================================
# TLS 端到端测试 —— 测试信任锚注入 / 还原
#
# 背景：内核 x509 链校验需要一个受信信任锚；仓库默认提交的
#   kernel/include/tls12_trusted_ca.h 是空锚（未知 CA 必拒）。
# 联调前本脚本把 gen_certs.sh 生成的本地 CA（PEM）转成 DER，编成 C 数组写回
# 该头文件；测试结束（或下次默认构建前）用 `restore` 还原空锚，避免把测试
# CA 带进默认构建 / 回归镜像。
#
# 用法：
#   bash tools/tls_e2e/inject_trusted_ca.sh inject   # 写入测试 CA DER 锚
#   bash tools/tls_e2e/inject_trusted_ca.sh restore  # 还原仓库默认空锚
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
RUNTIME="${HEPU_TLS_RUNTIME:-/tmp/hepu-tls-e2e}"
CERT_DIR="${HEPU_TLS_CERT_DIR:-$RUNTIME/certs}"
ANCHOR_H="$ROOT/kernel/include/tls12_trusted_ca.h"
SSL="env -u LD_LIBRARY_PATH openssl"

write_empty_anchor() {
  cat > "$ANCHOR_H" <<'EOF'
#ifndef TLS12_TRUSTED_CA_H
#define TLS12_TRUSTED_CA_H

/* ============================================================================
 * 测试信任锚（受信任 CA 证书 DER）注入点
 *
 * 本文件由 tools/tls_e2e/inject_trusted_ca.sh inject 在联调前用本机生成的
 * CA 证书 DER 重新生成，内核编译期把信任锚编入镜像；运行期通过
 * x509_add_trusted_ca() 注入。
 *
 * 仓库默认版本为空锚：没有任何对端证书能通过链校验，避免把自签/未知 CA
 * 当成受信。测试结束后 `inject_trusted_ca.sh restore` 还原本空锚。
 * ========================================================================== */

static const uint8_t tls12_trusted_ca_der[] = { 0 };
static const uint32_t tls12_trusted_ca_der_len = 0;

#endif /* TLS12_TRUSTED_CA_H */
EOF
}

case "${1:-}" in
  restore)
    if git -C "$ROOT" checkout -- "$(git -C "$ROOT" ls-files --full-name "$ANCHOR_H")" 2>/dev/null; then
      echo "[anchor] 已 git checkout 还原空锚: $ANCHOR_H"
    else
      write_empty_anchor
      echo "[anchor] 已写入空锚兜底: $ANCHOR_H"
    fi
    ;;
  inject)
    [ -f "$CERT_DIR/ca.crt" ] || { echo "缺少 $CERT_DIR/ca.crt，先跑 gen_certs.sh"; exit 2; }
    DER="$RUNTIME/ca.der"
    $SSL x509 -in "$CERT_DIR/ca.crt" -outform DER -out "$DER"
    python3 - "$DER" "$ANCHOR_H" <<'PY'
import sys, os
der_path, out_path = sys.argv[1], sys.argv[2]
data = open(der_path, "rb").read()
lines = []
lines.append("/* 由 tools/tls_e2e/inject_trusted_ca.sh inject 自动生成；仓库默认版本为空锚。 */")
lines.append("#ifndef TLS12_TRUSTED_CA_H")
lines.append("#define TLS12_TRUSTED_CA_H")
lines.append("")
lines.append("/* 测试信任锚：本地 E2E CA 证书 DER（编译期编入镜像）。 */")
lines.append("static const uint8_t tls12_trusted_ca_der[] = {")
for i in range(0, len(data), 12):
    chunk = ", ".join("0x%02x" % b for b in data[i:i+12])
    lines.append("    " + chunk + ",")
lines.append("};")
lines.append("static const uint32_t tls12_trusted_ca_der_len = %d;" % len(data))
lines.append("")
lines.append("#endif /* TLS12_TRUSTED_CA_H */")
open(out_path, "w").write("\n".join(lines) + "\n")
print("[anchor] 注入信任锚 DER %d 字节 -> %s" % (len(data), out_path))
PY
    ;;
  *)
    echo "用法: $0 inject | restore"; exit 2 ;;
esac
