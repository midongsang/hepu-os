/* ============================================================================
 * 赫普OS - 64位RTC驱动（简化版）
 * V0.10.6: 初始实现（实时时钟读取）
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "rtc64_api.h"
#include "hepu_localtime.h"

/* RTC端口 */
#define RTC_ADDRESS_PORT 0x70
#define RTC_DATA_PORT    0x71

/* RTC寄存器 */
#define RTC_REG_SECONDS  0x00
#define RTC_REG_MINUTES  0x02
#define RTC_REG_HOURS    0x04
#define RTC_REG_WEEKDAY  0x06
#define RTC_REG_DAY      0x07
#define RTC_REG_MONTH    0x08
#define RTC_REG_YEAR     0x09
#define RTC_REG_CENTURY  0x32
#define RTC_REG_STATUS_A 0x0A
#define RTC_REG_STATUS_B 0x0B
#define RTC_REG_STATUS_C 0x0C

/* 时间结构 */
typedef struct {
    uint8_t second;
    uint8_t minute;
    uint8_t hour;
    uint8_t day;
    uint8_t month;
    uint16_t year;
    uint8_t weekday;
} rtc_time_t;

/* 外部函数 */
extern void vga_puts(const char *str);
extern void vga_put_hex(uint64_t val);
extern void vga_printf(const char *fmt, ...);

/* 端口读写 */
static inline uint8_t inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

/* BCD转二进制 */
static uint8_t bcd_to_bin(uint8_t bcd)
{
    return (bcd & 0x0F) + ((bcd >> 4) * 10);
}

/* 读取RTC寄存器 */
static uint8_t rtc_read_register(uint8_t reg)
{
    outb(RTC_ADDRESS_PORT, reg);
    return inb(RTC_DATA_PORT);
}

/* 等待RTC更新完成 */
static void rtc_wait_update(void)
{
    /* 等待更新标志清除 */
    while (rtc_read_register(RTC_REG_STATUS_A) & 0x80) {}
}

/* 读取当前时间 */
void rtc64_get_time(rtc_time_t *time)
{
    rtc_wait_update();

    time->second = bcd_to_bin(rtc_read_register(RTC_REG_SECONDS));
    time->minute = bcd_to_bin(rtc_read_register(RTC_REG_MINUTES));
    time->hour = bcd_to_bin(rtc_read_register(RTC_REG_HOURS));
    time->weekday = bcd_to_bin(rtc_read_register(RTC_REG_WEEKDAY));
    time->day = bcd_to_bin(rtc_read_register(RTC_REG_DAY));
    time->month = bcd_to_bin(rtc_read_register(RTC_REG_MONTH));
    time->year = bcd_to_bin(rtc_read_register(RTC_REG_YEAR));

    /* 读取世纪（如果支持） */
    uint8_t century = bcd_to_bin(rtc_read_register(RTC_REG_CENTURY));
    if (century != 0) {
        time->year += century * 100;
    } else {
        time->year += 2000;  /* 默认21世纪 */
    }
}

/* 事件日志墙钟：只给 event_log 用，避免共享代码直接依赖 64 位 RTC 私有 API。 */
void event_log_platform_wall_date(uint32_t *date, uint32_t *time)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    if (t.year < 2000 || t.year > 2100 || t.month < 1 || t.month > 12 ||
        t.day < 1 || t.day > 31 || t.hour > 23 || t.minute > 59 ||
        t.second > 59) {
        if (date) *date = 0;
        if (time) *time = 0;
        return;
    }
    if (date) *date = (uint32_t)t.year * 10000u + (uint32_t)t.month * 100u +
                      (uint32_t)t.day;
    if (time) *time = (uint32_t)t.hour * 10000u + (uint32_t)t.minute * 100u +
                      (uint32_t)t.second;
}

/* 秒数（自午夜起）：SYS_TIME 的稳定入口，避免调用方各自解析 RTC 结构体。 */
uint32_t rtc64_seconds_since_midnight(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return (uint32_t)t.hour * 3600u + (uint32_t)t.minute * 60u + t.second;
}

