#ifndef HEPU_RTC64_API_H
#define HEPU_RTC64_API_H

#include <stdint.h>

/* 界面展示用的本地时间字段。
 * RTC 硬件/内核内部时间戳保持 UTC；这里只供桌面 UI 换算展示，不得用于
 * 日志、TLS 证书校验、文件时间戳或 syscall 时间接口。 */
typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t weekday;   /* 1=Sunday .. 7=Saturday */
} rtc64_local_time_t;

/* system.conf 的 utc_offset_min（分钟，东区为正）；默认 +480（UTC+8）。
 * 传入越界值（允许 -720..+840）时回落到默认 +480。 */
void rtc64_set_utc_offset_min(int minutes);
int rtc64_get_utc_offset_min(void);

/* 启动时从 /system.conf 的 utc_offset_min 恢复本地展示偏移。 */
void rtc64_load_system_conf(void);

/* 单次读取 RTC 并加上当前偏移，返回本地日期时间。 */
void rtc64_local_get_time(rtc64_local_time_t *out);

uint8_t rtc64_local_get_hours(void);
uint8_t rtc64_local_get_minutes(void);
uint8_t rtc64_local_get_seconds(void);
uint8_t rtc64_local_get_day(void);
uint8_t rtc64_local_get_month(void);
uint16_t rtc64_local_get_year(void);
uint8_t rtc64_local_get_weekday(void);

#endif /* HEPU_RTC64_API_H */