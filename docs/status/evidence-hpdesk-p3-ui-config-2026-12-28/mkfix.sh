#!/bin/bash
set -e
export TC=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2
export PATH=$TC/usr/bin:$TC/sbin:$PATH LD_LIBRARY_PATH=$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu
ROOT=/tmp/hepu64_build/rootfs.ext2
IMG=/tmp/hepu64_single.img
TD=/tmp/p25/fix
mkdir -p $TD
MODE="$1"
OUT="$2"
rm -rf $TD/work; mkdir -p $TD/work; cp $ROOT $TD/work/rootfs.ext2
R=$TD/work/rootfs.ext2
debugfs -w -R "dump /etc/hepushell/config.hsqml $TD/work/config.hsqml" $R >/dev/null 2>&1
sed -i 's/skip_oobe: 0/skip_oobe: 1/' $TD/work/config.hsqml
if [ "$MODE" = "custom100" ]; then
  python3 - "$TD/work/config.hsqml" <<'PY'
import sys,re
p=sys.argv[1]; s=open(p).read()
vals={'bar_height':40,'sidebar_x':30,'sidebar_y':64,'sidebar_width':300,'sidebar_height':440,
'clock_x':90,'clock_y':150,'clock_font_size':40,'date_font_size':16,
'weather_margin_right':176,'weather_margin_bottom':190,'weather_width':160,'weather_height':130,
'weather_temp_font':28,'weather_desc_font':14,'cc_width':420,'cc_height':460,
'island_width':140,'island_height':30,'island_font_size':18,
'dock_margin_bottom':24,'corner_radius':8,'font_small':11,'font_normal':13,'font_large':17}
for k,v in vals.items():
    s,n=re.subn(r'^(\s*'+re.escape(k)+r':\s*)-?\d+', r'\g<1>'+str(v), s, count=1, flags=re.M)
    assert n==1, k
open(p,'w').write(s)
PY
fi
debugfs -w -R "rm /etc/hepushell/config.hsqml" $R >/dev/null 2>&1
debugfs -w -R "write $TD/work/config.hsqml /etc/hepushell/config.hsqml" $R >/dev/null 2>&1
if [ "$MODE" = "base200" ] || [ "$MODE" = "custom200" ]; then
  printf '200\n' > $TD/work/uiscale; printf '0\n' > $TD/work/uiauto
  debugfs -w -R "rm /data/k2_uiscale" $R >/dev/null 2>&1 || true
  debugfs -w -R "rm /data/k2_uiscale_auto" $R >/dev/null 2>&1 || true
  debugfs -w -R "write $TD/work/uiscale /data/k2_uiscale" $R >/dev/null 2>&1
  debugfs -w -R "write $TD/work/uiauto /data/k2_uiscale_auto" $R >/dev/null 2>&1
fi
if [ "$MODE" = "custom200" ]; then
  python3 - "$R" <<'PY'
# custom200 reuses custom100 values but starts from default config already written; handled below by caller not needed
PY
fi
cp $IMG "$OUT"
dd if=$R of="$OUT" bs=512 seek=13000 conv=notrunc status=none
echo "made $OUT mode=$MODE"
