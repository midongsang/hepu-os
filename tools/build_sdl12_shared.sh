#!/bin/bash
# build_sdl12_shared.sh - 把打好补丁的 SDL 1.2 源码树编成 i386 共享库 libSDL-1.2.so.0
#
# 用途：让 Debian 等发行版的预编译游戏（NEEDED libSDL-1.2.so.0）在本系统上被动态链接器找到。
# 前提：先跑过 tools/build_sdl12_fbcon.sh（静态库 + 全部 HepuOS 补丁），本脚本复用同一份源码树。
#
# 关键坑（已踩过，勿回退）：
#   1. include/SDL_config.h 必须有 HAVE_ERRNO_H，否则 SDL 退化成 extern int errno，
#      共享库里会出现 "undefined symbol: errno, version GLIBC_PRIVATE"。
#   2. 不能直接 -lm（sysroot 里的 libm 是静态/桩），否则留下 R_386_TLS_TPOFF errno@GLIBC_PRIVATE。
#      改为按 soname 链运行库：-Wl,--no-as-needed -l:libm.so.6。
#   3. 必须有版本脚本，让 .gnu.version_d 里有 SDL_1.2，符号变成 SDL_xxx@@SDL_1.2。
#
# 环境变量：
#   HEPU_I386_SYSROOT  编译 sysroot（默认 ~/hepu-cache/i386sys）
#   HEPU_I386_ROOT     32 位运行时根（默认 ~/hepu-cache/i386root）
#   HEPU_SDL_BUILD     SDL 源码树（默认 ~/hepu-cache/SDL-1.2.15）
#   HEPU_PIC_OUT       PIC 对象输出目录（默认 /tmp/hepu-pic）
#   HEPU_SO_OUT        共享库输出路径（默认 $HEPU_PIC_OUT/libSDL-1.2.so.0）
set -euo pipefail

SYSROOT=${HEPU_I386_SYSROOT:-$HOME/hepu-cache/i386sys}
I386ROOT=${HEPU_I386_ROOT:-$HOME/hepu-cache/i386root}
SRC=${HEPU_SDL_BUILD:-$HOME/hepu-cache/SDL-1.2.15}
OUT=${HEPU_PIC_OUT:-/tmp/hepu-pic}
SO=${HEPU_SO_OUT:-$OUT/libSDL-1.2.so.0}

[ -d "$SRC" ] || { echo "no SDL source tree: $SRC"; exit 1; }
[ -d "$SYSROOT" ] || { echo "no sysroot: $SYSROOT"; exit 1; }
mkdir -p "$OUT"
cd "$SRC"

# 1) 确保 HAVE_ERRNO_H（幂等）
if ! grep -q '^#define HAVE_ERRNO_H 1' include/SDL_config.h; then
  printf '\n#ifndef HAVE_ERRNO_H\n#define HAVE_ERRNO_H 1\n#endif\n' >> include/SDL_config.h
  echo "[shared] injected HAVE_ERRNO_H"
fi

# 2) 从 make -B -n 导出编译命令 -> 换成 PIC 对象
make -B -n 2>/dev/null | grep ' -c ' > "$OUT/cc.txt" || true
[ -s "$OUT/cc.txt" ] || { echo "make -B -n 没有产出编译命令"; exit 1; }
python3 - "$OUT" <<'PY'
import re, sys, os, subprocess
out = sys.argv[1]
lines = [l.strip() for l in open(os.path.join(out, 'cc.txt')) if '-c' in l]
seen, jobs = set(), []
for l in lines:
    l = l.replace('-fno-pic', '-fPIC').replace('-fno-pie', '-fPIC')
    if ' -fPIC' not in l:
        l = l.replace(' -O2', ' -O2 -fPIC', 1)
    rel = re.search(r'-c\s+(\S+)', l)
    if not rel:
        continue
    src = rel.group(1)
    obj = os.path.join(out, os.path.basename(src) .replace('.c', '.o'))
    if obj in seen:
        continue
    seen.add(obj)
    l = re.sub(r'-o\s+\S+', '-o ' + obj, l)
    l = re.sub(r'-c\s+\S+', '-c ' + src, l)
    jobs.append(l)
with open(os.path.join(out, 'build.sh'), 'w') as f:
    f.write('set -e\n' + '\n'.join(jobs) + '\n')
print(f"[shared] {len(jobs)} 个 PIC 编译任务")
PY
bash "$OUT/build.sh"

# 3) 版本脚本 + 链接
cat > "$OUT/sdl.ver" <<'VER'
SDL_1.2 {
  global:
    SDL_*;
    SDL;
  local:
    *;
};
VER
LIBGCC=$(dirname "$(find "$SYSROOT" -name libgcc.a | head -1)")
gcc -m32 --sysroot="$SYSROOT" -B"$LIBGCC"/ -shared \
  -Wl,-soname,libSDL-1.2.so.0 \
  -Wl,--no-as-needed \
  -Wl,--version-script="$OUT/sdl.ver" \
  -o "$SO" "$OUT"/*.o \
  -L"$I386ROOT/lib/i386-linux-gnu" -l:libm.so.6

echo "[shared] ok: $SO"
readelf -d "$SO" | grep NEEDED || true
readelf -V "$SO" | grep -A3 'Version definition' | head -5 || true