#!/bin/sh
# Host-side smoke for hepu-runapp (D2 launch contract helper).
set -eu
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
BIN=${1:-"$ROOT/build_x86_64/hepu-runapp"}
[ -x "$BIN" ] || { echo "hepu-runapp not executable: $BIN" >&2; exit 2; }
TMP=$(mktemp -d /tmp/runapp_smoke.XXXXXX)
trap 'rm -rf "$TMP"' EXIT INT TERM
D="$TMP/data"; C="$TMP/cfg"; M="$TMP/rt"; mkdir -p "$D/apps" "$C" "$M"
appdir="$D/apps/org.hepu.demo"; mkdir -p "$appdir/bin" "$C/org.hepu.demo"
cat > "$appdir/bin/demo" <<'SH'
#!/bin/sh
echo "DEMO-EXEC cwd=$(pwd) HOME=$HOME LD=$LD_LIBRARY_PATH"
SH
chmod +x "$appdir/bin/demo"
printf 'app_id\tname\tcategory\truntime\tsession\tentry\ticon\tmin_memory_mb\trequires\n' > "$D/apps/registry.tsv"
printf 'org.hepu.demo\tDemo\tapp\tlinux64\tnone\t%s\t\t64\truntime-test\n' "$appdir/bin/demo" >> "$D/apps/registry.tsv"

export HEPKG_DATA_ROOT="$D" HEPKG_CFG_ROOT="$C" HEPU_RUNTIME_MARKER_DIR="$M"
if "$BIN" --check org.hepu.demo >/dev/null; then echo "FAIL missing requires accepted"; exit 1; fi
"$BIN" --check org.hepu.demo 2>/dev/null | grep -q 'missing=runtime-test' || { echo FAIL missing output; exit 1; }
echo "PASS missing requires reports token"
touch "$M/runtime-test"
"$BIN" --check org.hepu.demo | grep -q 'HEPU-RUNAPP CHECK OK' || { echo FAIL check ok; exit 1; }
echo "PASS satisfied requires check"
out=$("$BIN" org.hepu.demo)
printf '%s\n' "$out" | grep -q "DEMO-EXEC cwd=$appdir HOME=$C/org.hepu.demo" || { echo "FAIL env/cwd: $out"; exit 1; }
printf '%s\n' "$out" | grep -q "LD=$appdir/lib:$appdir/lib64:/usr/lib/x86_64-linux-gnu" || { echo "FAIL LD_LIBRARY_PATH: $out"; exit 1; }
echo "PASS launch env + cwd"
if "$BIN" no.such.app >/dev/null 2>&1; then echo "FAIL unknown accepted"; exit 1; fi
echo "PASS unknown app rejected"
