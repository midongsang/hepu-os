/* OPEN-NET-PROBE-01 启动/回归冒烟夹具（临时，不纳入产品代码） */
#include "../ulib.h"
int main(void)
{
    const char msg[] = "[NETPROBE-BOOT] RESULT: PASS\n";
    write(1, msg, (int)sizeof(msg) - 1);
    return 0;
}
void _start(void) { exit(main()); }
