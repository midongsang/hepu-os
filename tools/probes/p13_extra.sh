echo P13-EXTRA-START
cd /usr/src/hbuild
/usr/bin/hepu-cc hbuild.c -o /usr/bin/hbuild
echo P13_SELF_RC=$?
cd /usr/src/hbuild/test_multi
/usr/bin/hbuild build
echo P13_MULTI_BUILD_RC=$?
/usr/bin/hbuild run
echo P13_MULTI_RUN_RC=$?
cd /usr/src/hbuild/test_lib
/usr/bin/hbuild build
echo P13_LIB_BUILD_RC=$?
cd /usr/src/hbuild/test_use
/usr/bin/hbuild build
echo P13_USE_BUILD_RC=$?
/usr/bin/hbuild run
echo P13_USE_RUN_RC=$?
echo P13-EXTRA-DONE