/* 便捷函数：获取小时 */
uint8_t rtc64_get_hours(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.hour;
}

/* 便捷函数：获取分钟 */
uint8_t rtc64_get_minutes(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.minute;
}

/* 便捷函数：获取秒 */
uint8_t rtc64_get_seconds(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.second;
}

/* 日期字段: 桌面上的日期标签原来写死 "October 15, Thursday", 与真实日期无关,
 * 32/64 都假。这里把年月日周放出来, 让共用桌面层能拼出真日期。 */
uint8_t rtc64_get_day(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.day;
}
uint8_t rtc64_get_month(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.month;
}
uint16_t rtc64_get_year(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.year;
}
/* 1=Sunday .. 7=Saturday (CMOS 原始口径) */
uint8_t rtc64_get_weekday(void)
{
    rtc_time_t t;
    rtc64_get_time(&t);
    return t.weekday;
}

/* P1-5: 本地时间展示层。内部 RTC 读数/时间戳/日志/TLS/HTTP 仍是 UTC，
 * 只有桌面 UI 调 rtc64_local_*() 做 UTC+偏移换算。 */
static int g_utc_offset_min = 480;   /* 默认 UTC+8，与 system.conf 缺省一致 */

void rtc64_set_utc_offset_min(int minutes)
{
    if (minutes < -720 || minutes > 840) minutes = 480;
    g_utc_offset_min = minutes;
}

int rtc64_get_utc_offset_min(void)
{
    return g_utc_offset_min;
}

/* S3b-2: 从 /system.conf 恢复 OOBE 选择的时区偏移（重启后保持）。
 * 文件缺失/无该键/值越界时维持内核缺省 +480。 */
void rtc64_load_system_conf(void)
{
    extern int auth64_read_config(const char *path, char *buf, int max);
    char buf[512];
    int n = auth64_read_config("/system.conf", buf, (int)sizeof(buf));
    if (n <= 0) return;
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
    buf[n] = '\0';
    const char *key = "utc_offset_min=";
    for (int i = 0; i + 15 < n; i++) {
        int k = 0;
        while (key[k] && buf[i + k] == key[k]) k++;
        if (key[k]) continue;
        int j = i + k;
        int sign = 1, v = 0, any = 0;
        if (j < n && buf[j] == '-') { sign = -1; j++; }
        while (j < n && buf[j] >= '0' && buf[j] <= '9') {
            v = v * 10 + (buf[j] - '0');
            any = 1;
            if (v > 1000000) break;
            j++;
        }
        if (!any) continue;
        v *= sign;
        if (v >= -720 && v <= 840) {
            extern int uart64_puts(int com, const char *str);
            char lbuf[64];
            int q = 0;
            const char *pfx = "[TZ] utc_offset_min=";
            while (*pfx && q < 60) lbuf[q++] = *pfx++;
            int tv = v;
            if (tv < 0) { lbuf[q++] = '-'; tv = -tv; }
            char tmp[12];
            int tn = 0;
            if (tv == 0) tmp[tn++] = '0';
            while (tv > 0 && tn < (int)sizeof(tmp)) { tmp[tn++] = (char)('0' + tv % 10); tv /= 10; }
            while (tn > 0) lbuf[q++] = tmp[--tn];
            const char *sfx = " source=/system.conf\n";
            while (*sfx && q < 63) lbuf[q++] = *sfx++;
            lbuf[q] = '\0';
            g_utc_offset_min = v;
            uart64_puts(0, lbuf);
            vga_printf("%s", lbuf);
        }
        return;
    }
}

