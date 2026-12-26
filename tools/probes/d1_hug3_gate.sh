echo D1-GATE-START
cd /usr/src/hug
/usr/bin/hepu-cc hug.c -o /usr/bin/hug
echo D1_HUG_BUILD_RC=$?
/usr/bin/hug --version
cd /usr/src/hbuild
/usr/bin/hepu-cc hbuild.c -o /usr/bin/hbuild
echo D1_HBUILD_BUILD_RC=$?
/usr/bin/hbuild --version
echo D1-BUILD-START
cd /usr/share/hugtests/hug3_assets
/usr/bin/hbuild build
echo D1_BUILD_RC=$?
/usr/bin/hbuild run
echo D1_RUN_RC=$?
/usr/bin/hbuild pack
echo D1_PACK_RC=$?
/usr/bin/hug verify build/h3demo.hug
echo D1_VERIFY_RC=$?
/usr/bin/hug info build/h3demo.hug
echo D1_INFO_RC=$?
/usr/bin/hug info --json build/h3demo.hug
echo D1_INFO_JSON_RC=$?
/usr/bin/hug unpack build/h3demo.hug /tmp/h3unpack
echo D1_UNPACK_RC=$?
if [ -f /tmp/h3unpack/res/msg.txt ]; then echo D1_UNPACK_ASSET_OK; fi
if [ -f /tmp/h3unpack/extra/data.txt ]; then echo D1_UNPACK_EXTRA_OK; fi
if [ -f /tmp/h3unpack/res/sub/bin.dat ]; then echo D1_UNPACK_BIN_OK; fi
/tmp/h3unpack/bin/h3demo
echo D1_RUN_UNPACKED_RC=$?
echo D1-INSTALL-START
if [ -f /cfg/com.hepu.h3demo/keep.txt ]; then echo D1_CFG_PRESENT_BEFORE; fi
/usr/bin/hug install build/h3demo.hug
echo D1_INSTALL_RC=$?
/data/apps/com.hepu.h3demo/bin/h3demo
echo D1_RUN_INSTALLED_RC=$?
if [ -f /data/apps/com.hepu.h3demo/res/msg.txt ]; then echo D1_INSTALL_ASSET_OK; fi
if [ -f /cfg/com.hepu.h3demo/keep.txt ]; then echo D1_CFG_KEPT_AFTER_INSTALL; fi
/usr/bin/hug install build/h3demo.hug
echo D1_REINSTALL_RC=$?
if [ -f /cfg/com.hepu.h3demo/keep.txt ]; then echo D1_CFG_KEPT_AFTER_REINSTALL; fi
/data/apps/com.hepu.h3demo/bin/h3demo
echo D1_RUN_REINSTALLED_RC=$?
echo D1-RELEASE-START
/usr/bin/hbuild release
echo D1_RELEASE_RC=$?
if [ -f build/h3demo.hug.entry.json ]; then echo D1_ENTRY_EXISTS; fi
echo D1_ENTRY_JSON_BEGIN
while IFS= read -r line; do echo "$line"; done < build/h3demo.hug.entry.json
echo D1_ENTRY_JSON_END
echo D1-GATE-DONE
