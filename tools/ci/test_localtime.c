/* P1-5 纯数学本地时间换算自测（host gcc 编译；不依赖内核）。 */
#include <stdio.h>
#include <string.h>
#include "hepu_localtime.h"

static int fails;

static void chk(const char *name, int y, int mo, int d, int h, int mi, int s,
                int wd, int off, int ey, int emo, int ed, int eh, int emi,
                int es, int ewd)
{
    int oy, omo, od, oh, omi, os, owd;
    hepu_lt_from_utc(y, mo, d, h, mi, s, wd, off,
                     &oy, &omo, &od, &oh, &omi, &os, &owd);
    if (oy != ey || omo != emo || od != ed || oh != eh || omi != emi ||
        os != es || owd != ewd) {
        printf("FAIL %s: got %04d-%02d-%02d %02d:%02d:%02d wd=%d\n",
               name, oy, omo, od, oh, omi, os, owd);
        fails++;
    } else {
        printf("ok   %s: %04d-%02d-%02d %02d:%02d:%02d wd=%d\n",
               name, oy, omo, od, oh, omi, os, owd);
    }
}

int main(void)
{
    /* 2026-12-21 是星期一，CMOS 口径 1=Sunday -> wd=2 */
    chk("utc+8 same day", 2026, 12, 21, 3, 45, 1, 2, 480,
        2026, 12, 21, 11, 45, 1, 2);
    chk("utc+8 next day", 2026, 12, 21, 23, 30, 0, 2, 480,
        2026, 12, 22, 7, 30, 0, 3);
    chk("utc-5 prev day", 2026, 12, 21, 1, 0, 0, 2, -300,
        2026, 12, 20, 20, 0, 0, 1);
    chk("leap day rollover", 2024, 2, 29, 23, 0, 0, 5, 60,
        2024, 3, 1, 0, 0, 0, 6);
    if (fails) { printf("LOCALTIME SELFTEST: FAIL (%d)\n", fails); return 1; }
    printf("LOCALTIME SELFTEST: PASS\n");
    return 0;
}