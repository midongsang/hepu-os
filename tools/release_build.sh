#!/usr/bin/env bash
# 正式版本构建流水线：构建一次，验收这一份，产出可上传的固定目录。
#
# 用法：
#   JOBS=4 bash tools/release_build.sh
#   HEPU_RELEASE_SKIP_GATE=1 JOBS=4 bash tools/release_build.sh
#
# 产物：
#   dist/v<version>/hepu64_single.img
#   dist/v<version>/hepu64_uefi.img
#   dist/v<version>/SHA256SUMS
#   dist/v<version>/manifest.json
#   dist/v<version>/logs/...
#   dist/v<version>/gate/...（release_gate 证据）
#
# 规则：默认要求工作区干净；构建完成后直接对同一目录里的镜像跑发布门禁。
# 不要从 /tmp 手工复制镜像上传 —— 上传的必须就是这里验收过的字节。
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

VERSION=$(sed -n 's/^#define HEPU_OS_VERSION[[:space:]]*"\([^"]*\)".*/\1/p' \
    kernel/include/version.h | head -1)
[ -n "$VERSION" ] || { echo "RELEASE-BUILD: FAIL: cannot read HEPU_OS_VERSION"; exit 1; }

JOBS=${JOBS:-2}
DIST=${HEPU_DIST_DIR:-$ROOT/dist/v$VERSION}
SKIP_GATE=${HEPU_RELEASE_SKIP_GATE:-0}
ALLOW_DIRTY=${HEPU_RELEASE_ALLOW_DIRTY:-0}

echo "RELEASE-BUILD: version=$VERSION"
echo "RELEASE-BUILD: dist=$DIST"

if [ "$ALLOW_DIRTY" != "1" ] && [ -n "$(git status --porcelain)" ]; then
    echo "RELEASE-BUILD: FAIL: working tree is dirty; commit or set HEPU_RELEASE_ALLOW_DIRTY=1"
    exit 1
fi

rm -rf "$DIST"
mkdir -p "$DIST/logs"

echo "[1/6] build 32-bit kernel"
make -j"$JOBS" > "$DIST/logs/build32.log" 2>&1 || {
    echo "RELEASE-BUILD: FAIL: 32-bit build; see $DIST/logs/build32.log"; exit 1;
}
if grep -q "error:" "$DIST/logs/build32.log"; then
    echo "RELEASE-BUILD: FAIL: 32-bit build has errors"; exit 1;
fi

echo "[2/6] build 64-bit kernel + user programs"
make -C kernel/arch/x86_64 -j"$JOBS" > "$DIST/logs/build64.log" 2>&1 || {
    echo "RELEASE-BUILD: FAIL: 64-bit build; see $DIST/logs/build64.log"; exit 1;
}
make -C user -j"$JOBS" > "$DIST/logs/build-user.log" 2>&1 || {
    echo "RELEASE-BUILD: FAIL: user build; see $DIST/logs/build-user.log"; exit 1;
}

echo "[3/6] build Legacy single image"
HEPU_IMG="$DIST/hepu64_single.img" \
HEPU_BUILD_DIR="$DIST/build" \
bash tools/make_single_img64.sh > "$DIST/logs/single-img.log" 2>&1 || {
    echo "RELEASE-BUILD: FAIL: single image; see $DIST/logs/single-img.log"; exit 1;
}

echo "[4/6] build UEFI image"
HEPU_BASE_IMG="$DIST/hepu64_single.img" \
HEPU_UEFI_IMG="$DIST/hepu64_uefi.img" \
python3 tools/make_uefi_img.py > "$DIST/logs/uefi-img.log" 2>&1 || {
    echo "RELEASE-BUILD: FAIL: UEFI image; see $DIST/logs/uefi-img.log"; exit 1;
}

echo "[5/6] build 32-bit ext2 rootfs image"
HEPU_32BUILD_DIR="$DIST/build32" \
bash tools/make_32bit_disk.sh "$DIST/hepu32_rootfs.img" > "$DIST/logs/rootfs32.log" 2>&1 || {
    echo "RELEASE-BUILD: FAIL: 32-bit rootfs image; see $DIST/logs/rootfs32.log"; exit 1;
}

echo "[6/6] manifest + SHA256"
( cd "$DIST" && sha256sum hepu64_single.img hepu64_uefi.img hepu32_rootfs.img > SHA256SUMS )
python3 - "$DIST" "$VERSION" <<'PY'
import hashlib, json, os, subprocess, sys, time
dist, version = sys.argv[1], sys.argv[2]
files = []
for name in ("hepu64_single.img", "hepu64_uefi.img", "hepu32_rootfs.img"):
    path = os.path.join(dist, name)
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    files.append({"name": name, "size": os.path.getsize(path),
                  "sha256": h.hexdigest()})
manifest = {
    "version": version,
    "commit": subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip(),
    "tag": "v" + version,
    "build_time": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    "dirty": bool(subprocess.check_output(["git", "status", "--porcelain"], text=True).strip()),
    "files": files,
}
with open(os.path.join(dist, "manifest.json"), "w", encoding="utf-8") as f:
    json.dump(manifest, f, ensure_ascii=False, indent=2)
    f.write("\n")
print("RELEASE-BUILD-MANIFEST: PASS")
PY

if [ "$SKIP_GATE" != "1" ]; then
    echo "[gate] release_gate on exact dist images"
    HEPU_RELEASE_IMG="$DIST/hepu64_single.img" \
    HEPU_RELEASE_UEFI_IMG="$DIST/hepu64_uefi.img" \
    HEPU_RELEASE_GATE_OUT="$DIST/gate" \
    bash tools/release_gate.sh > "$DIST/logs/release-gate.log" 2>&1 || {
        echo "RELEASE-BUILD: FAIL: release gate; see $DIST/logs/release-gate.log"; exit 1;
    }
fi

echo "RELEASE-BUILD: PASS"
echo "RELEASE-BUILD: artifact=$DIST"
