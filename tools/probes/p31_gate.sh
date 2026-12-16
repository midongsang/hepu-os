echo P31-G5-START
cd /usr/src/tcc
/usr/bin/hepu-cc -I/usr/src/tcc -o /tmp/tcc.stage2 tcc.c
echo P31_BUILD_RC=$?
/tmp/tcc.stage2 -v
echo P31_VERSION_RC=$?
/tmp/tcc.stage2 /usr/src/tcc/stage2_hello.c -o /tmp/stage2_hello
echo P31_HELLO_BUILD_RC=$?
/tmp/stage2_hello
echo P31_HELLO_RUN_RC=$?
echo P31-G5-DONE
