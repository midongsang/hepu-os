#!/bin/bash
# 赫普OS 双内核镜像制作脚本
# 布局：MBR + Stage2 + 64位内核 + 32位内核 + ext2根分区

PROJECT=$(cd "$(dirname "$0")/.." && pwd)
# i386 运行时定位点（CI 无 root 时指向解包 sysroot）
I386_LD=${HEPU_I386_LD:-/lib/ld-linux.so.2}
I386_LIBC=${HEPU_I386_LIBC:-/lib/i386-linux-gnu/libc.so.6}
I386_SDL=${HEPU_I386_SDL:-}
# 允许门禁/并行构建覆盖输出路径，避免固定 /tmp 路径互相踩踏。
IMG=${HEPU_IMG:-/tmp/hepu64_single.img}
TMPDIR=${HEPU_BUILD_DIR:-/tmp/hepu64_build}
SIZE_MB=${HEPU_IMG_SIZE_MB:-256}   # V0.13.53: 出厂镜像=试用+安装介质, 256MB(体积减半)
SYS_MB=${HEPU_SYS_MB:-224}          # V0.13.53: 系统分区(ext2), 适配256MB镜像(从LBA13000起, 上限~248MB)
# V0.13.52: 配置/自由分区不在出厂镜像预分配(镜像=整盘拷贝, 预分配会让镜像膨胀)
# 分区大小只在安装向导(install64)写目标硬盘时分配: P1可增大/ P2默认512MB / P3剩余, 只受硬盘容量限制

# 布局常量：单一真源 tools/boot_layout.env（与 Stage2 硬编码由 check_boot_layout.py 校验）
source "$PROJECT/tools/boot_layout.env"
SYS_SECTORS=$((SYS_MB * 2048))      # 系统分区扇区数（三区制 P1）

# G0/I1: 预置 xash 会话脚本与 hug/hepkg（有 musl-gcc 时自动构建；缺失则跳过但打印提示）
HEPKG_BIN=${HEPU_HEPKG_BIN:-$PROJECT/build_x86_64/hug}
if [ ! -f "$HEPKG_BIN" ] && [ -x "$PROJECT/tools/build_hepkg.sh" ]; then
    "$PROJECT/tools/build_hepkg.sh" >/tmp/hepu_hepkg_build.log 2>&1 || true
fi
RM_BIN=${HEPU_RM_BIN:-$PROJECT/build_x86_64/hepu-rm}
if [ ! -f "$RM_BIN" ] && [ -x "$PROJECT/tools/build_rm.sh" ]; then
    "$PROJECT/tools/build_rm.sh" >/tmp/hepu_rm_build.log 2>&1 || true
fi
# P1-4 构建可复现性：`make -C user clean` 会清掉 user/build/linux_m1，旧脚本只在目录存在时
# 复制 M1 探针，导致后续 gate64 shell 缺 /bin/m1_futex_stress.elf。缺失时自动重建探针套件。
if [ ! -f "$PROJECT/user/build/linux_m1/futex_stress.elf" ] && [ -x "$PROJECT/tools/build_m1_suite.sh" ]; then
    echo "M1 探针缺失，自动运行 tools/build_m1_suite.sh ..."
    bash "$PROJECT/tools/build_m1_suite.sh" >/tmp/hepu_m1_build.log 2>&1 || true
fi
# D2: hepu-runapp 启动契约 helper（缺失时尝试静态构建）
RUNAPP_BIN=${HEPU_RUNAPP_BIN:-$PROJECT/build_x86_64/hepu-runapp}
if [ ! -f "$RUNAPP_BIN" ] && [ -x "$PROJECT/tools/build_runapp.sh" ]; then
    "$PROJECT/tools/build_runapp.sh" >/tmp/hepu_runapp_build.log 2>&1 || true
fi
XASH_SESSION_SH="$PROJECT/rootfs/usr/bin/xash-session.sh"

# 清理
rm -f $IMG
mkdir -p $TMPDIR

# 校验 ext2 根目录关键项。fallback 路径曾出现“镜像已生成但根目录缺
# bin/lib/lib64”的偶发问题；不能只看脚本退出码，必须在写入镜像前后各查一次。
verify_ext2_root() {
    local fs=$1
    local out
    out=$(debugfs -R 'ls -l /' "$fs" 2>/dev/null) || {
        echo "[错误] debugfs 无法读取根目录: $fs" >&2
        return 1
    }
    for d in bin lib lib64 fonts etc; do
        if ! printf '%s\n' "$out" | awk -v d="$d" '$NF == d { found = 1 } END { exit !found }'; then
            echo "[错误] ext2 根目录缺少 /$d: $fs" >&2
            return 1
        fi
    done
    return 0
}

# 1. 创建256MB镜像
truncate -s ${SIZE_MB}M $IMG 2>/dev/null   # V0.13.55: 稀疏创建, 物理占用=实际数据
echo "[1/6] 镜像创建完成（${SIZE_MB}MB）"

# 2. 写入MBR
# 构建链加固：镜像依赖 hepboot_mbr.bin，但没有任何 Makefile/CI 目标自动构建它，
# 缺失时 dd 会静默失败，导致镜像前 446 字节无 MBR 引导代码、无法从 MBR 启动。
# 打包前若缺失则自动构建（gcc -m32 → ld 0x7C00 → objcopy）。
MBR_BIN=$PROJECT/tools/hepboot/hepboot_mbr.bin
if [ ! -f "$MBR_BIN" ]; then
    echo "[2a] 构建 MBR 引导桩..."
    gcc -m32 -c "$PROJECT/tools/hepboot/hepboot_mbr.S" -o "$TMPDIR/mbr.o" \
        && ld -Ttext=0x7C00 -m elf_i386 "$TMPDIR/mbr.o" -o "$TMPDIR/mbr.elf" \
        && objcopy -O binary "$TMPDIR/mbr.elf" "$MBR_BIN" \
        || { echo "[错误] MBR 引导桩构建失败，中止（检查 TMPDIR 权限与 32 位工具链）"; exit 1; }
