#include "ulib.h"
#include "hepu_weather.h"
static char g_buf[64];
static void out(const char *s) { while (*s) write(1, s++, 1); }
static void outi(int v) { char b[16]; int n=0; if (v<0) { write(1,"-",1); v=-v; } if (!v) b[n++]='0'; while(v){b[n++]=(char)('0'+v%10);v/=10;} while(n) write(1,&b[--n],1); }
void _start(void) {
    int r = (int)syscall3(SYS_WEATHER_FETCH, (uint64_t)g_buf, (uint64_t)sizeof(g_buf), 1);
    out("[NEG-WEATHER] caller=/bin/logd.elf rc="); outi(r); out("\n");
    exit(0);
}
