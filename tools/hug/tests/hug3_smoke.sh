#!/bin/sh
# Host-side HUG3 smoke/negative probes for the `hug`/`hepkg` binary.
# Usage: tools/hug/tests/hug3_smoke.sh [path-to-hug]
set -eu
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
HUG=${1:-"$ROOT/build_x86_64/hug"}
if [ ! -x "$HUG" ]; then
    echo "hug3_smoke: hug binary not executable: $HUG" >&2
    exit 2
fi
TMP=$(mktemp -d /tmp/hug3_smoke.XXXXXX)
trap 'rm -rf "$TMP"' EXIT INT TERM
SRC="$TMP/src"
OUT="$TMP/out"
DATA="$TMP/data"
CFG="$TMP/cfg"
mkdir -p "$SRC/bin" "$SRC/res" "$SRC/share" "$DATA" "$CFG"

# Entry candidate: a real x86_64 ELF64 executable if possible, else a minimal ELF64 header.
if [ -f /bin/true ] && [ "$(od -An -tx1 -N4 /bin/true 2>/dev/null | tr -d ' \n')" = "7f454c46" ]; then
    cp /bin/true "$SRC/bin/hello"
else
    python3 - "$SRC/bin/hello" <<'PY'
import struct, sys
h = bytearray(64)
h[0:4] = b"\x7fELF"
h[4] = 2      # ELFCLASS64
h[5] = 1      # little endian
struct.pack_into("<H", h, 16, 2)   # ET_EXEC
struct.pack_into("<H", h, 18, 62)  # x86_64
open(sys.argv[1], "wb").write(h)
PY
fi
chmod 0755 "$SRC/bin/hello"
printf 'icon-bytes' > "$SRC/res/icon.png"
: > "$SRC/share/empty.txt"
python3 - "$SRC/share/big.bin" <<'PY'
import sys
open(sys.argv[1], "wb").write(bytes(range(256)) * 9000)  # 3 blocks at 1 MiB
PY
cat > "$SRC/manifest.json" <<'EOF'
{
  "manifest_version": 1,
  "app_id": "org.hepu.hug3smoke",
  "app_name": "HUG3 Smoke",
  "version": "1.0.0",
  "version_code": 1,
  "icon": "res/icon.png",
  "target_arch": ["x86_64"],
  "runtime": "native64",
  "session": "none",
  "entry": "bin/hello",
  "min_memory_mb": 64
}
EOF

fail() { echo "FAIL: $*" >&2; exit 1; }
expect_fail() {
    desc=$1; shift
    if "$@" >/dev/null 2>&1; then fail "$desc (unexpected success)"; fi
    echo "PASS negative: $desc"
}

"$HUG" pack "$SRC" "$TMP/a.hug" | grep -q "HUG3 PACK OK"
"$HUG" verify "$TMP/a.hug" | grep -q "HUG3 VERIFY OK"
"$HUG" info "$TMP/a.hug" | grep -q "format: HUG3"
echo "PASS pack/verify/info"
"$HUG" pack "$SRC" "$TMP/b.hug" >/dev/null
cmp "$TMP/a.hug" "$TMP/b.hug" || fail "pack output not deterministic"
echo "PASS deterministic pack"
"$HUG" unpack "$TMP/a.hug" "$OUT" | grep -q "HUG3 UNPACK OK"
diff -r "$SRC" "$OUT" >/dev/null || fail "unpack tree mismatch"
echo "PASS unpack tree"

