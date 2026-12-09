#!/usr/bin/env bash
# 64 位 logd -> 远程 syslog TLS1.2 端到端联调。
#
# 用法：
#   bash tools/logd_tls_e2e.sh [workdir]
# 默认 workdir=/tmp/hepu_logd_tls_e2e。产出：
#   serial.log                QEMU 串口
#   server.log                宿主 TLS syslog 服务端日志
#   received.log              服务端收到的 RFC5424 报文
#   ca.crt / server.crt       测试 CA 与服务端证书
#   image.sha256              测试镜像哈希
#
# 说明：
#   - 测试 CA 只写进测试镜像 ext2 的 /cfg/tls-ca.der（不写仓库编译期锚）。
#   - 服务端证书 SAN=IP:10.0.2.2；客户端按目标 IP 校验主机名。
#   - 服务端只开 TLS1.2 + TLS_RSA_WITH_AES_128_GCM_SHA256（客户端当前唯一套件）。
#   - 桌面主循环每 6 秒拉起 /bin/logd.elf；配置为 10.0.2.2 6514 tls。
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TC=$(dirname "$ROOT")/.toolchain/pkg/root2
DD=$(dirname "$ROOT")/.toolchain/pkg/datadir
WORK=${1:-/tmp/hepu_logd_tls_e2e}
IMG="$WORK/hepu64_logd_tls.img"
PART="$WORK/rootfs.ext2"
SERIAL="$WORK/serial.log"
RECEIVED="$WORK/received.log"
SERVER_LOG="$WORK/server.log"

mkdir -p "$WORK"
rm -f "$SERIAL" "$RECEIVED" "$SERVER_LOG" "$WORK/qemu.log"

cleanup() {
    if [ -n "${SERVER_PID:-}" ]; then kill "$SERVER_PID" 2>/dev/null || true; fi
    if [ -n "${QEMU_PID:-}" ]; then kill "$QEMU_PID" 2>/dev/null || true; fi
}
trap cleanup EXIT

command -v openssl >/dev/null || { echo "缺少 openssl"; exit 1; }
if ss -ltn 2>/dev/null | grep -q ':6514 '; then
    echo "端口 6514 已被占用；先停掉占用进程再跑" >&2
    exit 1
fi

echo "[1/6] 生成测试 CA 与服务端证书"
(
    cd "$WORK"
    rm -f ca.key ca.crt server.key server.csr server.crt ca.srl
    openssl req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.crt \
        -days 3650 -subj "/CN=Hepu Syslog Test CA" >/dev/null 2>&1
    printf 'subjectAltName=IP:10.0.2.2,DNS:localhost\n' > san.cnf
    openssl req -newkey rsa:2048 -nodes -keyout server.key -out server.csr \
        -subj "/CN=10.0.2.2" >/dev/null 2>&1
    openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
        -out server.crt -days 3650 -extfile san.cnf >/dev/null 2>&1
)
openssl x509 -in "$WORK/ca.crt" -outform DER -out "$WORK/ca.der"

echo "[2/6] 构建 64 位内核、用户态 logd 与单盘镜像"
# tls12_e2e.sh 的测试构建会把临时测试 CA 编进 tls12_client.o；本测试必须
# 用仓库默认空锚重新编译，才能验证运行期 /cfg/tls-ca.der。
rm -f "$ROOT/build_x86_64/tls12_client.o" "$ROOT/build_x86_64/tls12_e2e_selftest.o"
make -C "$ROOT/kernel/arch/x86_64" -j"${JOBS:-4}" > "$WORK/build64.log" 2>&1
make -C "$ROOT/user" -j"${JOBS:-4}" > "$WORK/build-user.log" 2>&1
HEPU_IMG="$IMG" HEPU_BUILD_DIR="$WORK/build_img" \
    bash "$ROOT/tools/make_single_img64.sh" > "$WORK/mkimg.log" 2>&1
sha256sum "$IMG" > "$WORK/image.sha256"

echo "[3/6] 注入 /cfg/tls-ca.der 与 /var/log/hepu/syslog.conf"
python3 - "$IMG" "$PART" <<'PY'
import struct, sys
img, out = sys.argv[1], sys.argv[2]
with open(img, 'rb') as f:
    mbr = f.read(512)
    if mbr[510:512] != b'\x55\xaa':
        raise SystemExit('MBR 签名缺失')
    part = None
    for i in range(4):
        e = mbr[446 + 16 * i:446 + 16 * (i + 1)]
        lba = struct.unpack('<I', e[8:12])[0]
        sectors = struct.unpack('<I', e[12:16])[0]
        if e[4] == 0x83 and sectors:
            part = (lba, sectors)
            break
    if not part:
        raise SystemExit('没有找到 Linux ext2 分区')
    lba, sectors = part
    f.seek(lba * 512)
    data = f.read(sectors * 512)
    if len(data) != sectors * 512:
        raise SystemExit('分区读取不完整')
    with open(out, 'wb') as g:
        g.write(data)
    print(f'partition lba={lba} sectors={sectors}')
PY

