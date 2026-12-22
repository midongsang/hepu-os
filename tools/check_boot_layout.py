#!/usr/bin/env python3
"""校验 64 位引导布局单一真源、Stage2 硬编码常量和内核体积/魔数。

用法：
  python3 tools/check_boot_layout.py [--kernel build_x86_64/hepu-kernel64.bin]
退出码非 0 表示布局不一致或内核将/已经越过 44×32KB 加载上限。
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENV_PATH = os.path.join(ROOT, "tools", "boot_layout.env")
STAGE2_SRC = os.path.join(ROOT, "tools", "hepboot", "x86_64", "stage2_64.S")


def load_layout():
    out = {}
    with open(ENV_PATH, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            out[k.strip()] = int(v.strip(), 0)
    return out


def require(cond, msg):
    if not cond:
        print("[BOOT-LAYOUT] FAIL: " + msg, file=sys.stderr)
        sys.exit(1)


def check_stage2(env):
    src = open(STAGE2_SRC, encoding="utf-8").read()
    # 64 位硬盘/CD 起始 LBA、每块扇区、总块数
    require("movl $%d, %%ebx" % env["KERNEL64_LBA"] in src,
            "Stage2 64 位 HDD 起始 LBA != %d" % env["KERNEL64_LBA"])
    require("movl $%d, %%ebx" % env["ISO_KERNEL64_LBA"] in src,
            "Stage2 64 位 CD 起始 LBA != %d" % env["ISO_KERNEL64_LBA"])
    require("movl $%d, %%edx" % env["KERNEL64_LOAD_BLOCKS"] in src,
            "Stage2 64 位加载块数 != %d" % env["KERNEL64_LOAD_BLOCKS"])
    require("movl $%d, %%ecx" % env["KERNEL64_HDD_SECTORS_PER_BLOCK"] in src,
            "Stage2 64 位 HDD 每块扇区 != %d" % env["KERNEL64_HDD_SECTORS_PER_BLOCK"])
    require("movl $%d, %%ecx" % env["KERNEL64_CD_SECTORS_PER_BLOCK"] in src,
            "Stage2 64 位 CD 每块扇区 != %d" % env["KERNEL64_CD_SECTORS_PER_BLOCK"])
    # 32 位内核 HDD/CD 起始 LBA
    require("movl $%d, %%ebx" % env["KERNEL32_LBA"] in src,
            "Stage2 32 位 HDD 起始 LBA != %d" % env["KERNEL32_LBA"])
    require("movl $%d, %%ebx" % env["ISO_KERNEL32_LBA"] in src,
            "Stage2 32 位 CD 起始 LBA != %d" % env["ISO_KERNEL32_LBA"])
    # 64 位加载区不得压到 32 位内核
    k64_end = env["KERNEL64_LBA"] + env["KERNEL64_MAX_BYTES"] // 512
    require(k64_end <= env["KERNEL32_LBA"],
            "64 位加载区结束 LBA %d 越过 32 位内核 LBA %d" % (k64_end, env["KERNEL32_LBA"]))
    # 日志化石：32 位内核加载提示不能再写死 "LBA 500"
    require("Loading 32-bit kernel from LBA 500" not in src,
            "Stage2 32 位加载日志仍写死 LBA 500")
    # 首块魔数校验必须存在
    require("cmpl $0x2badb002, 1(%esi)" in src and "cmpb $0xbf, (%esi)" in src,
            "Stage2 缺少 64 位内核首块魔数校验")
    # Stage2 4 级页表必须固定在声明的物理区，且 pmm64_init 必须保留同一区间，
    # 否则内核 BSS 增长后 pmm 分配会覆盖正在使用的 stage2 页表并触发复位。
    pt_base = env["STAGE2_PT_BASE"]
    pt_bytes = env["STAGE2_PT_BYTES"]
    require(".equ PT_BASE, 0x%X" % pt_base in src or
            ".equ PT_BASE, 0x%x" % pt_base in src,
            "Stage2 PT_BASE 与 boot_layout.env 不一致")
    pmm_src = open(os.path.join(ROOT, "kernel", "arch", "x86_64", "pmm64.c"),
                   encoding="utf-8").read()
    require("stage2_pt_start = 0x%XULL" % pt_base in pmm_src and
            "stage2_pt_end = stage2_pt_start + 0x%XULL" % pt_bytes in pmm_src,
            "pmm64_init 未保留 Stage2 页表物理区 0x%X..0x%X" %
            (pt_base, pt_base + pt_bytes))
    # 打包脚本必须 source 单一真源，且不能再出现旧 hybrid 错误 LBA 2000
    for rel in ("tools/make_single_img64.sh", "tools/make_hybrid_img.sh"):
        txt = open(os.path.join(ROOT, rel), encoding="utf-8").read()
        require("tools/boot_layout.env" in txt, "%s 未 source boot_layout.env" % rel)
    hybrid = open(os.path.join(ROOT, "tools", "make_hybrid_img.sh"), encoding="utf-8").read()
    require(not re.search(r"^KERNEL64_LBA=2000\b", hybrid, re.M), "make_hybrid_img.sh 仍有 KERNEL64_LBA=2000")
    iso = open(os.path.join(ROOT, "tools", "build_hybrid_iso.py"), encoding="utf-8").read()
    require("ISO_KERNEL64_LBA" in iso and "ISO_KERNEL32_LBA" in iso,
            "build_hybrid_iso.py 未使用 ISO_KERNEL*_LBA")
    require("boot_load_size=32," not in iso and "stage2_load_sectors" in iso,
            "build_hybrid_iso.py El Torito boot_load_size 未按 stage2 实际大小计算")
    # hybrid 镜像的 ESP/ext2 不能覆盖固定 LBA 内核区（2MiB 起始的旧值会覆盖内核尾部）
    esp = re.search(r"^ESP_START_MB=(\d+)", hybrid, re.M)
    esp_sz = re.search(r"^ESP_SIZE_MB=(\d+)", hybrid, re.M)
    ext2 = re.search(r"^EXT2_START_MB=(\d+)", hybrid, re.M)
    require(esp and esp_sz and ext2, "make_hybrid_img.sh 缺少 ESP/EXT2 布局常量")
    esp_lba = int(esp.group(1)) * 2048
    require(esp_lba > env["KERNEL32_LBA"],
            "make_hybrid_img.sh ESP 起始 LBA%d 覆盖内核区(KERNEL32_LBA=%d)" % (esp_lba, env["KERNEL32_LBA"]))
    k32 = os.path.join(ROOT, "build_v250", "hepu-kernel.bin")
    if os.path.exists(k32):
        k32_end = env["KERNEL32_LBA"] + (os.path.getsize(k32) + 511) // 512
        require(k32_end <= esp_lba,
                "hybrid ESP 起始 LBA%d 覆盖 32 位内核尾部 LBA%d" % (esp_lba, k32_end))
    require(int(esp.group(1)) + int(esp_sz.group(1)) <= int(ext2.group(1)),
            "make_hybrid_img.sh ESP 与 ext2 分区重叠")


def check_kernel(path, env):
    require(os.path.exists(path), "内核不存在: " + path)
    size = os.path.getsize(path)
    limit = env["KERNEL64_MAX_BYTES"]
    require(size <= limit, "64 位内核 %d 字节 > 加载上限 %d 字节（余量 %d）" % (size, limit, limit - size))
    with open(path, "rb") as f:
        head = f.read(16)
    need = 5
    require(len(head) >= need, "内核文件过短，无法校验入口魔数")
    magic = int.from_bytes(head[env["KERNEL64_MAGIC_OFFSET"]:env["KERNEL64_MAGIC_OFFSET"] + 4], "little")
    require(magic == env["KERNEL64_MAGIC_HEX"],
            "内核入口魔数 0x%08x != 0x%08x" % (magic, env["KERNEL64_MAGIC_HEX"]))
    require(head[0] == env["KERNEL64_FIRST_BYTE_HEX"],
            "内核入口首字节 0x%02x != 0x%02x" % (head[0], env["KERNEL64_FIRST_BYTE_HEX"]))
    print("[BOOT-LAYOUT] OK: kernel=%d/%d bytes (%.2f%%), margin=%d" %
          (size, limit, size * 100.0 / limit, limit - size))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", default=None)
    args = ap.parse_args()
    env = load_layout()
    check_stage2(env)
    if args.kernel:
        check_kernel(args.kernel, env)
    else:
        print("[BOOT-LAYOUT] OK: constants consistent")


if __name__ == "__main__":
    main()