void rtc64_local_get_time(rtc64_local_time_t *out)
{
    if (!out) return;
    rtc_time_t t;
    rtc64_get_time(&t);
    int y = 2000, mo = 1, d = 1, h = 0, mi = 0, s = 0, wd = 1;
    hepu_lt_from_utc((int)t.year, (int)t.month, (int)t.day,
                     (int)t.hour, (int)t.minute, (int)t.second,
                     (int)t.weekday, g_utc_offset_min,
                     &y, &mo, &d, &h, &mi, &s, &wd);
    out->year = (uint16_t)y;
    out->month = (uint8_t)mo;
    out->day = (uint8_t)d;
    out->hour = (uint8_t)h;
    out->minute = (uint8_t)mi;
    out->second = (uint8_t)s;
    out->weekday = (uint8_t)wd;
}

uint8_t rtc64_local_get_hours(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.hour;
}

uint8_t rtc64_local_get_minutes(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.minute;
}

uint8_t rtc64_local_get_seconds(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.second;
}

uint8_t rtc64_local_get_day(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.day;
}

uint8_t rtc64_local_get_month(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.month;
}

uint16_t rtc64_local_get_year(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.year;
}

uint8_t rtc64_local_get_weekday(void)
{
    rtc64_local_time_t t;
    rtc64_local_get_time(&t);
    return t.weekday;
}

/* 真 Unix UTC 时间戳：rtc64_get_timestamp() 把 RTC 的本地墙钟字段直接当作
 * UTC 做历法运算（QEMU -rtc base=localtime），这里减去本地偏移后得到
 * 真 Unix epoch，供文件系统时间戳等标准 ABI 使用；桌面顶栏仍用本地墙钟。 */
extern uint64_t rtc64_get_timestamp(void);

uint64_t rtc64_get_utc_timestamp(void)
{
    uint64_t raw = rtc64_get_timestamp();
    uint64_t off = (uint64_t)(int64_t)g_utc_offset_min * 60ULL;
    return raw >= off ? raw - off : 0;
}

/* 初始化RTC */
void rtc64_init(void)
{
    vga_puts("[RTC64] Initializing Real Time Clock...\n");

    /* 读取状态寄存器B */
    /* V0.55.1: 保留状态寄存器 B 的读取(硬件探测), 但其值当前未参与判断 */
    (void)rtc_read_register(RTC_REG_STATUS_B);

    /* 启用周期性中断（如果需要） */
    /* status_b |= 0x40; */
    /* outb(RTC_ADDRESS_PORT, RTC_REG_STATUS_B); */
    /* outb(RTC_DATA_PORT, status_b); */

    vga_puts("[RTC64] RTC initialized\n");

    /* 显示当前时间 */
    rtc_time_t time;
    rtc64_get_time(&time);

    vga_puts("[RTC64] Current time: ");
    vga_put_hex(time.year);
    vga_puts("-");
    vga_put_hex(time.month);
    vga_puts("-");
    vga_put_hex(time.day);
    vga_puts(" ");
    vga_put_hex(time.hour);
    vga_puts(":");
    vga_put_hex(time.minute);
    vga_puts(":");
    vga_put_hex(time.second);
    vga_puts("\n");
}

/* 获取Unix时间戳（简化版） */
uint64_t rtc64_get_timestamp(void)
{
    rtc_time_t time;
    rtc64_get_time(&time);

    /* 简化计算：从2000年1月1日开始的秒数 */
    uint64_t days = 0;

    /* 年份天数 */
    for (uint16_t y = 2000; y < time.year; y++) {
        if ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0)) {
            days += 366;
        } else {
            days += 365;
        }
    }

    /* 月份天数 */
    uint8_t month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if ((time.year % 4 == 0 && time.year % 100 != 0) || (time.year % 400 == 0)) {
        month_days[1] = 29;
    }

    for (uint8_t m = 0; m < time.month - 1; m++) {
        days += month_days[m];
    }

    /* 日期 */
    days += time.day - 1;

    /* 转换为秒 */
    uint64_t seconds = days * 86400 + time.hour * 3600 + time.minute * 60 + time.second;

    /* 加上2000年1月1日的Unix时间戳（946684800） */
    return seconds + 946684800ULL;
}
