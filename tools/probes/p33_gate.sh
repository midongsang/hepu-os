echo P33-START
cd /usr/src/p33
/usr/bin/hepu-cc -g p33_crash_demo.c -o p33_crash_demo
echo P33_BUILD_RC=$?
exec ./p33_crash_demo
echo P33-UNREACHABLE