fi
dd if=$MBR_BIN of=$IMG bs=512 count=1 conv=notrunc \
    || { echo "[错误] MBR 写入失败，中止"; exit 1; }
echo "[2/6] MBR引导桩写入完成"

# 3. 创建MBR分区表（ext2从LBA9000开始）
#    ⚠️ CHS 字段不能留 0 —— 部分 BIOS 混合模式下查 CHS 确认分区边界
python3 << PYEOF
import struct
IMG='$IMG'
EXT2_LBA=$EXT2_LBA
SYS_SECTORS=$SYS_SECTORS
END_LBA=EXT2_LBA+SYS_SECTORS-1

# MBR CHS 公式（LBA 转 1023/255/63 兼容表示法）
# sector 从 1 起，cylinder 10 bit，sector 6 bit，head 8 bit
def lba_to_chs(lba):
    if lba >= 1023*255*63:   # 超出 CHS 上限，填 1023/254/63（LBA 标记）
        return (254, 63, 1023)
    hpc, spt = 255, 63
    cylinder = lba // (hpc * spt)
    head     = (lba % (hpc * spt)) // spt
    sector   = (lba % spt) + 1
    return (head, sector, cylinder)

def pack_chs(head, sector, cylinder):
    # byte[1]=head, byte[2]=sector低6bit | cylinder高2bit, byte[3]=cylinder低8bit
    return bytes([head, ((sector & 0x3F) | ((cylinder & 0x300) >> 2)), (cylinder & 0xFF)])

sh, ss, sc = lba_to_chs(EXT2_LBA)
eh, es, ec = lba_to_chs(END_LBA)
chs_start = pack_chs(sh, ss, sc)
chs_end   = pack_chs(eh, es, ec)

print(f"  MBR PTE CHS: start=H{sh} S{ss} C{sc}  end=H{eh} S{es} C{ec}  LBA={EXT2_LBA}..{END_LBA}")

with open(IMG, 'r+b') as f:
    f.seek(446)
    entry = bytes([0x80]) + chs_start + bytes([0x83]) + chs_end \
          + struct.pack('<I', EXT2_LBA) + struct.pack('<I', SYS_SECTORS)
    assert len(entry) == 16
    f.write(entry)
    f.write(b'\x00' * 48)   # PTE 2-4 空
    f.seek(510)
    f.write(b'\x55\xAA')
PYEOF
echo "[3/6] MBR分区表创建完成（ext2 @ LBA$EXT2_LBA）"

# 4. 写入Stage2（LBA34-97，32KB）
# 先按源码重建，避免 stage2_64.bin 是旧产物时仍按旧块数截断增长后的内核。
if ! make -C "$PROJECT/tools/hepboot/x86_64" >/tmp/hepu_stage2_build.log 2>&1; then
    echo "[4/6] Stage2 构建失败："
    cat /tmp/hepu_stage2_build.log
    exit 1
fi
dd if=$PROJECT/tools/hepboot/x86_64/stage2_64.bin of=$IMG bs=512 seek=$STAGE2_LBA count=$STAGE2_SECTORS conv=notrunc 2>/dev/null
echo "[4/6] Stage2写入完成（32KB）"

# 5. 写入64位内核（LBA 由 boot_layout.env 定义；44×32KB 上限硬护栏）
python3 "$PROJECT/tools/check_boot_layout.py" --kernel "$PROJECT/build_x86_64/hepu-kernel64.bin" || exit 1
KERNEL64_SIZE=$(stat -c%s $PROJECT/build_x86_64/hepu-kernel64.bin)
dd if=$PROJECT/build_x86_64/hepu-kernel64.bin of=$IMG bs=512 seek=$KERNEL64_LBA conv=notrunc
echo "[5/6] 64位内核写入完成（LBA$KERNEL64_LBA，${KERNEL64_SIZE}字节）"

# 5b. 写入32位内核（LBA4700+，最多4.1MB）
if [ -f $PROJECT/build_v250/hepu-kernel.bin ]; then
    K32_SECTORS=$((($(stat -c%s $PROJECT/build_v250/hepu-kernel.bin) + 511) / 512))
    K32_END=$((KERNEL32_LBA + K32_SECTORS))
    if [ "$K32_END" -gt "$EXT2_LBA" ]; then
        echo "错误: 32位内核占用至 LBA$K32_END，与 ext2(LBA$EXT2_LBA)重叠" >&2
        exit 1
    fi
    dd if=$PROJECT/build_v250/hepu-kernel.bin of=$IMG bs=512 seek=$KERNEL32_LBA conv=notrunc
    echo "[5b] 32位内核写入完成（LBA$KERNEL32_LBA，至LBA$K32_END）"
fi

