#!/usr/bin/env bash
# TLS 1.2 真实端到端联调：QEMU HepuOS e1000 + slirp -> 宿主 openssl s_server。
#
# 用法：
#   bash tools/tls12_e2e.sh [workdir]
# 默认 workdir=/tmp/hepu_tls12_e2e。产出：
#   serial.log               QEMU 串口全量
#   server.log               openssl s_server 日志
#   ca.crt / server.crt      测试 CA 与服务端证书（可公开复核）
#   image.sha256             测试镜像哈希
#
# 说明：
#   - 测试 CA 只写入 kernel/include/tls12_trusted_ca_test.h，该文件由本脚本
#     临时生成、退出时删除；仓库默认 kernel/include/tls12_trusted_ca.h 仍是空锚。
#   - 服务端证书 SAN=IP:10.0.2.2，客户端固定连 slirp 宿主地址 10.0.2.2:4433。
#   - 只跑 TLS_RSA_WITH_AES_128_GCM_SHA256；OpenSSL 3 需 @SECLEVEL=0 才允许
#     该 RSA 密钥交换套件。
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK=${1:-/tmp/hepu_tls12_e2e}
TC=$(dirname "$ROOT")/.toolchain/pkg/root2
IMG="$WORK/hepu64_tls_e2e.img"
SERIAL="$WORK/serial.log"
TESTHDR="$ROOT/kernel/include/tls12_trusted_ca_test.h"

mkdir -p "$WORK"
rm -f "$SERIAL" "$WORK/server.log" "$WORK/qemu.log"
rm -f "$TESTHDR"

cleanup() {
    rm -f "$TESTHDR"
    # -B 会用 -DHEPU_TLS_E2E_SELFTEST 重编所有对象；源码中读取该宏的对象
    # 不止开机自检两处（bootopts64 与 tls12_client 也受宏控制）。只删其中
    # 两个会让默认构建残留测试 CA/verbose 等测试代码，因此全部删掉，下一次
    # 默认 make 按无宏配置重编。
    rm -f "$ROOT/build_x86_64/tls12_e2e_selftest.o"
    rm -f "$ROOT/build_x86_64/kernel_main_64.o"
    rm -f "$ROOT/build_x86_64/bootopts64.o"
    rm -f "$ROOT/build_x86_64/tls12_client.o"
    if [ -n "${SERVER_PID:-}" ]; then kill "$SERVER_PID" 2>/dev/null || true; fi
    if [ -n "${QEMU_PID:-}" ]; then kill "$QEMU_PID" 2>/dev/null || true; fi
}
trap cleanup EXIT

command -v openssl >/dev/null || { echo "缺少 openssl"; exit 1; }
if ss -ltn 2>/dev/null | grep -q ':4433 '; then
    echo "端口 4433 已被占用；先停掉占用进程再跑" >&2
    exit 1
fi

echo "[1/5] 生成测试 CA 与服务端证书"
(
    cd "$WORK"
    rm -f ca.key ca.crt server.key server.csr server.crt ca.srl
    openssl req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.crt \
        -days 3650 -subj "/CN=Hepu Test CA" >/dev/null 2>&1
    printf 'subjectAltName=IP:10.0.2.2,DNS:localhost\n' > san.cnf
    openssl req -newkey rsa:2048 -nodes -keyout server.key -out server.csr \
        -subj "/CN=10.0.2.2" >/dev/null 2>&1
    openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
        -out server.crt -days 3650 -extfile san.cnf >/dev/null 2>&1
)
openssl x509 -in "$WORK/ca.crt" -outform DER -out "$WORK/ca.der"
python3 - "$WORK/ca.der" "$TESTHDR" <<'PY'
import sys
from pathlib import Path
der = Path(sys.argv[1]).read_bytes()
body = ",\n".join("    " + ", ".join(f"0x{b:02x}" for b in der[i:i+12])
                  for i in range(0, len(der), 12))
Path(sys.argv[2]).write_text(
    "#ifndef TLS12_TRUSTED_CA_TEST_H\n"
    "#define TLS12_TRUSTED_CA_TEST_H\n"
    "/* 由 tools/tls12_e2e.sh 临时生成，仅 TLS_E2E_SELFTEST 构建使用 */\n"
    "static const uint8_t tls12_trusted_ca_der[] = {\n"
    f"{body}\n"
    "};\n"
    f"static const uint32_t tls12_trusted_ca_der_len = {len(der)};\n"
    "#endif\n")
PY

echo "[2/5] 构建 TLS_E2E_SELFTEST=1 内核与镜像"
make -C "$ROOT/kernel/arch/x86_64" -B TLS_E2E_SELFTEST=1 -j"${JOBS:-2}" \
    > "$WORK/build.log" 2>&1
HEPU_IMG="$IMG" HEPU_BUILD_DIR="$WORK/build_img" \
    bash "$ROOT/tools/make_single_img64.sh" > "$WORK/mkimg.log" 2>&1
sha256sum "$IMG" > "$WORK/image.sha256"

echo "[3/5] 启动宿主 openssl s_server :4433"
openssl s_server -accept 4433 -cert "$WORK/server.crt" -key "$WORK/server.key" -www \
    -tls1_2 -cipher 'AES128-GCM-SHA256:@SECLEVEL=0' > "$WORK/server.log" 2>&1 &
SERVER_PID=$!
sleep 1

echo "[4/5] 启动 QEMU（-nic user,model=e1000，串口 $SERIAL）"
QEMU_MODULE_DIR="$TC/usr/lib/x86_64-linux-gnu/qemu" \
LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu" \
"$TC/usr/bin/qemu-system-x86_64" \
    -L "$(dirname "$ROOT")/.toolchain/pkg/datadir" \
    -drive "format=raw,file=$IMG" -m 1024 -smp 1 \
    -vga std -display none -serial "file:$SERIAL" \
    -nic user,model=e1000 > "$WORK/qemu.log" 2>&1 &
QEMU_PID=$!

echo "[5/5] 等待 TLS 握手与 HTTPS 路由结果"
deadline=$((SECONDS + 120))
result=""
tls_pass=0
http_pass=0
while [ "$SECONDS" -lt "$deadline" ]; do
    if [ -f "$SERIAL" ]; then
        if grep -aq 'TLS1.2 端到端通过' "$SERIAL"; then tls_pass=1; fi
        if grep -aq '\[HTTP-E2E\] HTTPS GET 通过' "$SERIAL"; then http_pass=1; fi
        if grep -aq 'TLS1.2 端到端未通过' "$SERIAL"; then result=fail; break; fi
        if grep -aq '\[HTTP-E2E\] HTTPS GET 未通过' "$SERIAL"; then result=fail; break; fi
        if [ "$tls_pass" = 1 ] && [ "$http_pass" = 1 ]; then result=pass; break; fi
    fi
    sleep 0.5
done

if [ "$result" != "pass" ]; then
    echo "TLS-E2E: FAIL（result=${result:-timeout}）" >&2
    tail -80 "$SERIAL" >&2 || true
    exit 1
fi

grep -aE '\[TLS-E2E\]|\[HTTP-E2E\]|\[HTTP64\] HTTPS|\[TLS12\] (Certificate|主机名|证书链|加密 HTTP|收到解密)' "$SERIAL" \
    > "$WORK/tls-e2e-summary.txt" || true
echo "TLS-E2E: PASS"
cat "$WORK/tls-e2e-summary.txt"
