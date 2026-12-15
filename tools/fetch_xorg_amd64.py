#!/usr/bin/env python3
"""fetch_xorg_i386.py —— 取 amd64 版真 Xorg（Debian bookworm）+ 依赖，解包到目录

为什么是 bookworm 的 Xorg 21.1：我们的 i386 运行时 glibc 就是 bookworm 的 2.35，
版本对得上；jessie/bullseye 的索引在 archive.debian.org 上拉取极慢。
bookworm 的 Xorg 21.1 依赖链仍然只有 libxfont2/libpixman/libdrm/... 这些常规库，
不像现代 Mesa 那样拖 LLVM。

用法：
    python3 tools/fetch_xorg_i386.py --dest ~/hepu-cache/xorg64amd64
解包结果直接按 Debian 的目录结构铺开（/usr/bin/Xorg、/usr/lib/xorg/modules/...）。
"""
import argparse
import lzma
import os
import subprocess
import sys
import urllib.request

BASE = "http://deb.debian.org/debian"
DIST = "bookworm"
CACHE = os.path.expanduser("~/hepu-cache/pkgs")

ROOTS = [
    "xserver-xorg-core",
    "xserver-xorg-video-fbdev",
    "xserver-xorg-input-evdev",
    "xkb-data",
    "xfonts-base",
]

# 镜像里已经有这些（我们的 i386 运行时根），不能再被 Debian 的版本覆盖，
# 否则 ld-linux/libc 会和内核的 IA32 加载路径打架。
SKIP = {
    # 只有 glibc 家族和 dpkg/debconf 这类安装器组件不能动：前者会和我们的
    # IA32 加载路径打架，后者根本不需要（我们不是 apt 安装）。
    # 其它一律装 —— 少装一个 libselinux 就够 Xorg 直接起不来。
    "libc6", "libc-bin", "libcrypt1", "libstdc++6", "libgcc-s1",
    "debconf", "dpkg", "base-files", "libdebconfclient0", "ncurses-base",
}

def fetch(url, path):
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    print("[xorg] GET", url, flush=True)
    with urllib.request.urlopen(url, timeout=120) as r, open(path, "wb") as f:
        f.write(r.read())

def load_packages():
    idx = os.path.join(CACHE, "Packages_amd64.xz")
    fetch(f"{BASE}/dists/{DIST}/main/binary-amd64/Packages.xz", idx)
    text = lzma.open(idx, "rt", encoding="utf-8", errors="replace").read()
    pkgs, provides = {}, {}
    cur = {}
    for line in text.splitlines():
        if not line.strip():
            if cur.get("Package"):
                pkgs[cur["Package"]] = cur
                for p in cur.get("Provides", "").split(","):
                    p = p.strip().split("(")[0].strip()
                    if p:
                        provides.setdefault(p, cur["Package"])
            cur = {}
            continue
        if line[0] in " \t":
            continue
        if ":" in line:
            k, v = line.split(":", 1)
            cur[k.strip()] = v.strip()
    return pkgs, provides

def deps_of(entry):
    out = []
    for chunk in (entry.get("Pre-Depends", "") + "," + entry.get("Depends", "")).split(","):
        chunk = chunk.strip()
        if not chunk:
            continue
        first = chunk.split("|")[0].strip()
        name = first.split("(")[0].split("[")[0].split("<")[0].strip()
        if name:
            out.append(name)
    return out

def resolve(pkgs, provides, roots):
    todo, seen, picked = list(roots), set(), {}
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        if name in SKIP:
            continue
        real = name if name in pkgs else provides.get(name)
        if not real or real not in pkgs:
            print("[xorg] 缺包（跳过）:", name, flush=True)
            continue
        entry = pkgs[real]
        picked[real] = entry
        todo.extend(deps_of(entry))
    return picked

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dest", default=os.path.expanduser("~/hepu-cache/xorg64amd64"))
    args = ap.parse_args()
    pkgs, provides = load_packages()
    picked = resolve(pkgs, provides, ROOTS)
    print("[xorg] 需要 %d 个包" % len(picked))
    total = 0
    for name, e in sorted(picked.items()):
        fn = e["Filename"]
        deb = os.path.join(CACHE, "debs", os.path.basename(fn))
        fetch(f"{BASE}/{fn}", deb)
        total += os.path.getsize(deb)
        subprocess.run(["dpkg-deb", "-x", deb, args.dest], check=True)
    print("[xorg] 解包完成：%s（%d 个 .deb，%.1f MB 压缩）" % (args.dest, len(picked), total / 1e6))
    for p in ("usr/bin/Xorg", "usr/lib/xorg/modules/drivers/fbdev_drv.so",
              "usr/lib/xorg/modules/input/evdev_drv.so"):
        print("  ", p, "OK" if os.path.exists(os.path.join(args.dest, p)) else "MISSING")

if __name__ == "__main__":
    sys.exit(main())
