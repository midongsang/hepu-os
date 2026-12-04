#!/bin/bash
# ============================================================================
# TLS 端到端测试 —— 64 位自检镜像构建（编译期门控 TLS_E2E_SELFTEST=1）
#
# 与默认构建 / 回归镜像不同：本镜像按 `make TLS_E2E_SELFTEST=1` 编入开机自检，
# 用于在没有串口 shell 的桌面构建里自动跑一次真实 TLS1.2 握手。
#
# 用法：
#   bash tools/tls_e2e/build_image.sh                 # 缺镜像才构建
#   HEPU_REBUILD=1 bash tools/tls_e2e/build_image.sh  # 强制重建
#   HEPU_SKIP_BUILD=1 bash tools/tls_e2e/build_image.sh  # 只复用已有镜像
#
# 并发纪律：
#   - /tmp/hepu64_single.img 与 /tmp/hepu64_build 是全机固定路径，用
#     flock /tmp/hepu-img64.lock 包住整个“构建 + 出图”段；
#   - 出图后把镜像复制到运行时目录 $RUNTIME/hepu64.img，QEMU 只跑副本；
#   - 构建结束即删除 kernel/include/tls12_trusted_ca_test.h 测试头，
#     测试 CA 不留在内核源码树里。
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
RUNTIME="${HEPU_TLS_RUNTIME:-/tmp/hepu-tls-e2e}"
IMG="$RUNTIME/hepu64.img"
mkdir -p "$RUNTIME"

if [ "${HEPU_SKIP_BUILD:-0}" = "1" ]; then
  [ -f "$IMG" ] || { echo "HEPU_SKIP_BUILD=1 但镜像不存在: $IMG"; exit 2; }
  echo "[build] 复用已有镜像: $IMG"
  exit 0
fi

if [ -f "$IMG" ] && [ "${HEPU_REBUILD:-0}" != "1" ]; then
  echo "[build] 镜像已存在: $IMG（HEPU_REBUILD=1 可强制重建）"
  exit 0
fi

exec 9>/tmp/hepu-img64.lock
flock 9

# 构建中途失败也必须删测试头与带测试宏的对象，避免污染默认构建
trap 'bash "$ROOT/tools/tls_e2e/inject_trusted_ca.sh" restore >/dev/null 2>&1 || true' EXIT

echo "[build] $(date '+%F %T') 注入测试信任锚"
bash "$ROOT/tools/tls_e2e/inject_trusted_ca.sh" inject

echo "[build] $(date '+%F %T') 获取镜像构建锁，开始 stage2"
make -C "$ROOT/tools/hepboot/x86_64" >"$RUNTIME/build_stage2.log" 2>&1

echo "[build] $(date '+%F %T') 构建 64 位内核（TLS_E2E_SELFTEST=1）"
make -C "$ROOT/kernel/arch/x86_64" clean >/dev/null 2>&1 || true
make -C "$ROOT/kernel/arch/x86_64" TLS_E2E_SELFTEST=1 -j2 >"$RUNTIME/build_kernel.log" 2>&1

echo "[build] $(date '+%F %T') 制作单镜像"
bash "$ROOT/tools/make_single_img64.sh" >"$RUNTIME/build_img.log" 2>&1

cp /tmp/hepu64_single.img "$IMG"

# 构建结束删除测试头，避免测试 CA 残留在源码树
bash "$ROOT/tools/tls_e2e/inject_trusted_ca.sh" restore

echo "[build] $(date '+%F %T') 镜像就绪: $IMG ($(stat -c%s "$IMG") 字节)"
