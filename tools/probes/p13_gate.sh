echo P13-G2-START
cd /usr/src/hbuild
/usr/bin/hepu-cc hbuild.c -o /usr/bin/hbuild
echo P13_SELF_BUILD_RC=$?
/usr/bin/hbuild --version
cd /tmp
/usr/bin/hbuild init hello
echo P13_INIT_RC=$?
cd hello
/usr/bin/hbuild build
echo P13_BUILD1_RC=$?
/usr/bin/hbuild run
echo P13_RUN1_RC=$?
/usr/bin/hbuild clean
echo P13_CLEAN_RC=$?
/usr/bin/hbuild build
echo P13_BUILD2_RC=$?
/usr/bin/hbuild clean
/usr/bin/hbuild build
echo P13_BUILD3_RC=$?
/usr/bin/hbuild run
echo P13_RUN3_RC=$?
echo P13-G2-DONE
