#!/bin/sh
# Host-side smoke test for `hbuild pack` (HUG3 native) + `hbuild release` + `hug info --json`.
# Usage: HEPU_CC=/usr/bin/gcc tools/hbuild/tests/release_smoke.sh <hbuild> <hug>
set -eu
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
HB=${1:-"$ROOT/build_x86_64/hbuild"}
HUG=${2:-"$ROOT/build_x86_64/hug"}
case "$HB" in /*) ;; *) HB="$(cd "$(dirname "$HB")" && pwd)/$(basename "$HB")" ;; esac
case "$HUG" in /*) ;; *) HUG="$(cd "$(dirname "$HUG")" && pwd)/$(basename "$HUG")" ;; esac
[ -x "$HB" ] || { echo "hbuild not executable: $HB" >&2; exit 2; }
[ -x "$HUG" ] || { echo "hug not executable: $HUG" >&2; exit 2; }
TMP=$(mktemp -d /tmp/hbuild_release_smoke.XXXXXX)
trap 'rm -rf "$TMP"' EXIT INT TERM
cd "$TMP"
"$HB" init hello >/dev/null
cd hello
python3 - <<'PY'
import json, os
j = json.load(open('hepu.json'))
j['assets'] = ['res', 'extra/data.txt']
os.makedirs('res/sub', exist_ok=True)
os.makedirs('extra', exist_ok=True)
open('res/msg.txt', 'w').write('hello resource\n')
open('res/sub/bin.dat', 'wb').write(bytes(range(256)) * 10)
open('extra/data.txt', 'w').write('extra asset\n')
json.dump(j, open('hepu.json', 'w'), indent=2)
PY
HUG="$HUG" "$HB" pack >/dev/null
"$HUG" verify build/hello.hug | grep -q "HUG3 VERIFY OK"
"$HUG" info build/hello.hug | grep -q "format: HUG3"
"$HUG" unpack build/hello.hug "$TMP/unpacked" >/dev/null
diff -r res "$TMP/unpacked/res" >/dev/null
[ -f "$TMP/unpacked/extra/data.txt" ] || { echo "missing asset extra/data.txt" >&2; exit 1; }
HUG="$HUG" "$HB" release >/dev/null
[ -f build/hello.hug.entry.json ] || { echo "missing entry json" >&2; exit 1; }
python3 - <<'PY'
import hashlib, json
e = json.load(open('build/hello.hug.entry.json'))
b = open('build/hello.hug', 'rb').read()
assert e['format'] == 'hug3' and e['app_id'] == 'com.hepu.hello', e
assert e['entry'] == 'hello.hug' and e['target_arch'] == ['x86_64'], e
assert e['version_code'] == 1 and e['runtime'] == 'native64', e
assert e['sha256'] == hashlib.sha256(b).hexdigest(), e
assert e['size'] == len(b), e
print('HBUILD RELEASE SMOKE ALL PASS')
PY