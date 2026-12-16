echo P12-REPEAT-START
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r1
echo P12_C1=$?
/bin/hello_tcc_r1
echo P12_R1=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r2
echo P12_C2=$?
/bin/hello_tcc_r2
echo P12_R2=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r3
echo P12_C3=$?
/bin/hello_tcc_r3
echo P12_R3=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r4
echo P12_C4=$?
/bin/hello_tcc_r4
echo P12_R4=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r5
echo P12_C5=$?
/bin/hello_tcc_r5
echo P12_R5=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r6
echo P12_C6=$?
/bin/hello_tcc_r6
echo P12_R6=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r7
echo P12_C7=$?
/bin/hello_tcc_r7
echo P12_R7=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r8
echo P12_C8=$?
/bin/hello_tcc_r8
echo P12_R8=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r9
echo P12_C9=$?
/bin/hello_tcc_r9
echo P12_R9=$?
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc_r10
echo P12_C10=$?
/bin/hello_tcc_r10
echo P12_R10=$?
echo P12-REPEAT-DONE