mkdir -p "$CFG/org.hepu.hug3smoke"
printf 'save-data' > "$CFG/org.hepu.hug3smoke/save.dat"
HEPKG_DATA_ROOT="$DATA" HEPKG_CFG_ROOT="$CFG" "$HUG" install "$TMP/a.hug" | grep -q "HUG3 INSTALL OK"
[ -x "$DATA/apps/org.hepu.hug3smoke/bin/hello" ] || fail "installed entry not executable"
cmp "$SRC/share/big.bin" "$DATA/apps/org.hepu.hug3smoke/share/big.bin" || fail "installed big file mismatch"
grep -q "org.hepu.hug3smoke" "$DATA/apps/registry.tsv" || fail "registry missing entry"
[ -f "$CFG/org.hepu.hug3smoke/save.dat" ] || fail "cfg data lost"
HEPKG_DATA_ROOT="$DATA" HEPKG_CFG_ROOT="$CFG" "$HUG" install "$TMP/a.hug" >/dev/null
[ "$(cat "$CFG/org.hepu.hug3smoke/save.dat")" = "save-data" ] || fail "cfg data changed on reinstall"
echo "PASS install + registry + cfg preserved"

# D2: optional manifest `requires` array parsed, exported in info --json and registry col 9.
cp -r "$SRC" "$TMP/req"
python3 - "$TMP/req/manifest.json" <<'PYIN'
import json, sys
p = sys.argv[1]
d = json.load(open(p))
d["requires"] = ["runtime-x11", "runtime-32"]
json.dump(d, open(p, "w"), indent=2)
PYIN
"$HUG" pack "$TMP/req" "$TMP/req.hug" | grep -q "HUG3 PACK OK"
"$HUG" info "$TMP/req.hug" | grep -q "^requires: runtime-x11,runtime-32$" || fail "info requires line"
"$HUG" info --json "$TMP/req.hug" | grep -q '"requires": \["runtime-x11", "runtime-32"\]' || fail "info --json requires"
HEPKG_DATA_ROOT="$DATA" HEPKG_CFG_ROOT="$CFG" "$HUG" install "$TMP/req.hug" >/dev/null
grep -q "runtime-x11,runtime-32$" "$DATA/apps/registry.tsv" || fail "registry requires column"
echo "PASS manifest requires -> info/registry"
cp -r "$SRC" "$TMP/badreq"
sed 's/"min_memory_mb": 64/"min_memory_mb": 64, "requires": ["runtime x11"]/' "$SRC/manifest.json" > "$TMP/badreq/manifest.json"
expect_fail "invalid requires token" "$HUG" pack "$TMP/badreq" "$TMP/badreq.hug"

cp "$TMP/a.hug" "$TMP/bad_crc.hug"
python3 - "$TMP/bad_crc.hug" <<'PY'
import sys
p = sys.argv[1]
b = bytearray(open(p, "rb").read())
b[-10] ^= 0x5A
open(p, "wb").write(b)
PY
expect_fail "data CRC corruption" "$HUG" verify "$TMP/bad_crc.hug"
cp "$TMP/a.hug" "$TMP/bad_tail.hug"; printf X >> "$TMP/bad_tail.hug"
expect_fail "trailing byte" "$HUG" verify "$TMP/bad_tail.hug"
head -c 1000 "$TMP/a.hug" > "$TMP/bad_trunc.hug"
expect_fail "truncated package" "$HUG" verify "$TMP/bad_trunc.hug"

cp -r "$SRC" "$TMP/badid"
sed 's/org.hepu.hug3smoke/-badid/' "$SRC/manifest.json" > "$TMP/badid/manifest.json"
expect_fail "invalid app_id" "$HUG" pack "$TMP/badid" "$TMP/badid.hug"

cp -r "$SRC" "$TMP/badelf"
printf '#!/bin/sh\necho hi\n' > "$TMP/badelf/bin/hello"; chmod 0755 "$TMP/badelf/bin/hello"
expect_fail "non-ELF entry" "$HUG" pack "$TMP/badelf" "$TMP/badelf.hug"

cp -r "$SRC" "$TMP/symlink"
ln -s /etc/passwd "$TMP/symlink/share/link"
expect_fail "symlink in source tree" "$HUG" pack "$TMP/symlink" "$TMP/symlink.hug"

echo "HUG3 SMOKE ALL PASS"