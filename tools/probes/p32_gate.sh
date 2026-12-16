echo P32-START
cd /usr/src/tcc
/usr/bin/hepu-cc -I/usr/src/tcc -o /tmp/tcc.stage2 tcc.c
echo P32_TCC_BUILD_RC=$?
/tmp/tcc.stage2 -v
echo P32_TCC_VERSION_RC=$?
/tmp/tcc.stage2 /usr/src/hug/hug.c -o /usr/bin/hug
echo P32_HUG_BUILD_RC=$?
/usr/bin/hug --version
echo P32_HUG_VERSION_RC=$?
/tmp/tcc.stage2 /usr/src/hbuild/hbuild.c -o /usr/bin/hbuild
echo P32_HBUILD_BUILD_RC=$?
/usr/bin/hbuild --version
echo P32_HBUILD_VERSION_RC=$?
/usr/bin/hug verify /usr/share/hugtests/legacy_hug0.hug
echo P32_HUG_VERIFY_RC=$?
cd /tmp
/usr/bin/hbuild init hello
echo P32_INIT_RC=$?
cd hello
/usr/bin/hbuild build
echo P32_BUILD_RC=$?
/usr/bin/hbuild run
echo P32_RUN_RC=$?
/usr/bin/hbuild pack
echo P32_PACK_RC=$?
/usr/bin/hug verify build/hello.hug
echo P32_PACK_VERIFY_RC=$?
/usr/bin/hug install build/hello.hug
echo P32_INSTALL_RC=$?
/data/apps/com.hepu.hello/bin/hello
echo P32_INSTALLED_RUN_RC=$?
echo P32-DONE