# 6. 创建ext2文件系统（从LBA13000开始）
EXT2_OFFSET=$((EXT2_LBA * 512))
LOOPDEV=$(losetup -f --show -o $EXT2_OFFSET $IMG 2>/dev/null)
if [ -n "$LOOPDEV" ]; then
    mkfs.ext2 -F -L "HEPU_ROOT" $LOOPDEV 2>/dev/null
    # 复制字体文件到ext2分区
    mkdir -p /tmp/hepu_root_mnt
    mount $LOOPDEV /tmp/hepu_root_mnt 2>/dev/null
    if [ -d /tmp/hepu_root_mnt ]; then
        mkdir -p /tmp/hepu_root_mnt/fonts
        mkdir -p /tmp/hepu_root_mnt/boot
        mkdir -p /tmp/hepu_root_mnt/etc/hepushell
        # V0.54.13: Xcursor 光标主题 (/usr/share/cursors/*.xcur)
        if [ -d ${PROJECT}/assets/cursors ]; then
            mkdir -p /tmp/hepu_root_mnt/usr/share/cursors
            cp ${PROJECT}/assets/cursors/*.xcur /tmp/hepu_root_mnt/usr/share/cursors/ 2>/dev/null
        fi
        # V0.54.13 P0: PNG 样本图 (/usr/share/samples/*.png)
        if [ -d ${PROJECT}/assets/samples ]; then
            mkdir -p /tmp/hepu_root_mnt/usr/share/samples
            cp ${PROJECT}/assets/samples/*.png /tmp/hepu_root_mnt/usr/share/samples/ 2>/dev/null
            # PNG 壁纸（S2b③b：hpdesk 0..2 三张）
            mkdir -p /tmp/hepu_root_mnt/usr/share/wallpapers
            for wp in wallpaper.png wallpaper-1.png wallpaper-2.png wallpaper-2.jpg; do
                [ -f "${PROJECT}/assets/samples/$wp" ] && \
                    cp "${PROJECT}/assets/samples/$wp" /tmp/hepu_root_mnt/usr/share/wallpapers/ 2>/dev/null
            done
            # 壁纸编号语义版本：2 = hpdesk 0..2 PNG / 3 DUSK / 4 OCEAN / 5 SOLID
            mkdir -p /tmp/hepu_root_mnt/data
            printf '2' > /tmp/hepu_root_mnt/data/k2_wp_schema
        fi
        cp ${PROJECT}/kernel/fonts/DejaVuSans.ttf /tmp/hepu_root_mnt/fonts/ 2>/dev/null
        cp ${PROJECT}/kernel/fonts/OpenMonoNerd-Regular.ttf /tmp/hepu_root_mnt/fonts/ 2>/dev/null
        cp ${PROJECT}/kernel/fonts/OpenMonoNerd-ASCII.ttf /tmp/hepu_root_mnt/fonts/ 2>/dev/null
        cp ${PROJECT}/kernel/fonts/OpenMonoNerd-OFL.txt /tmp/hepu_root_mnt/fonts/ 2>/dev/null
        # 终端字体配置（font-family 文件路径）
        mkdir -p /tmp/hepu_root_mnt/etc
        cp ${PROJECT}/rootfs/etc/terminal.conf /tmp/hepu_root_mnt/etc/terminal.conf 2>/dev/null
        # G0/I1: 预置 xash 会话脚本、hug/hepkg 与安装规范目录
        mkdir -p /tmp/hepu_root_mnt/usr/bin /tmp/hepu_root_mnt/usr/src/hug \
                 /tmp/hepu_root_mnt/data/apps /tmp/hepu_root_mnt/data/Packages \
                 /tmp/hepu_root_mnt/cfg /tmp/hepu_root_mnt/tmp
        chmod 1777 /tmp/hepu_root_mnt/tmp 2>/dev/null || true
        if [ -f "$XASH_SESSION_SH" ]; then
            cp "$XASH_SESSION_SH" /tmp/hepu_root_mnt/usr/bin/xash-session.sh
            chmod 755 /tmp/hepu_root_mnt/usr/bin/xash-session.sh
        fi
        if [ -f "$HEPKG_BIN" ]; then
            cp "$HEPKG_BIN" /tmp/hepu_root_mnt/usr/bin/hug
            cp "$HEPKG_BIN" /tmp/hepu_root_mnt/usr/bin/hepkg
            chmod 755 /tmp/hepu_root_mnt/usr/bin/hug /tmp/hepu_root_mnt/usr/bin/hepkg
            echo "  hepkg/hug 已复制到 ext2 (/usr/bin/hepkg)"
        else
            echo "  [WARN] 未找到 hepkg 二进制（运行 tools/build_hepkg.sh 生成 build_x86_64/hug）"
        fi
        if [ -f "$RM_BIN" ]; then
            cp "$RM_BIN" /tmp/hepu_root_mnt/usr/bin/hepu-rm
            chmod 755 /tmp/hepu_root_mnt/usr/bin/hepu-rm
            echo "  hepu-rm 已复制到 ext2 (/usr/bin/hepu-rm)"
        else
            echo "  [WARN] 未找到 hepu-rm 二进制（运行 tools/build_rm.sh 生成 build_x86_64/hepu-rm）"
        fi
        if [ -f "$RUNAPP_BIN" ]; then
            cp "$RUNAPP_BIN" /tmp/hepu_root_mnt/bin/hepu-runapp.elf
            chmod 755 /tmp/hepu_root_mnt/bin/hepu-runapp.elf
            echo "  hepu-runapp 已复制到 ext2 (/bin/hepu-runapp.elf)"
        else
            echo "  [WARN] 未找到 hepu-runapp 二进制（运行 tools/build_runapp.sh）"
        fi
        cp "$PROJECT/tools/hug/hug.c" /tmp/hepu_root_mnt/usr/src/hug/hug.c 2>/dev/null
        cp "$PROJECT/tools/hug/hug3_impl.inc" /tmp/hepu_root_mnt/usr/src/hug/hug3_impl.inc 2>/dev/null
        # P4: S4 用户态 getdents 探针（loop 分支与 debugfs 分支保持一致）
        mkdir -p /tmp/hepu_root_mnt/bin
        mkdir -p /tmp/hepu_root_mnt/mnt
        if [ -f ${PROJECT}/user/build/vfs_test64.elf ]; then
            cp ${PROJECT}/user/build/vfs_test64.elf /tmp/hepu_root_mnt/bin/vfs_test64.elf 2>/dev/null
            echo "  VFS open/mount 探针已复制到 ext2 (/bin/vfs_test64.elf)"
        fi
        if [ -f ${PROJECT}/user/build/p15_mount_test.elf ]; then
            cp ${PROJECT}/user/build/p15_mount_test.elf /tmp/hepu_root_mnt/bin/p15_mount_test.elf 2>/dev/null
            echo "  OPEN-08 P2 mount(2) 探针已复制到 ext2 (/bin/p15_mount_test.elf)"
        fi
        if [ -f ${PROJECT}/user/build/sys04b_test.elf ]; then
            cp ${PROJECT}/user/build/sys04b_test.elf /tmp/hepu_root_mnt/bin/sys04b_test.elf 2>/dev/null
            echo "  SYS-04b 长尾探针已复制到 ext2 (/bin/sys04b_test.elf)"
        fi
        if [ -f ${PROJECT}/user/build/swap_test.elf ]; then
            cp ${PROJECT}/user/build/swap_test.elf /tmp/hepu_root_mnt/bin/swap_test.elf 2>/dev/null
            echo "  P1-4 swap 探针已复制到 ext2 (/bin/swap_test.elf)"
        fi
        if [ -f ${PROJECT}/user/build/memstress.elf ]; then
            cp ${PROJECT}/user/build/memstress.elf /tmp/hepu_root_mnt/bin/memstress.elf 2>/dev/null
            echo "  P1-4 自然压力探针已复制到 ext2 (/bin/memstress.elf)"
        fi
        if [ -f ${PROJECT}/user/build/s4getdents.elf ]; then
            cp ${PROJECT}/user/build/s4getdents.elf /tmp/hepu_root_mnt/bin/s4getdents.elf 2>/dev/null
            echo "  S4 用户态探针已复制到 ext2 (/bin/s4getdents.elf)"
        fi
        if [ -f ${PROJECT}/user/build/credtest.elf ]; then
            cp ${PROJECT}/user/build/credtest.elf /tmp/hepu_root_mnt/bin/credtest.elf 2>/dev/null
            echo "  SEC-04 用户态凭据探针已复制到 ext2 (/bin/credtest.elf)"
        fi
        for h0 in sec_h0_probe sec_h0_stack sec_h0_data sec_h3_textwrite; do
            if [ -f ${PROJECT}/user/build/$h0.elf ]; then
                cp ${PROJECT}/user/build/$h0.elf /tmp/hepu_root_mnt/bin/$h0.elf 2>/dev/null
                echo "  H0 安全基线探针已复制到 ext2 (/bin/$h0.elf)"
            fi
        done
        if [ -f ${PROJECT}/user/build/resident.elf ]; then
            cp ${PROJECT}/user/build/resident.elf /tmp/hepu_root_mnt/bin/resident.elf 2>/dev/null
            echo "  OPEN-06 常驻用户态探针已复制到 ext2 (/bin/resident.elf)"
        fi
        if [ -f ${PROJECT}/user/build/logd.elf ]; then
            cp ${PROJECT}/user/build/logd.elf /tmp/hepu_root_mnt/bin/logd.elf 2>/dev/null
            echo "  OPEN-05 事件日志 worker 已复制到 ext2 (/bin/logd.elf)"
        fi
        if [ -f ${PROJECT}/user/build/weatherd.elf ]; then
            cp ${PROJECT}/user/build/weatherd.elf /tmp/hepu_root_mnt/bin/weatherd.elf 2>/dev/null
            echo "  S3e-2 联网天气 worker 已复制到 ext2 (/bin/weatherd.elf)"
        fi
        if [ -f ${PROJECT}/user/build/drvupd.elf ]; then
            cp ${PROJECT}/user/build/drvupd.elf /tmp/hepu_root_mnt/bin/drvupd.elf 2>/dev/null
            echo "  P3 驱动仓库检查 worker 已复制到 ext2 (/bin/drvupd.elf)"
        fi
        # P3: 32 位用户桌面（build_v250 产物，供 32 位回归/双内核镜像）
        if [ -f ${PROJECT}/build_v250/user/udesk.elf ]; then
            mkdir -p /tmp/hepu_root_mnt/bin
            cp ${PROJECT}/build_v250/user/udesk.elf /tmp/hepu_root_mnt/bin/udesk.elf 2>/dev/null
            echo "  P3 32位用户桌面已复制到 ext2 (/bin/udesk.elf)"
        fi
        # P3: 64 位用户桌面（与 32 位 udesk32.c 同源）
        if [ -f ${PROJECT}/user/build/udesk64.elf ]; then
            mkdir -p /tmp/hepu_root_mnt/bin
            cp ${PROJECT}/user/build/udesk64.elf /tmp/hepu_root_mnt/bin/udesk64.elf 2>/dev/null
            echo "  P3 用户桌面已复制到 ext2 (/bin/udesk64.elf)"
        fi
        # K2.0: 用户态桌面 Dock 应用
        for app in shell calculator_gui hello-gui terminal_gui files_gui tasks_gui settings_gui notes_gui editor_gui about_gui systools_gui; do
            if [ -f ${PROJECT}/user/build/${app}.elf ]; then
                cp ${PROJECT}/user/build/${app}.elf /tmp/hepu_root_mnt/bin/${app}.elf 2>/dev/null
                echo "  K2 桌面应用已复制到 ext2 (/bin/${app}.elf)"
            fi
        done
        # 复制桌面配置文件
        if [ -f ${PROJECT}/rootfs/etc/hepushell/config.hsqml ]; then
            cp ${PROJECT}/rootfs/etc/hepushell/config.hsqml /tmp/hepu_root_mnt/etc/hepushell/ 2>/dev/null
        fi
        # 复制32位内核到ext2分区（为双内核启动做准备）
        if [ -f ${PROJECT}/build_v250/hepu-kernel.bin ]; then
            cp ${PROJECT}/build_v250/hepu-kernel.bin /tmp/hepu_root_mnt/boot/kernel32.bin 2>/dev/null
            echo "  32位内核已复制到ext2 (/boot/kernel32.bin)"
        fi
        # P1-7: glibc 动态链接运行时 + 动态 hello（宿主 gcc 默认产物）
        # glibc 运行时优先级：1) dynhello/ 目录（可离线）  2) 宿主系统 glibc（自动 fallback）
        DYN=$PROJECT/user/apps/dynhello
        HOST_LD=$(ldconfig -p 2>/dev/null | grep "ld-linux-x86-64\.so\.2$" | awk '{print $NF; exit}')
        HOST_LIBC=$(ldconfig -p 2>/dev/null | grep "libc\.so\.6$" | awk '{print $NF; exit}')
        LD_SRC="$DYN/ld-linux-x86-64.so.2"
        LIBC_SRC="$DYN/libc.so.6"
        [ -f "$LD_SRC" ] || LD_SRC="$HOST_LD"
        [ -f "$LIBC_SRC" ] || LIBC_SRC="$HOST_LIBC"
        if [ -f "$DYN/hello_dyn.elf" ] && [ -n "$LD_SRC" ] && [ -n "$LIBC_SRC" ]; then
            mkdir -p /tmp/hepu_root_mnt/lib64 /tmp/hepu_root_mnt/lib/x86_64-linux-gnu /tmp/hepu_root_mnt/bin
            cp "$LD_SRC"   /tmp/hepu_root_mnt/lib64/ld-linux-x86-64.so.2            2>/dev/null && echo "  ld-linux-x86-64.so.2  ($LD_SRC)"
            cp "$LIBC_SRC" /tmp/hepu_root_mnt/lib/x86_64-linux-gnu/libc.so.6       2>/dev/null && echo "  libc.so.6            ($LIBC_SRC)"
            cp "$DYN/hello_dyn.elf" /tmp/hepu_root_mnt/bin/glibchello.elf          2>/dev/null
            echo "  动态链接运行时已复制（glibc 动态 hello: /bin/glibchello.elf）"
        fi
        # M1 验收套件：pthread/dlopen/TLS/socket/proc（动态 glibc 探针）
        M1DIR=$PROJECT/user/build/linux_m1
        if [ -d "$M1DIR" ]; then
            mkdir -p /tmp/hepu_root_mnt/lib
            cp "$M1DIR/libm1probe.so" /tmp/hepu_root_mnt/lib/libm1probe.so 2>/dev/null
            for m1 in pthread_test futex_stress generic_spin smp_spin smp_spin_wait smp_spin_multi smp_spin_orphan smp_spin_sleep_cancel smp_spin_block_cancel smp_spin_tlb smp_spin_fork_ap dlopen_test tls_test sock_test proc_test fork_test hello32 raw32 fb32 sdlfb sdlfb_once inputtest sdlinput; do
                [ -f "$M1DIR/$m1.elf" ] && cp "$M1DIR/$m1.elf" /tmp/hepu_root_mnt/bin/m1_$m1.elf 2>/dev/null
            done
            # M1 32 位 Linux ABI：i386 glibc 运行时（宿主 libc6-dev:i386 提供）
            if [ -f "$I386_LD" ] && [ -f "$I386_LIBC" ]; then
                mkdir -p /tmp/hepu_root_mnt/lib/i386-linux-gnu
                cp "$I386_LD" /tmp/hepu_root_mnt/lib/ld-linux.so.2 2>/dev/null
                cp "$I386_LIBC" /tmp/hepu_root_mnt/lib/i386-linux-gnu/libc.so.6 2>/dev/null
                [ -n "$I386_SDL" ] && [ -f "$I386_SDL" ] && cp "$I386_SDL" /tmp/hepu_root_mnt/lib/i386-linux-gnu/libSDL-1.2.so.0 2>/dev/null
                for lib in libm.so.6 libdl.so.2 libpthread.so.0; do
                    [ -f "$(dirname "$I386_LIBC")/$lib" ] && cp "$(dirname "$I386_LIBC")/$lib" /tmp/hepu_root_mnt/lib/i386-linux-gnu/$lib 2>/dev/null
                done
            fi
            echo "  M1 探针已复制（pthread/dlopen/tls/sock/proc/fork）"
        fi
        sync
        umount /tmp/hepu_root_mnt 2>/dev/null
    fi
    losetup -d $LOOPDEV 2>/dev/null
    echo "[6/6] ext2根分区创建完成（LBA$EXT2_LBA+，含字体）"
else
    # loop设备不可用，用dd方式创建ext2
    echo "[6/6] loop设备不可用，使用备用方式..."
    EXT2_SIZE_MB=$SYS_MB
    # 先删除旧文件：truncate 到相同大小不会清空旧文件系统；一旦 mkfs
    # 失败，后面的 debugfs 会写进上一轮残留的 rootfs，产物不可复现。
    rm -f $TMPDIR/rootfs.ext2
    truncate -s ${EXT2_SIZE_MB}M $TMPDIR/rootfs.ext2 || {
        echo "[错误] rootfs.ext2 创建失败" >&2
        exit 1
    }
    if ! mkfs.ext2 -F -L "HEPU_ROOT" $TMPDIR/rootfs.ext2; then
        echo "[错误] mkfs.ext2 失败，中止（避免复用残留 rootfs）" >&2
        exit 1
    fi
    # 使用debugfs写入字体文件和用户态程序
    if command -v debugfs &>/dev/null; then
        echo "mkdir /fonts" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        # V0.54.13: Xcursor 光标主题
        if [ -d "$PROJECT/assets/cursors" ]; then
            echo "mkdir /usr" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            echo "mkdir /usr/share" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            echo "mkdir /usr/share/cursors" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            for xc in "$PROJECT"/assets/cursors/*.xcur; do
                [ -f "$xc" ] || continue
                echo "write $xc /usr/share/cursors/$(basename $xc)" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            done
            echo "  光标主题已写入 /usr/share/cursors ($(ls "$PROJECT"/assets/cursors/*.xcur 2>/dev/null | wc -l) 个)"
        fi
        # V0.54.13 P0: PNG 样本图
        if [ -d "$PROJECT/assets/samples" ]; then
            echo "mkdir /usr/share/samples" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            for sp in "$PROJECT"/assets/samples/*.png; do
                [ -f "$sp" ] || continue
                echo "write $sp /usr/share/samples/$(basename $sp)" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            done
            echo "  PNG 样本已写入 /usr/share/samples"
            # PNG 壁纸（S2b③b：hpdesk 0..2 三张）
            echo "mkdir /usr/share/wallpapers" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            for wp in wallpaper.png wallpaper-1.png wallpaper-2.png wallpaper-2.jpg; do
                if [ -f "$PROJECT/assets/samples/$wp" ]; then
                    echo "write $PROJECT/assets/samples/$wp /usr/share/wallpapers/$wp" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                fi
            done
            echo "  PNG/JPEG 壁纸已写入 /usr/share/wallpapers (wallpaper*.png + wallpaper-2.jpg)"
            echo "mkdir /data" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            printf '2' > "$TMPDIR/k2_wp_schema"
            echo "write $TMPDIR/k2_wp_schema /data/k2_wp_schema" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            if [ -f "$PROJECT/assets/wallpapers/hepu-default-384x216.rgba" ]; then
                echo "write $PROJECT/assets/wallpapers/hepu-default-384x216.rgba /usr/share/wallpapers/hepu-default-384x216.rgba" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "  32 位预解码壁纸已写入 /usr/share/wallpapers"
            fi
        fi
        echo "write $PROJECT/kernel/fonts/DejaVuSans.ttf /fonts/DejaVuSans.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/DejaVuSans-Subset.ttf /fonts/DejaVuSans-Subset.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/NotoSansCJK-Subset.ttf /fonts/NotoSansCJK-Subset.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/DroidSansFallback-Subset.ttf /fonts/DroidSansFallback-Subset.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/HepuUI32.ttf /fonts/HepuUI32.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/HepuCJK.ttf /fonts/HepuCJK.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/OpenMonoNerd-Regular.ttf /fonts/OpenMonoNerd-Regular.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/OpenMonoNerd-ASCII.ttf /fonts/OpenMonoNerd-ASCII.ttf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/kernel/fonts/OpenMonoNerd-OFL.txt /fonts/OpenMonoNerd-OFL.txt" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "mkdir /etc" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        echo "write $PROJECT/rootfs/etc/terminal.conf /etc/terminal.conf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        # 写入桌面配置文件
        if [ -f "$PROJECT/rootfs/etc/hepushell/config.hsqml" ]; then
            echo "mkdir /etc" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            echo "mkdir /drivers" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            if [ -f "$PROJECT/build_x86_64/testdrv_pic.o" ]; then
                echo "write $PROJECT/build_x86_64/testdrv_pic.o /drivers/testdrv.o" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            echo "mkdir /etc/hepushell" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            echo "write $PROJECT/rootfs/etc/hepushell/config.hsqml /etc/hepushell/config.hsqml" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
        fi
        # 写入用户态Hello World程序和Shell
        if [ -f "$PROJECT/user/build/hello.elf" ]; then
            echo "mkdir /mnt" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            echo "mkdir /bin" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            echo "write $PROJECT/user/build/hello.elf /bin/hello.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            if [ -f "$PROJECT/user/build/shell.elf" ]; then
                echo "write $PROJECT/user/build/shell.elf /bin/shell.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/s4getdents.elf" ]; then
                echo "write $PROJECT/user/build/s4getdents.elf /bin/s4getdents.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/credtest.elf" ]; then
                echo "write $PROJECT/user/build/credtest.elf /bin/credtest.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            for h0 in sec_h0_probe sec_h0_stack sec_h0_data sec_h3_textwrite; do
                if [ -f "$PROJECT/user/build/$h0.elf" ]; then
                    echo "write $PROJECT/user/build/$h0.elf /bin/$h0.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                fi
            done
            if [ -f "$PROJECT/user/build/resident.elf" ]; then
                echo "write $PROJECT/user/build/resident.elf /bin/resident.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/logd.elf" ]; then
                echo "write $PROJECT/user/build/logd.elf /bin/logd.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/weatherd.elf" ]; then
                echo "write $PROJECT/user/build/weatherd.elf /bin/weatherd.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/drvupd.elf" ]; then
                echo "write $PROJECT/user/build/drvupd.elf /bin/drvupd.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # P3: 32 位用户桌面（build_v250 产物，供 32 位回归/双内核镜像）
            if [ -f "$PROJECT/build_v250/user/udesk.elf" ]; then
                echo "mkdir /bin" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "write $PROJECT/build_v250/user/udesk.elf /bin/udesk.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # P3: 64 位用户桌面（与 32 位 udesk32.c 同源）
            if [ -f "$PROJECT/user/build/udesk64.elf" ]; then
                echo "mkdir /bin" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "write $PROJECT/user/build/udesk64.elf /bin/udesk64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # K2.0: 用户态桌面 Dock 应用
            for app in shell calculator_gui hello-gui terminal_gui files_gui tasks_gui settings_gui notes_gui editor_gui about_gui systools_gui; do
                if [ -f "$PROJECT/user/build/${app}.elf" ]; then
                    echo "write $PROJECT/user/build/${app}.elf /bin/${app}.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                fi
            done
            if [ -f "$PROJECT/user/build/sec_test.elf" ]; then
                echo "write $PROJECT/user/build/sec_test.elf /bin/sec_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/forktest.elf" ]; then
                echo "write $PROJECT/user/build/forktest.elf /bin/forktest.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/browser.elf" ]; then
                echo "write $PROJECT/user/build/browser.elf /bin/browser.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/scrapling.elf" ]; then
                echo "write $PROJECT/user/build/scrapling.elf /bin/scrapling.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/comptest.elf" ]; then
                echo "write $PROJECT/user/build/comptest.elf /bin/comptest.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/ps.elf" ]; then
                echo "write $PROJECT/user/build/ps.elf /bin/ps.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/pipe_test.elf" ]; then
                echo "write $PROJECT/user/build/pipe_test.elf /bin/pipe_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/dup_test.elf" ]; then
                echo "write $PROJECT/user/build/dup_test.elf /bin/dup_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/sys04b_test.elf" ]; then
                echo "write $PROJECT/user/build/sys04b_test.elf /bin/sys04b_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/swap_test.elf" ]; then
                echo "write $PROJECT/user/build/swap_test.elf /bin/swap_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/memstress.elf" ]; then
                echo "write $PROJECT/user/build/memstress.elf /bin/memstress.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/select_test.elf" ]; then
                echo "write $PROJECT/user/build/select_test.elf /bin/select_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/wait4_test.elf" ]; then
                echo "write $PROJECT/user/build/wait4_test.elf /bin/wait4_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/time_test.elf" ]; then
                echo "write $PROJECT/user/build/time_test.elf /bin/time_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/sig_test.elf" ]; then
                echo "write $PROJECT/user/build/sig_test.elf /bin/sig_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/fork_sig_test.elf" ]; then
                echo "write $PROJECT/user/build/fork_sig_test.elf /bin/fork_sig_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/clone_stress.elf" ]; then
                echo "write $PROJECT/user/build/clone_stress.elf /bin/clone_stress.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/ipc_client.elf" ]; then
                echo "write $PROJECT/user/build/ipc_client.elf /bin/ipc_client.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/socket_test64.elf" ]; then
                echo "write $PROJECT/user/build/socket_test64.elf /bin/socket_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/netpoll_test64.elf" ]; then
                echo "write $PROJECT/user/build/netpoll_test64.elf /bin/netpoll_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/sockopt_test64.elf" ]; then
                echo "write $PROJECT/user/build/sockopt_test64.elf /bin/sockopt_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/nbconn_test64.elf" ]; then
                echo "write $PROJECT/user/build/nbconn_test64.elf /bin/nbconn_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/tcp_robust_test64.elf" ]; then
                echo "write $PROJECT/user/build/tcp_robust_test64.elf /bin/tcp_robust_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/errno_test64.elf" ]; then
                echo "write $PROJECT/user/build/errno_test64.elf /bin/errno_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/vfs_test64.elf" ]; then
                echo "write $PROJECT/user/build/vfs_test64.elf /bin/vfs_test64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/user/build/p15_mount_test.elf" ]; then
                echo "write $PROJECT/user/build/p15_mount_test.elf /bin/p15_mount_test.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # V0.33: Linux 兼容层 PIE 测试程序（宿主 gcc -static-pie 产物）
            if [ -f "$PROJECT/user/apps/linux_pie_demo/linux_pie_demo.elf" ]; then
                echo "write $PROJECT/user/apps/linux_pie_demo/linux_pie_demo.elf /bin/linux_pie_demo.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # V0.33: freestanding static-PIE 探针（无 libc，只用 write/exit）
            if [ -f "$PROJECT/user/apps/pie_probe/pie_probe.elf" ]; then
                echo "write $PROJECT/user/apps/pie_probe/pie_probe.elf /bin/pie_probe.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # V0.33 SEC-12: 历史测试程序 —— 源码已补齐（user/apps/legacy/），
            # 产物在 user/build/legacy/，这里统一写入，取代当年「无源码的历史二进制」。
            # crash_jump.elf 是**故意**跳坏地址的异常测试（SEC-07 覆盖）。
            if [ -d "$PROJECT/user/build/legacy" ]; then
                for f in hello_static hello_linux hello2 hello3 hello4 hello_c2 \
                         crash_jump glibc_test hello_libc dynhello dynhello2; do
                    if [ -f "$PROJECT/user/build/legacy/$f.elf" ]; then
                        echo "write $PROJECT/user/build/legacy/$f.elf /bin/$f.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                    fi
                done
                echo "mkdir /lib" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                for f in libtest libtest2; do
                    if [ -f "$PROJECT/user/build/legacy/$f.so" ]; then
                        echo "write $PROJECT/user/build/legacy/$f.so /lib/$f.so" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                    fi
                done
            fi
            # P1-7: glibc 动态链接运行时 + 动态 hello（debugfs fallback 路径）
            DYN="$PROJECT/user/apps/dynhello"
            HOST_LD=$(ldconfig -p 2>/dev/null | grep "ld-linux-x86-64\.so\.2$" | awk '{print $NF; exit}')
            HOST_LIBC=$(ldconfig -p 2>/dev/null | grep "libc\.so\.6$" | awk '{print $NF; exit}')
            LD_SRC="$DYN/ld-linux-x86-64.so.2"
            LIBC_SRC="$DYN/libc.so.6"
            [ -f "$LD_SRC" ] || LD_SRC="$HOST_LD"
            [ -f "$LIBC_SRC" ] || LIBC_SRC="$HOST_LIBC"
            if [ -f "$DYN/hello_dyn.elf" ] && [ -n "$LD_SRC" ] && [ -n "$LIBC_SRC" ]; then
                echo "mkdir /lib64" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "mkdir /lib/x86_64-linux-gnu" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "write $LD_SRC /lib64/ld-linux-x86-64.so.2"            | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "write $LIBC_SRC /lib/x86_64-linux-gnu/libc.so.6"     | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "write $DYN/hello_dyn.elf /bin/glibchello.elf"        | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                echo "  动态链接运行时已写入 ext2（glibc 动态 hello: /bin/glibchello.elf）"
            fi
            # M1 验收套件（debugfs fallback）
            M1DIR="$PROJECT/user/build/linux_m1"
            if [ -d "$M1DIR" ]; then
                echo "write $M1DIR/libm1probe.so /lib/libm1probe.so" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                for m1 in pthread_test futex_stress generic_spin smp_spin smp_spin_wait smp_spin_multi smp_spin_orphan smp_spin_sleep_cancel smp_spin_block_cancel smp_spin_tlb smp_spin_fork_ap dlopen_test tls_test sock_test proc_test fork_test hello32 raw32 fb32 sdlfb sdlfb_once inputtest sdlinput; do
                    [ -f "$M1DIR/$m1.elf" ] && echo "write $M1DIR/$m1.elf /bin/m1_$m1.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                done
                if [ -f "$I386_LD" ] && [ -f "$I386_LIBC" ]; then
                    debugfs -w $TMPDIR/rootfs.ext2 -R "mkdir /lib/i386-linux-gnu" 2>/dev/null
                    echo "write $I386_LD /lib/ld-linux.so.2" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                    echo "write $I386_LIBC /lib/i386-linux-gnu/libc.so.6" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                    [ -n "$I386_SDL" ] && [ -f "$I386_SDL" ] && echo "write $I386_SDL /lib/i386-linux-gnu/libSDL-1.2.so.0" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                    for lib in libm.so.6 libdl.so.2 libpthread.so.0; do
                        [ -f "$(dirname "$I386_LIBC")/$lib" ] && echo "write $(dirname "$I386_LIBC")/$lib /lib/i386-linux-gnu/$lib" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                    done
                fi
                echo "  M1 探针已写入 ext2（pthread/dlopen/tls/sock/proc/fork）"
            fi
            # V0.13.43: 兼容层测试程序写入 /bin/ (ELF32/PE/Mach-O, 供 run 命令加载)
            for f in linuxhello.elf winhello.exe winargs.exe macho_demo; do
                if [ -f "$PROJECT/build_x86_64/$f" ]; then
                    echo "write $PROJECT/build_x86_64/$f /bin/$f" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
                fi
            done
            # V0.13.46: 进程管理测试程序（死循环，验证随时中断/未响应结束）
            if [ -f "$PROJECT/build_x86_64/loop64.elf" ]; then
                echo "write $PROJECT/build_x86_64/loop64.elf /bin/loop64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            if [ -f "$PROJECT/build_x86_64/mbrtool.elf" ]; then
                echo "write $PROJECT/build_x86_64/mbrtool.elf /bin/mbrtool.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # OPEN-04: install64 是用户态程序，产物在 user/build；旧路径
            # build_x86_64 只在历史 hybrid 构建里出现过，双盘门禁镜像优先取 user/build。
            INSTALL64="$PROJECT/user/build/install64.elf"
            [ -f "$INSTALL64" ] || INSTALL64="$PROJECT/build_x86_64/install64.elf"
            if [ -f "$INSTALL64" ]; then
                echo "write $INSTALL64 /bin/install64.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null
            fi
            # G0/I1: 预置 xash 会话脚本、hug/hepkg 与安装规范目录（debugfs fallback）
            for d in /usr /usr/bin /usr/src /usr/src/hug /data /data/apps /data/Packages /cfg /tmp; do
                echo "mkdir $d" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
            done
            if [ -f "$XASH_SESSION_SH" ]; then
                echo "write $XASH_SESSION_SH /usr/bin/xash-session.sh" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "set_inode_field /usr/bin/xash-session.sh mode 0100755" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
            fi
            echo "set_inode_field /tmp mode 041777" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
            if [ -f "$HEPKG_BIN" ]; then
                echo "write $HEPKG_BIN /usr/bin/hug" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "write $HEPKG_BIN /usr/bin/hepkg" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "set_inode_field /usr/bin/hug mode 0100755" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "set_inode_field /usr/bin/hepkg mode 0100755" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "  hepkg/hug 已写入 ext2 (/usr/bin/hepkg)"
            else
                echo "  [WARN] 未找到 hepkg 二进制（运行 tools/build_hepkg.sh 生成 build_x86_64/hug）"
            fi
            if [ -f "$RM_BIN" ]; then
                echo "write $RM_BIN /usr/bin/hepu-rm" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "set_inode_field /usr/bin/hepu-rm mode 0100755" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "  hepu-rm 已写入 ext2 (/usr/bin/hepu-rm)"
            else
                echo "  [WARN] 未找到 hepu-rm 二进制（运行 tools/build_rm.sh 生成 build_x86_64/hepu-rm）"
            fi
            if [ -f "$RUNAPP_BIN" ]; then
                echo "write $RUNAPP_BIN /bin/hepu-runapp.elf" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "set_inode_field /bin/hepu-runapp.elf mode 0100755" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
                echo "  hepu-runapp 已写入 ext2 (/bin/hepu-runapp.elf)"
            else
                echo "  [WARN] 未找到 hepu-runapp 二进制（运行 tools/build_runapp.sh）"
            fi
            echo "write $PROJECT/tools/hug/hug.c /usr/src/hug/hug.c" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
            echo "write $PROJECT/tools/hug/hug3_impl.inc /usr/src/hug/hug3_impl.inc" | debugfs -w $TMPDIR/rootfs.ext2 2>/dev/null || true
            echo "[6/6] Font + user apps written via debugfs"
        else
            echo "[6/6] Font written via debugfs (user apps not built)"
        fi
        verify_ext2_root "$TMPDIR/rootfs.ext2" || {
            echo "[错误] 生成的 rootfs 根目录不完整，拒绝写入镜像" >&2
            exit 1
        }
    fi
    # 不再用 conv=sparse：目标镜像是新 truncate 的，但 sparse 写入在
    # 中途失败时只会留下部分数据，且 dd 的 stderr 还被丢弃。这里完整写入
    # 并检查返回码，写后再从镜像里抽出分区复核一次根目录。
    if ! dd if=$TMPDIR/rootfs.ext2 of=$IMG bs=512 seek=$EXT2_LBA conv=notrunc; then
        echo "[错误] rootfs 写入镜像失败" >&2
        exit 1
    fi
    rm -f "$TMPDIR/rootfs.verify.ext2"
    dd if=$IMG of=$TMPDIR/rootfs.verify.ext2 bs=512 skip=$EXT2_LBA count=$SYS_SECTORS status=none 2>/dev/null
    if ! verify_ext2_root "$TMPDIR/rootfs.verify.ext2"; then
        echo "[错误] 镜像内 ext2 根目录不完整（LBA$EXT2_LBA）" >&2
        exit 1
    fi
    rm -f "$TMPDIR/rootfs.verify.ext2"
    echo "[6/6] ext2根分区创建完成（备用方式，LBA$EXT2_LBA）"
fi

echo ""
echo "=== 双内核镜像创建完成 ==="
echo "镜像: $IMG"
echo "大小: $(ls -lh $IMG | awk '{print $5}')"
echo "布局:"
echo "  MBR:        LBA0 (512字节)"
echo "  Stage2:     LBA34-97 (32KB)"
echo "  64位内核:   LBA$KERNEL64_LBA+ (最多1.375MB，44×32KB)"
echo "  32位内核:   LBA$KERNEL32_LBA+ (4.1MB)"
echo "  ext2根分区: LBA$EXT2_LBA+ (剩余空间)"
echo ""

# 显示分区表
fdisk -l $IMG 2>/dev/null | tail -10