debugfs -w -R "mkdir /cfg" "$PART" >/dev/null 2>&1 || true
debugfs -w -R "mkdir /var" "$PART" >/dev/null 2>&1 || true
debugfs -w -R "mkdir /var/log" "$PART" >/dev/null 2>&1 || true
debugfs -w -R "mkdir /var/log/hepu" "$PART" >/dev/null 2>&1 || true
printf '10.0.2.2 6514 tls\n' > "$WORK/syslog.conf"
debugfs -w -R "rm /cfg/tls-ca.der" "$PART" >/dev/null 2>&1 || true
debugfs -w -R "write $WORK/ca.der /cfg/tls-ca.der" "$PART" >/dev/null
debugfs -w -R "rm /var/log/hepu/syslog.conf" "$PART" >/dev/null 2>&1 || true
debugfs -w -R "write $WORK/syslog.conf /var/log/hepu/syslog.conf" "$PART" >/dev/null

python3 - "$IMG" "$PART" <<'PY'
import sys
img, part = sys.argv[1], sys.argv[2]
with open(img, 'rb') as f:
    mbr = f.read(512)
for i in range(4):
    e = mbr[446 + 16 * i:446 + 16 * (i + 1)]
    if e[4] == 0x83 and int.from_bytes(e[12:16], 'little'):
        lba = int.from_bytes(e[8:12], 'little')
        break
else:
    raise SystemExit('没有找到 Linux ext2 分区')
with open(part, 'rb') as f, open(img, 'r+b') as g:
    g.seek(lba * 512)
    g.write(f.read())
print(f'partition written back at lba={lba}')
PY

echo "[4/6] 启动宿主 TLS syslog 服务端 :6514"
cat > "$WORK/server.py" <<'PY'
import socket, ssl, sys, time
cert, key, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(cert, key)
ctx.set_ciphers('AES128-GCM-SHA256:@SECLEVEL=0')
ctx.minimum_version = ssl.TLSVersion.TLSv1_2
ctx.maximum_version = ssl.TLSVersion.TLSv1_2
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(('127.0.0.1', 6514))
s.listen(8)
print('READY', flush=True)
while True:
    conn, addr = s.accept()
    print('CONN %s' % (addr,), flush=True)
    try:
        tls = ctx.wrap_socket(conn, server_side=True)
        tls.settimeout(20)
        chunks = []
        while True:
            data = tls.recv(4096)
            if not data:
                break
            chunks.append(data)
        msg = b''.join(chunks)
        print('RECV %d %r' % (len(msg), msg[:120]), flush=True)
        with open(out_path, 'ab') as f:
            f.write(msg)
            f.write(b'\n---\n')
        tls.close()
    except Exception as e:
        print('ERR %r' % (e,), flush=True)
        try:
            conn.close()
        except Exception:
            pass
PY
python3 "$WORK/server.py" "$WORK/server.crt" "$WORK/server.key" "$RECEIVED" \
    > "$SERVER_LOG" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 30); do
    if grep -aq 'READY' "$SERVER_LOG" 2>/dev/null; then break; fi
    sleep 0.2
done
if ! grep -aq 'READY' "$SERVER_LOG" 2>/dev/null; then
    echo "TLS syslog 服务端未就绪" >&2
    cat "$SERVER_LOG" >&2 || true
    exit 1
fi

echo "[5/6] 启动 QEMU（桌面模式，-nic user,model=e1000）"
QEMU_MODULE_DIR="$TC/usr/lib/x86_64-linux-gnu/qemu" \
LD_LIBRARY_PATH="$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
"$TC/usr/bin/qemu-system-x86_64" \
    -L "$DD" \
    -rtc base=localtime \
    -drive "format=raw,file=$IMG,file.locking=off" \
    -m 1024 -smp 2 \
    -vga std -display none -serial "file:$SERIAL" \
    -nic user,model=e1000 > "$WORK/qemu.log" 2>&1 &
QEMU_PID=$!

echo "[6/6] 等待 logd TLS 发送与服务端收包"
deadline=$((SECONDS + 180))
result=""
while [ "$SECONDS" -lt "$deadline" ]; do
    if [ -s "$RECEIVED" ] && grep -aq 'hepu-os logd' "$RECEIVED"; then
        result=pass
        # 等 logd 把本轮事件发完并打印 remote=成功计数；最多再等 40s。
        for _ in $(seq 1 80); do
            if grep -aF '[LOGD]' "$SERIAL" 2>/dev/null | grep -aq 'remote=[1-9]'; then
                break
            fi
            sleep 0.5
        done
        break
    fi
    if grep -aq '[SYSLOG-TLS] 握手失败' "$SERIAL" 2>/dev/null &&
       grep -aq 'unknown CA' "$SERIAL" 2>/dev/null; then
        result=cert-fail
        break
    fi
    sleep 0.5
done

if [ "$result" != "pass" ]; then
    echo "LOGD-TLS-E2E: FAIL（result=${result:-timeout}）" >&2
    echo "---- serial tail ----" >&2
    tail -120 "$SERIAL" >&2 || true
    echo "---- server log ----" >&2
    tail -60 "$SERVER_LOG" >&2 || true
    exit 1
fi

grep -aE '\[TLS12\]|\[SYSLOG-TLS\]|\[LOGD\]' "$SERIAL" \
    > "$WORK/tls-syslog-summary.txt" || true
echo "LOGD-TLS-E2E: PASS"
echo "---- serial summary ----"
cat "$WORK/tls-syslog-summary.txt"
echo "---- logd status ----"
grep -aF '[LOGD]' "$SERIAL" | tail -5 || true
echo "---- received ----"
head -40 "$RECEIVED"
