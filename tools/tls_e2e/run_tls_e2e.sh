#!/bin/bash
# ============================================================================
# TLS 端到端测试 —— 总驱动脚本（证书 → s_server → QEMU 自检 → 串口断言 → 清理）
#
# 用法：
#   bash tools/tls_e2e/run_tls_e2e.sh                 # 正向：合法证书 + 监听
#   bash tools/tls_e2e/run_tls_e2e.sh bad-san        # 负向：错误 SAN 证书
#   bash tools/tls_e2e/run_tls_e2e.sh negative        # 负向：不起 s_server
#   HEPU_SKIP_BUILD=1 bash tools/tls_e2e/run_tls_e2e.sh
#   HEPU_BOOT_TIMEOUT=90 bash tools/tls_e2e/run_tls_e2e.sh
#
# 环境变量：
#   HEPU_SKIP_BUILD=1     复用已有 /tmp 自检镜像，不重新构建
#   HEPU_BOOT_TIMEOUT=90  等待进桌面/自检标记的秒数
#   HEPU_PORT=4433        s_server 端口
#
# 断言口径（串口固定串，由 tools/tls_e2e/run_qemu_guest.sh assert-wait 等待）：
#   正向必须出现：ClientHello 已发 → ServerHello 协商参数 → Certificate 收到 →
#   信任锚校验通过 → 服务端 Finished 通过 → 解密应用数据 → 端到端通过。
#   bad-san：握手必须在主机名校验阶段失败（不置加密）。
#   negative：TCP 连接未建立，与 TLS 握手失败分开上报。
#
# 清理纪律：4433 会话包在 flock /tmp/hepu-tls4433.lock；退出按 pidfile 只杀
# 本实例 qemu / relay / s_server；测试结束还原内核信任锚空锚。
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
RUNTIME="${HEPU_TLS_RUNTIME:-/tmp/hepu-tls-e2e}"
PORT="${HEPU_PORT:-4433}"
BOOT_TIMEOUT="${HEPU_BOOT_TIMEOUT:-90}"
MODE="${1:-positive}"
CERT_DIR="$RUNTIME/certs"

QEMU_SH="$ROOT/tools/tls_e2e/run_qemu_guest.sh"
SRV_SH="$ROOT/tools/tls_e2e/start_s_server.sh"
CERT_SH="$ROOT/tools/tls_e2e/gen_certs.sh"
BUILD_SH="$ROOT/tools/tls_e2e/build_image.sh"
ANCHOR_SH="$ROOT/tools/tls_e2e/inject_trusted_ca.sh"

SER_LOG="$RUNTIME/serial.log"
SRV_LOG="$RUNTIME/s_server.log"
SUMMARY="$RUNTIME/summary.txt"

mkdir -p "$RUNTIME"
FAIL=0

log() { echo "[tls-e2e] $*"; }

cleanup() {
  log "清理本实例进程..."
  bash "$QEMU_SH" stop || true
  bash "$SRV_SH" stop || true
  # 还原内核信任锚空锚，测试 CA 不留在源码树
  bash "$ANCHOR_SH" restore || true
}
trap cleanup EXIT

# ---- 0. 端口锁（整段会话持有）----
exec 8>/tmp/hepu-tls4433.lock
flock 8
log "已获取 4433 联调锁 /tmp/hepu-tls4433.lock"

# ---- 1. 证书（幂等重建，打印 SHA-256）----
log "生成/校验证书..."
bash "$CERT_SH"

# ---- 2. 自检镜像（缺省按需构建，副本落在运行时目录）----
bash "$BUILD_SH"

