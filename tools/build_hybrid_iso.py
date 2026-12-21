#!/usr/bin/env python3
"""
HepuOS CD-ROM ISO 构建器（历史文件名保留为 build_hybrid_iso.py）
生成 ISO 9660 + El Torito 可引导镜像，在固定 2048B LBA 位置写入 64/32 位内核。
注意：本脚本当前只实现 CD-ROM(El Torito) 路径，不写 MBR，不能作为硬盘镜像启动；
硬盘镜像请用 tools/make_single_img64.sh 或 tools/make_hybrid_img.sh。
"""
import os
import struct
import subprocess
import sys

try:
    import pycdlib
except ImportError:
    sys.stderr.write("[HYBRID-ISO] 缺少 Python 依赖 pycdlib（pip install pycdlib）。\n")
    sys.exit(2)

# P3-11: 原来是另一个会话副本的绝对路径(38448056008342018), 换机器/换会话后
# 必然失效。改为从脚本自身位置推导: tools/<this>.py 的上一级就是仓库根。
import os as _os
PROJECT = _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__)))
sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
from stage2_builder import ensure_stage2
OUTPUT = "/tmp/hepu64.iso"
TMP_ISO = "/tmp/hepu64_tmp.iso"

# 布局常量：来自 tools/boot_layout.env，禁止与 Stage2 各自漂移
def _load_layout():
    out = {}
    with open(os.path.join(PROJECT, "tools", "boot_layout.env"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                k, v = line.split("=", 1)
                out[k.strip()] = int(v.strip(), 0)
    return out

_LAYOUT = _load_layout()
STAGE2_LBA = _LAYOUT["STAGE2_LBA"]
KERNEL64_LBA = _LAYOUT["ISO_KERNEL64_LBA"]
KERNEL32_LBA = _LAYOUT["ISO_KERNEL32_LBA"]
KERNEL64_MAX_BYTES = _LAYOUT["KERNEL64_MAX_BYTES"]
KERNEL64_BLOCK_BYTES = _LAYOUT["KERNEL64_BLOCK_BYTES"]

def main():
    print("[1/4] 创建ISO文件系统...")
    iso = pycdlib.PyCdlib()
    iso.new(interchange_level=3,
            joliet=True,
            rock_ridge='1.09',
            vol_ident='HEPUOS_BOOT',
            pub_ident_str='HepuOS',
            preparer_ident_str='HepuOS Build System')

    # 添加引导文件（stage2）- El Torito加载到0x8000；缺产物时先由
    # ensure_stage2 调 make 构建，工具缺失/汇编失败/超预留扇区明确报错非零退出。
    print("[2/4] 添加引导文件...")
    stage2_path, stage2_size = ensure_stage2(PROJECT)
    iso.add_fp(open(stage2_path, 'rb'), stage2_size,
               '/STAGE2.SYS;1',
               rr_name='stage2.sys',
               joliet_path='/stage2.sys')

    # 添加内核文件
    kernel64_path = f"{PROJECT}/build_x86_64/hepu-kernel64.bin"
    if os.path.exists(kernel64_path):
        kernel64_size = os.path.getsize(kernel64_path)
        if kernel64_size > KERNEL64_MAX_BYTES:
            sys.stderr.write("[HYBRID-ISO] 64 位内核 %d > %d 字节，拒绝生成会被截断的 ISO\n" %
                             (kernel64_size, KERNEL64_MAX_BYTES))
            sys.exit(1)
        check = subprocess.run([sys.executable, os.path.join(PROJECT, "tools", "check_boot_layout.py"),
                                "--kernel", kernel64_path])
        if check.returncode != 0:
            sys.exit(1)
        iso.add_fp(open(kernel64_path, 'rb'), kernel64_size,
                   '/KERNEL64.BIN;1',
                   rr_name='kernel64.bin',
                   joliet_path='/kernel64.bin')

    kernel32_path = f"{PROJECT}/build_v250/hepu-kernel.bin"
    if os.path.exists(kernel32_path):
        kernel32_size = os.path.getsize(kernel32_path)
        iso.add_fp(open(kernel32_path, 'rb'), kernel32_size,
                   '/KERNEL32.BIN;1',
                   rr_name='kernel32.bin',
                   joliet_path='/kernel32.bin')

    # El Torito引导记录（无模拟模式，加载到0x8000）。
    # boot_load_size 的单位是 512 字节虚拟扇区；stage2 是 32KB，必须传 64，
    # 旧值 32 只加载前 16KB，CD 启动会在 Stage2 中段跳飞/卡死。
    stage2_load_sectors = (stage2_size + 511) // 512
    iso.add_eltorito('/STAGE2.SYS;1',
                     media_name='noemul',
                     boot_load_seg=0x0800,
                     boot_load_size=stage2_load_sectors,
                     platform_id=0)

    # 写入临时ISO
    iso.write(TMP_ISO)
    iso.close()
    print(f"  临时ISO: {os.path.getsize(TMP_ISO)} 字节")

    # 只写入内核到固定LBA位置（stage2保持El Torito原始位置，避免破坏ISO结构）
    # CD-ROM引导时，El Torito加载stage2文件，stage2从 ISO_KERNEL64_LBA 读取内核
    print("[3/4] 写入内核到固定LBA位置...")

    with open(TMP_ISO, 'r+b') as f:
        # CD-ROM 逻辑扇区 2048B；Stage2 的 CD 路径按 2048B LBA 读取内核，
        # 因此固定写入偏移必须是 ISO_KERNEL64_LBA * 2048（不是 512）。
        if os.path.exists(kernel64_path):
            f.seek(KERNEL64_LBA * 2048)
            with open(kernel64_path, 'rb') as k_f:
                f.write(k_f.read())
            print(f"  64位内核写入完成（LBA {KERNEL64_LBA}，{kernel64_size}字节）")

        # 写入32位内核（ISO_KERNEL32_LBA）
        if os.path.exists(kernel32_path):
            f.seek(KERNEL32_LBA * 2048)
            with open(kernel32_path, 'rb') as k_f:
                f.write(k_f.read())
            print(f"  32位内核写入完成（LBA {KERNEL32_LBA}，{kernel32_size}字节）")

    # 重命名为最终ISO
    os.rename(TMP_ISO, OUTPUT)

    iso_size = os.path.getsize(OUTPUT)
    print(f"\n[4/4] 混合ISO创建完成: {OUTPUT}")
    print(f"  大小: {iso_size} 字节 ({iso_size/1024/1024:.1f} MB)")
    print(f"  格式: ISO 9660 + El Torito（仅 CD-ROM 引导；不含 MBR 硬盘引导）")
    print(f"  布局: stage2(El Torito), kernel64@2048B-LBA{KERNEL64_LBA}, kernel32@2048B-LBA{KERNEL32_LBA}")

if __name__ == '__main__':
    main()
