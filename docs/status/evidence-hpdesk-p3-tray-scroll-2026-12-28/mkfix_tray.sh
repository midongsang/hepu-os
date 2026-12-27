#!/bin/bash
set -e
ROOT=/tmp/hepu64_build/rootfs.ext2
IMG=/tmp/hepu64_single.img
OUT="$1"
W=/tmp/p27/work
rm -rf "$W"/*; cp "$ROOT" "$W/rootfs.ext2"
R="$W/rootfs.ext2"
debugfs -w -R "dump /etc/hepushell/config.hsqml $W/config.hsqml" "$R" >/dev/null 2>&1
sed -i 's/skip_oobe: 0/skip_oobe: 1/' "$W/config.hsqml"
debugfs -w -R "rm /etc/hepushell/config.hsqml" "$R" >/dev/null 2>&1
debugfs -w -R "write $W/config.hsqml /etc/hepushell/config.hsqml" "$R" >/dev/null 2>&1
# 14 external demo apps all backed by hello-gui.elf (for tray >12 rows fixture only)
printf '# tray fixture external apps (14)\n' > "$W/registry.tsv"
for L in A B C D E F G H I J K L M N; do
  APP=tray$(echo $L | tr A-Z a-z)
  mkdir -p "$W/$APP"
  cp user/build/hello-gui.elf "$W/$APP/hello-gui.elf"
  chmod 755 "$W/$APP/hello-gui.elf"
  printf '%s\tTray%s\tapp\tnative64\tdisplay\t/data/apps/%s/hello-gui.elf\t\ttray-demo\t\n' "$APP" "$L" "$APP" >> "$W/registry.tsv"
  debugfs -w -R "mkdir /data/apps/$APP" "$R" >/dev/null 2>&1 || true
  debugfs -w -R "write $W/$APP/hello-gui.elf /data/apps/$APP/hello-gui.elf" "$R" >/dev/null 2>&1
  debugfs -w -R "set_inode_field /data/apps/$APP/hello-gui.elf mode 0100755" "$R" >/dev/null 2>&1
done
cat "$W/registry.tsv"
debugfs -w -R "write $W/registry.tsv /data/apps/registry.tsv" "$R" >/dev/null 2>&1
cp "$IMG" "$OUT"
dd if="$R" of="$OUT" bs=512 seek=13000 conv=notrunc status=none
echo "made $OUT"
