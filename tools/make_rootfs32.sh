#!/usr/bin/env bash
# ============================================================================
# 赫普OS 32 位 ext2 rootfs
#
# 目的：把 32 位发布从“桌面塞在 initrd 里”推进到 Linux 常见的
#       “磁盘 0x83 分区 + ext2 rootfs”。initrd 仍保留一份 udesk，
#       作为 rootfs 缺失/读失败时的恢复路径。
#
# 用法:
#   tools/make_rootfs32.sh [输出路径]
#   HEPU_ROOTFS32_MB=16 tools/make_rootfs32.sh /tmp/rootfs32.ext2
#
# 依赖: mke2fs（e2fsprogs，支持 -d 目录导入）
# ============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/build/hepu-os-32-rootfs.ext2}"
SIZE_MB="${HEPU_ROOTFS32_MB:-16}"
UDESK="${HEPU_UDESK32:-$ROOT/build_v250/user/udesk.elf}"

[ -f "$UDESK" ] || {
    echo "缺少 32 位桌面: $UDESK" >&2
    echo "先构建 32 位用户程序（make -C user BUILD_DIR=build_v250 或项目对应目标）" >&2
    exit 1
}

command -v mke2fs >/dev/null 2>&1 || {
    echo "缺少 mke2fs（e2fsprogs）" >&2
    exit 1
}

STAGE="$(mktemp -d "${TMPDIR:-/tmp}/hepu-rootfs32.XXXXXX")"
cleanup() { rm -rf "$STAGE"; }
trap cleanup EXIT

mkdir -p "$STAGE"/bin "$STAGE"/fonts "$STAGE"/etc/hepushell \
         "$STAGE"/usr/share/wallpapers "$STAGE"/usr/share/samples "$STAGE"/mnt

# 桌面本体。发布根里必须有一份，不能只依赖 initrd。
cp "$UDESK" "$STAGE/bin/udesk.elf"
chmod 0755 "$STAGE/bin/udesk.elf"

# 32 位用户应用（.hug）。桌面/应用启动仍可按绝对路径回退 initrd，
# 但把常用应用放进 rootfs，rootfs 才是一个可独立更新的发布根。
if [ -d "$ROOT/build_v250/user" ]; then
    for f in "$ROOT"/build_v250/user/*.hug; do
        [ -f "$f" ] || continue
        cp "$f" "$STAGE/bin/$(basename "$f")"
        chmod 0644 "$STAGE/bin/$(basename "$f")"
    done
fi
[ -f "$ROOT/build_v250/logd32.elf" ] && cp "$ROOT/build_v250/logd32.elf" "$STAGE/bin/logd32.elf"

# 字体：32 位 UI 字体和终端/兼容字体都要在 rootfs；内核只保留 8×16 兜底。
for f in HepuUI32.ttf DejaVuSans.ttf DejaVuSans-Subset.ttf \
         NotoSansCJK-Subset.ttf DroidSansFallback-Subset.ttf \
         OpenMonoNerd-Regular.ttf OpenMonoNerd-ASCII.ttf OpenMonoNerd-OFL.txt; do
    if [ -f "$ROOT/kernel/fonts/$f" ]; then
        cp "$ROOT/kernel/fonts/$f" "$STAGE/fonts/$f"
    fi
done

# 壁纸：32 位预解码 RGBA 和 PNG 都放进去；缺失时桌面仍可回退纯色。
[ -f "$ROOT/assets/wallpapers/hepu-default-384x216.rgba" ] && \
    cp "$ROOT/assets/wallpapers/hepu-default-384x216.rgba" "$STAGE/usr/share/wallpapers/"
[ -f "$ROOT/assets/samples/wallpaper.png" ] && \
    cp "$ROOT/assets/samples/wallpaper.png" "$STAGE/usr/share/wallpapers/wallpaper.png"
if [ -d "$ROOT/assets/samples" ]; then
    for f in "$ROOT"/assets/samples/*.png; do
        [ -f "$f" ] || continue
        cp "$f" "$STAGE/usr/share/samples/$(basename "$f")"
    done
fi

# 终端/桌面配置。
[ -f "$ROOT/rootfs/etc/terminal.conf" ] && cp "$ROOT/rootfs/etc/terminal.conf" "$STAGE/etc/terminal.conf"
[ -f "$ROOT/rootfs/etc/hepushell/config.hsqml" ] && \
    cp "$ROOT/rootfs/etc/hepushell/config.hsqml" "$STAGE/etc/hepushell/config.hsqml"

mkdir -p "$(dirname "$OUT")"
rm -f "$OUT"
# -d 直接把目录树写进 ext2，避免 debugfs 一条条写入时丢权限/目录。
# 构建机上普通用户 uid/gid 不应带进发布 rootfs；Linux rootfs 的 /、/bin、/etc
# 归 root 所有，运行时权限才有意义。优先用用户命名空间里的 root 写盘，
# 没有 unshare 的构建机退回普通用户（内核当前不校验属主，但发布根不干净）。
MKE2FS=(mke2fs -q -t ext2 -F -L HEPU_ROOT -E root_owner=0:0 -d "$STAGE" "$OUT" "${SIZE_MB}M")
if unshare -r true 2>/dev/null; then
    unshare -r "${MKE2FS[@]}"
else
    "${MKE2FS[@]}"
fi

# 自检：桌面、字体、壁纸、配置必须在根里。
for path in /bin/udesk.elf /fonts/HepuUI32.ttf /usr/share/wallpapers/hepu-default-384x216.rgba; do
    debugfs -R "stat $path" "$OUT" 2>/dev/null | grep -q 'Inode:' || {
        echo "rootfs 自检失败: 缺少 $path" >&2
        exit 1
    }
done

echo "[rootfs32] $OUT ($(du -h "$OUT" | cut -f1), ${SIZE_MB}MB)"
echo "[rootfs32] /bin/udesk.elf + fonts + wallpapers + /etc"
