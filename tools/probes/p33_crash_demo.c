#include <stdio.h>
static void crash_here(int *p)
{
    printf("P33-CRASH-SITE func=crash_here file=%s line=%d\n", __FILE__, __LINE__);
    *p = 0x33;
}
int main(void)
{
    int *p = 0;
    puts("P33-CRASH-START");
    crash_here(p);
    puts("P33-UNEXPECTED-RETURN");
    return 0;
}
