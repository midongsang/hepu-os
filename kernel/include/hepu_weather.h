/* 赫普OS S3e-2：64 位 ring3 联网天气受控拉取 ABI（唯一事实源）。
 * 仅 /bin/weatherd.elf 可调用 SYS_WEATHER_FETCH(268)；内核固定请求
 * t.weather.itboy.net 常德天气 JSON（不接受用户 URL/Host），成功时把 HTTP
 * 响应正文复制回用户缓冲。失败不伪造数据，由调用方写失败状态供桌面显示。
 */
#ifndef HEPU_WEATHER_H
#define HEPU_WEATHER_H

#include <stdint.h>

#define HEPU_WEATHER_ABI 1u
#define HEPU_WEATHER_CMD_FETCH 1u
#define HEPU_WEATHER_BODY_MAX 8192u
#define HEPU_WEATHER_URL "http://t.weather.itboy.net/api/weather/city/101250601"

#endif