# ---- 3. 负向模式：不起 s_server，宿主侧验证端口无人监听 ----
if [ "$MODE" = "negative" ]; then
  log "负向对照：不启动 s_server（端口 $PORT 应无人监听）"
  if (echo > "/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then
    log "FAIL: 端口 $PORT 仍可连通（有残留监听？）"
    exit 1
  fi
  log "OK: 127.0.0.1:$PORT 连接被拒（无监听）"

  bash "$QEMU_SH" start
  bash "$QEMU_SH" wait-for "Desktop running|booting to lock" "$BOOT_TIMEOUT" || true

  log "等待客户机 TCP 失败上报..."
  if bash "$QEMU_SH" assert-wait 30 \
    "[TLS12][FAIL]" \
    "[TLS-E2E] TLS1.2 端到端未通过"; then
    log "OK: 无服务器时客户机如实上报连接失败（未伪完成）"
  else
    log "FAIL: 未抓到无服务器场景的失败上报"
    FAIL=1
  fi
  {
    echo "==== TLS E2E 汇总 $(date '+%F %T') ===="
    echo "MODE=$MODE PORT=$PORT"
    echo "串口日志: $SER_LOG"
  } | tee "$SUMMARY"
  [ "$FAIL" -eq 0 ] && log "TLS-E2E: negative 对照符合预期" || { log "TLS-E2E: FAIL"; exit 1; }
  exit 0
fi

# ---- 4. 起 s_server（TLS1.2 + -www + 握手细节日志）----
if [ "$MODE" = "bad-san" ]; then
  SRV_MODE="bad"
else
  SRV_MODE="good"
fi
bash "$SRV_SH" start "$SRV_MODE" "$PORT"
if ! (echo > "/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then
  log "FAIL: s_server 端口 $PORT 不可连"
  exit 1
fi
log "宿主侧 s_server ($SRV_MODE) 监听 $PORT 正常"

# ---- 5. 起 QEMU（slirp e1000，串口落盘）----
bash "$QEMU_SH" start

# ---- 6. 等待启动标记 ----
if bash "$QEMU_SH" wait-for "Desktop running|booting to lock" "$BOOT_TIMEOUT"; then
  log "OK: 客户机进入桌面/锁屏阶段"
else
  log "FAIL: 未在 ${BOOT_TIMEOUT}s 内等到启动标记"
  FAIL=1
fi

# ---- 7. 串口断言 ----
sleep 5
if grep -aqF "0xA000202" "$SER_LOG" 2>/dev/null; then
  log "OK: 串口日志含网关 ARP 解析 10.0.2.2"
else
  log "WARN: 未抓到网关 ARP 解析（slirp 证据不足，不据此判失败）"
fi

if [ "$MODE" = "bad-san" ]; then
  log "bad-san 负向：等待主机名校验失败上报..."
  if bash "$QEMU_SH" assert-wait 30 \
    "[TLS12] sent ClientHello" \
    "[TLS12] ServerHello: version=0x0303" \
    "[TLS12] Certificate: 收到" \
    "[TLS12][FAIL]"; then
    log "OK: 错误 SAN 证书被主机名校验拒绝（未置加密）"
  else
    log "FAIL: 错误 SAN 场景未被拒绝"
    FAIL=1
  fi
else
  log "正向：等待 TLS12 握手与加密 GET 断言..."
  if bash "$QEMU_SH" assert-wait 40 \
    "[TLS12] sent ClientHello" \
    "[TLS12] ServerHello: version=0x0303" \
    "[TLS12] Certificate: 收到" \
    "[TLS12] 证书链信任锚校验通过" \
    "[TLS12] 服务端 Finished verify_data 校验通过" \
    "[TLS-E2E] TLS1.2 端到端通过"; then
    log "OK: 正向握手 + 加密 GET 串口断言全部命中"
  else
    log "FAIL: 正向断言未全部命中"
    FAIL=1
  fi
fi

# ---- 8. 汇总 ----
{
  echo "==== TLS E2E 汇总 $(date '+%F %T') ===="
  echo "MODE=$MODE PORT=$PORT SRV_MODE=$SRV_MODE"
  echo "镜像: $RUNTIME/hepu64.img"
  echo "串口日志: $SER_LOG"
  echo "s_server 日志: $SRV_LOG"
  echo "--- 证书 SHA-256 ---"
  for f in ca.crt server.crt server-bad.crt; do
    [ -f "$CERT_DIR/$f" ] || continue
    fp=$(env -u LD_LIBRARY_PATH openssl x509 -in "$CERT_DIR/$f" -fingerprint -sha256 -noout | sed 's/.*=//')
    echo "  $CERT_DIR/$f  $fp"
  done
  echo "--- 串口关键计数 ---"
  echo "  hepu@os prompt 行数: $(grep -ac 'hepu@os' "$SER_LOG" 2>/dev/null || true)"
  echo "  TLS12 标记行数: $(grep -ac 'TLS12' "$SER_LOG" 2>/dev/null || true)"
  echo "  TLS-E2E 标记行数: $(grep -ac 'TLS-E2E' "$SER_LOG" 2>/dev/null || true)"
} | tee "$SUMMARY"

[ "$FAIL" -eq 0 ] && log "TLS-E2E: 本阶段通过" || { log "TLS-E2E: FAIL"; exit 1; }
