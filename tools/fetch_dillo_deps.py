#!/usr/bin/env python3
"""fetch_dillo_deps.py —— 取 Dillo/FLTK 需要的 amd64 运行时依赖并铺入 rootfs

目标：
- 只从 Debian bookworm 取 libxft2 / libfontconfig1 / libjpeg62-turbo 依赖闭包
- 不覆盖 glibc / libstdc++ / dpkg 等基础组件（HepuOS 运行时用固定版本）
- 生成最小 fontconfig 配置，扫描 /usr/share/fonts 与 /fonts
- 安装 curl.se CA bundle 到 /etc/ssl/certs/ca-certificates.crt

用法：
    python3 tools/fetch_dillo_deps.py --root ~/hepu-cache/rootsrc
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

ROOTS = ["libxft2", "libfontconfig1", "libjpeg62-turbo"]

# 基础运行时由 HepuOS rootfs 自己管理，不做覆盖；fontconfig-config 用最小自写配置替代。
SKIP = {
    "libc6", "libc-bin", "libcrypt1", "libstdc++6", "libgcc-s1",
    "debconf", "dpkg", "base-files", "libdebconfclient0", "ncurses-base",
    "fontconfig-config", "ucf",
}

FONTS_CONF = """<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>/usr/share/fonts</dir>
  <dir>/fonts</dir>
  <cachedir>/var/cache/fontconfig</cachedir>
</fontconfig>
"""


def fetch(url, path, timeout=120):
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    print("[dillo-deps] GET", url, flush=True)
    req = urllib.request.Request(url, headers={"User-Agent": "hepu-dillo-deps/1"})
    with urllib.request.urlopen(req, timeout=timeout) as r, open(path, "wb") as f:
        f.write(r.read())


def load_packages():
    idx = os.path.join(CACHE, "Packages_amd64.xz")
    fetch(f"{BASE}/dists/{DIST}/main/binary-amd64/Packages.xz", idx)
    text = lzma.open(idx, "rt", encoding="utf-8", errors="replace").read()
    pkgs, provides, cur = {}, {}, {}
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
            print("[dillo-deps] 缺包（跳过）:", name, flush=True)
            continue
        entry = pkgs[real]
        picked[real] = entry
        todo.extend(deps_of(entry))
    return picked


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.expanduser("~/hepu-cache/rootsrc"))
    args = ap.parse_args()
    root = os.path.abspath(args.root)
    pkgs, provides = load_packages()
    picked = resolve(pkgs, provides, ROOTS)
    print("[dillo-deps] 需要 %d 个包" % len(picked))
    total = 0
    for name, e in sorted(picked.items()):
        fn = e["Filename"]
        deb = os.path.join(CACHE, "debs", os.path.basename(fn))
        fetch(f"{BASE}/{fn}", deb)
        total += os.path.getsize(deb)
        subprocess.run(["dpkg-deb", "-x", deb, root], check=True)

    os.makedirs(os.path.join(root, "etc/fonts"), exist_ok=True)
    with open(os.path.join(root, "etc/fonts/fonts.conf"), "w", encoding="utf-8") as f:
        f.write(FONTS_CONF)
    os.makedirs(os.path.join(root, "var/cache/fontconfig"), exist_ok=True)

    ca = os.path.join(root, "etc/ssl/certs/ca-certificates.crt")
    fetch("https://curl.se/ca/cacert.pem", os.path.join(CACHE, "cacert.pem"), timeout=60)
    os.makedirs(os.path.dirname(ca), exist_ok=True)
    with open(os.path.join(CACHE, "cacert.pem"), "rb") as src, open(ca, "wb") as dst:
        dst.write(src.read())

    print("[dillo-deps] 解包完成：%s（%d 个 .deb，%.1f MB 压缩）" % (root, len(picked), total / 1e6))
    for p in ("lib/x86_64-linux-gnu/libXft.so.2", "lib/x86_64-linux-gnu/libfontconfig.so.1",
              "lib/x86_64-linux-gnu/libjpeg.so.62", "etc/ssl/certs/ca-certificates.crt"):
        print("  ", p, "OK" if os.path.exists(os.path.join(root, p)) else "MISSING")


if __name__ == "__main__":
    sys.exit(main())