#!/bin/bash
# ============================================================================
# 确定性生成 32 位冒烟用 ext2 测试盘（MBR + 0x83 分区 @ LBA2048 + ext2 分区）。
#
# 用途：tools/regress/smoke32.sh 默认带盘启动时调用，让 p3-security 两个用例
#       有真实 ext2 后端可跑（不再退化为 KUNIT_SKIP）。
#
# 口径（与 tools/verify_p1p3.sh 的造盘逻辑保持一致，仅去掉其全局 pkill）：
#   - 64MB 整盘镜像；ext2 分区 58368 块 × 1024B，类型 0x83，起始 LBA 2048。
#   - 每次运行从干净盘开始：先删旧盘与旧分区文件。mke2fs -F 只重写元数据，
#     不会清空旧文件残留的块内容/目录项；复用旧分区会让 mkdir/mv 误判
#     “已存在”（verify_p1p3.sh 里有同样注释）。
#   - 本脚本只造镜像、不起 QEMU，不做任何 pkill；实例起停由调用方按 pidfile 管理。
#
# 环境变量：
#   HEPU_SMOKE32_DISK  整盘镜像路径（默认 /tmp/hepu-smoke32-test.img）
#
# 注意：镜像必须放在 /tmp（overlay/ext4）一类本地文件系统上。/home/user 下的
# 网络文件系统在 QEMU 被 SIGKILL 后会残留写锁，导致下一次启动报
# "Failed to get write lock"；既有 verify_p1p3.sh / gate.sh 的测试盘也都放 /tmp。
#
# 用法：bash tools/regress/make_smoke32_disk.sh
# ============================================================================
set -u
source "$(dirname "$0")/env.sh"

DISK="${HEPU_SMOKE32_DISK:-/tmp/hepu-smoke32-test.img}"
PART="${DISK%.img}.part.img"
BLOCKS=58368          # ext2 块数（1024B/块，约 58MB），与 verify_p1p3.sh 同口径
DISK_MB=64
START_LBA=2048

mkdir -p "$(dirname "$DISK")"

# 干净起点：删除旧分区文件与整盘镜像，避免旧目录项残留干扰后续 mkdir/mv 判定。
rm -f "$DISK" "$PART"

log "生成确定性 ext2 测试盘: $DISK (${DISK_MB}MB, ext2 ${BLOCKS} 块 @ LBA ${START_LBA})"

python3 - <<PY
import os, struct, subprocess
disk = "$DISK"; part = "$PART"
blocks = $BLOCKS; disk_mb = $DISK_MB; start = $START_LBA

# 分区文件刚被删除，这里从全零空白 ext2 开始构建。
subprocess.run(["mke2fs", "-q", "-t", "ext2", "-b", "1024", "-F", part, str(blocks)],
               check=True)

with open(disk, "wb") as f:
    f.truncate(disk_mb * 1024 * 1024)
# QEMU 的 IDE PIO 写入在稀疏文件新分配的末尾扇区会失败（write last-sector FAIL），
# 预分配整盘，保证首次启动就能通过 IDE 自检和 ext2 挂载。
fd = os.open(disk, os.O_RDWR)
try:
    os.posix_fallocate(fd, 0, disk_mb * 1024 * 1024)
finally:
    os.close(fd)
# fallocate 只保证块已分配，末尾扇区仍可能是未写洞；QEMU 首次 PIO 写该扇区
# 会报 wait_ready FAIL。显式写一次末尾扇区，确保 IDE 自检可写。
with open(disk, "r+b") as f:
    f.seek(disk_mb * 1024 * 1024 - 512)
    f.write(bytes(512))

sectors = blocks * 1024 // 512
mbr = bytearray(512)
# 单分区：起始 LBA 2048，类型 0x83（Linux ext2）
mbr[446:462] = struct.pack("<BBBBBBBBII",
    0x00, 0xFE, 0xFF, 0xFF, 0x83, 0xFE, 0xFF, 0xFF, start, sectors)
mbr[510] = 0x55
mbr[511] = 0xAA
with open(disk, "r+b") as f:
    f.seek(0)
    f.write(bytes(mbr))

with open(part, "rb") as src, open(disk, "r+b") as dst:
    dst.seek(start * 512)
    dst.write(src.read())

print(f"  MBR + ext2 分区 @ LBA {start} 就绪（{sectors} 扇区）")
PY

# 夹具账户：p3-security/s3_normal_user_denied 要求 auth64_is_configured()==1。
# 干净 mke2fs 盘没有 /account.conf，若不注入，用例会在第一条断言即失败。
# 口令仅本回归使用（默认 hepu123），不是发行版默认口令；hash 与 build_all.sh 同口径。
# 写 role=2 模拟持久化机主角色；auth64_current_role() 已修为按当前用户
# 推导，切到 user1 后返回 normal。
HASH=$(printf '%s' "$FIXTURE_PASSWORD" | sha256sum | awk '{print $1}')
ACC_TMP="${PART}.account"
printf 'user=dev\nrole=2\nhash=%s\nadminhash=%s\n' "$HASH" "$HASH" > "$ACC_TMP"
if ! debugfs -w -R "write $ACC_TMP /account.conf" "$PART" >/dev/null 2>&1; then
    rm -f "$ACC_TMP"
    log "✗ 无法向测试盘写入 /account.conf"
    exit 1
fi
rm -f "$ACC_TMP"

# 分区文件已在 Python 阶段拷入整盘；注入 /account.conf 后必须把分区重新
# 写回整盘，否则 QEMU 读到的仍是注入前的旧分区。
dd if="$PART" of="$DISK" bs=512 seek="$START_LBA" conv=notrunc status=none

# 落盘后校验：超级块可读，避免把坏镜像交给冒烟用例。
if ! debugfs -R "stats" "$PART" >/dev/null 2>&1; then
    log "✗ ext2 分区校验失败（debugfs 无法读取超级块）"
    exit 1
fi
if ! debugfs -R "cat /account.conf" "$PART" 2>/dev/null | grep -q '^hash='; then
    log "✗ 测试盘 /account.conf 校验失败"
    exit 1
fi

# 冷盘首次 PIO 写末尾扇区会超过 IDE 驱动等待窗口；顺序读一遍把镜像
# 预热进页缓存，保证冒烟首启即可通过 IDE 自检（不是产品盘行为）。
dd if="$DISK" of=/dev/null bs=1M status=none
ls -l "$DISK"
log "测试盘就绪: $DISK"
