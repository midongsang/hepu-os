#!/usr/bin/env python3
"""install_osmesa_img.py —— 把 OSMesa 运行库与探针装进测试镜像

用法：python3 tools/install_osmesa_img.py [ELF] [镜像] [part.img]

做的事：
  1) 把 $HEPU_OSMESA_LIB 里的 .so 写进 ext2 切片 /lib/i386-linux-gnu/
  2) 把探针 ELF 写成 /bin/m1_sdlinput.elf（autorun 钩子固定路径）
  3) 把 ext2 切片整块回写进镜像（偏移 13000*512）

注意：debugfs 不接受"目录不存在"，所以先 mkdir。
"""
import os
import subprocess
import sys

ROOT = os.path.expanduser("~/hepu-cache")
ELF = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "gltri.elf")
IMG = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "m1f1.img")
PART = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, "part.img")
OSMESA = os.environ.get("HEPU_OSMESA_LIB", os.path.join(ROOT, "osmesa"))

LIBS = [
    "usr/lib/i386-linux-gnu/libOSMesa.so.8",
    "usr/lib/i386-linux-gnu/libOSMesa.so.8.0.0",
    "usr/lib/i386-linux-gnu/libglapi.so.0",
    "usr/lib/i386-linux-gnu/libglapi.so.0.0.0",
    "usr/lib/i386-linux-gnu/libstdc++.so.6",
    "usr/lib/i386-linux-gnu/libstdc++.so.6.0.28",
    "lib/i386-linux-gnu/libgcc_s.so.1",
]


def dbg(*args: str) -> None:
    subprocess.run(["debugfs", "-w", "-R", " ".join(args), PART],
                   check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def put(src: str, dst: str) -> None:
    dbg("rm", dst)
    r = subprocess.run(["debugfs", "-w", "-R", f"write {src} {dst}", PART],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print(f"[install] 写失败 {dst}: {r.stderr.strip()}")
    else:
        print(f"[install] {dst}")


def main() -> None:
    dbg("mkdir", "/lib/i386-linux-gnu")
    dbg("mkdir", "/usr")
    dbg("mkdir", "/usr/lib")
    dbg("mkdir", "/usr/lib/i386-linux-gnu")

    for rel in LIBS:
        src = os.path.join(OSMESA, rel)
        if not os.path.exists(src):
            print(f"[install] 跳过（缺）{rel}")
            continue
        if rel.startswith("usr/lib"):
            dst = "/usr/lib/i386-linux-gnu/" + os.path.basename(rel)
        else:
            dst = "/lib/i386-linux-gnu/" + os.path.basename(rel)
        put(src, dst)

    put(ELF, "/bin/m1_sdlinput.elf")

    off = 13000 * 512
    part = open(PART, "rb").read()
    with open(IMG, "r+b") as f:
        f.seek(off)
        f.write(part)
    print(f"[install] 已写回 {IMG} @ {off}")


if __name__ == "__main__":
    main()