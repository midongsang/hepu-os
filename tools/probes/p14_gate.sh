echo P14-G3-START
cd /usr/src/hug
/usr/bin/hepu-cc hug.c -o /usr/bin/hug
echo P14_HUG_BUILD_RC=$?
/usr/bin/hug --version
cd /usr/src/hbuild
/usr/bin/hepu-cc hbuild.c -o /usr/bin/hbuild
echo P14_HBUILD_BUILD_RC=$?
cd /tmp
/usr/bin/hbuild init hello
echo P14_INIT_RC=$?
cd hello
/usr/bin/hbuild build
echo P14_BUILD_RC=$?
/usr/bin/hbuild pack
echo P14_PACK_RC=$?
/usr/bin/hug verify build/hello.hug
echo P14_VERIFY_RC=$?
/usr/bin/hug info build/hello.hug
echo P14_INFO_RC=$?
/usr/bin/hug install build/hello.hug
echo P14_INSTALL_RC=$?
/data/apps/com.hepu.hello/bin/hello
echo P14_RUN_INSTALLED_RC=$?
/usr/bin/hug unpack build/hello.hug /tmp/hello_unpack
echo P14_UNPACK_RC=$?
/tmp/hello_unpack/bin/hello
echo P14_RUN_UNPACKED_RC=$?
echo P14-LEGACY-START
/usr/bin/hug verify /usr/share/hugtests/legacy_hug0.hug
echo P14_HUG0_VERIFY_RC=$?
/usr/bin/hug info /usr/share/hugtests/legacy_hug0.hug
echo P14_HUG0_INFO_RC=$?
/usr/bin/hug verify /usr/share/hugtests/legacy_hug1.hug
echo P14_HUG1_VERIFY_RC=$?
/usr/bin/hug info /usr/share/hugtests/legacy_hug1.hug
echo P14_HUG1_INFO_RC=$?
/usr/bin/hug unpack /usr/share/hugtests/legacy_hug1.hug /tmp/legacy1_unpack
echo P14_HUG1_UNPACK_RC=$?
if [ -f /tmp/legacy1_unpack/manifest.json ]; then echo HUG1-MANIFEST-OK; fi
if [ -f /tmp/legacy1_unpack/bin/hello.c ]; then echo HUG1-PAYLOAD-OK; fi
echo P14-RES-START
/usr/bin/hug pack /usr/share/hugtests/resapp /tmp/resdemo.hug
echo P14_RESPACK_RC=$?
/usr/bin/hug verify /tmp/resdemo.hug
echo P14_RESVERIFY_RC=$?
/usr/bin/hug info /tmp/resdemo.hug
echo P14_RESINFO_RC=$?
/usr/bin/hug unpack /tmp/resdemo.hug /tmp/res_unpack
echo P14_RESUNPACK_RC=$?
if [ -f /tmp/res_unpack/res/msg.txt ]; then echo RES-UNPACK-OK; fi
/usr/bin/hug install /tmp/resdemo.hug
echo P14_RESINSTALL_RC=$?
if [ -f /data/apps/com.hepu.resdemo/res/msg.txt ]; then echo RES-INSTALL-OK; fi
echo P14-G3-DONE
