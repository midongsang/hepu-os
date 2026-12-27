#!/bin/bash
set -e
export TC=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2
export PATH=$TC/usr/bin:$PATH LD_LIBRARY_PATH=$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu
SRC=/tmp/s3e2/build/rootfs.ext2
TD=/tmp/s3e2/test
mkdir -p $TD
cp $SRC $TD/rootfs.ext2
debugfs -w -R "dump /etc/hepushell/config.hsqml $TD/config.hsqml" $TD/rootfs.ext2 >/dev/null 2>&1
sed -i 's/skip_oobe: 0/skip_oobe: 1/' $TD/config.hsqml
debugfs -w -R "rm /etc/hepushell/config.hsqml" $TD/rootfs.ext2 >/dev/null 2>&1
debugfs -w -R "write $TD/config.hsqml /etc/hepushell/config.hsqml" $TD/rootfs.ext2 >/dev/null 2>&1
if [ "$1" = "200zh" ]; then
  printf '200\n' > $TD/uiscale
  printf 'zh\n' > $TD/lang
  debugfs -w -R "rm /data/k2_uiscale" $TD/rootfs.ext2 >/dev/null 2>&1 || true
  debugfs -w -R "rm /lang.conf" $TD/rootfs.ext2 >/dev/null 2>&1 || true
  debugfs -w -R "write $TD/uiscale /data/k2_uiscale" $TD/rootfs.ext2 >/dev/null 2>&1
  debugfs -w -R "write $TD/lang /lang.conf" $TD/rootfs.ext2 >/dev/null 2>&1
fi
if [ "$1" = "stale" ]; then
  debugfs -w -R "rm /data/k2_weather" $TD/rootfs.ext2 >/dev/null 2>&1 || true
  debugfs -w -R "rm /data/k2_weather.state" $TD/rootfs.ext2 >/dev/null 2>&1 || true
  debugfs -w -R "write /tmp/s3e2/k2_weather_fixture /data/k2_weather" $TD/rootfs.ext2 >/dev/null 2>&1
  debugfs -w -R "write /tmp/s3e2/k2_weather_state_fixture /data/k2_weather.state" $TD/rootfs.ext2 >/dev/null 2>&1
fi
OUT=$TD/hepu-test${1:+-$1}.img
cp /tmp/s3e2/hepu.img $OUT
dd if=$TD/rootfs.ext2 of=$OUT bs=512 seek=13000 conv=notrunc status=none
echo "made $OUT"
