/* 赫普OS S3a：64 位 ring3 桌面状态与电源控制 ABI（唯一事实源）。
 * 用户态只通过 SYS_SYSTEM_STATUS / SYS_POWER_ACTION 访问真实后端，
 * 不伪造电池、亮度或网卡状态。 */
#ifndef HEPU_SYSTEM_STATUS_H
#define HEPU_SYSTEM_STATUS_H

#include <stdint.h>

#define HEPU_SYSTEM_STATUS_ABI 1u

/* 电池状态（与 hpdesk HS_BATTERY_* 同义，但走独立 ABI 编号） */
#define HEPU_BATTERY_UNKNOWN   (-1)  /* 未探测到 ACPI 表 */
#define HEPU_BATTERY_ABSENT    0     /* 固件明确无电池 */
#define HEPU_BATTERY_DECLARED  1     /* 固件声明有电池但读数不可信 */
#define HEPU_BATTERY_VALID     2     /* 可信读数，percent/health/minutes 有效 */

/* SYS_SYSTEM_STATUS 的 cmd */
#define HEPU_STATUS_CMD_GET        0u  /* a2 = hepu_system_status_t* 输出 */
#define HEPU_STATUS_CMD_SET_VOLUME 1u  /* a2 = 0..100；仅 /bin/udesk64.elf */
#define HEPU_STATUS_CMD_SET_MUTE   2u  /* a2 = 0/1；仅 /bin/udesk64.elf */

/* SYS_POWER_ACTION 的 action（仅 /bin/udesk64.elf 可调用） */
#define HEPU_POWER_ACTION_SHUTDOWN 0u
#define HEPU_POWER_ACTION_REBOOT   1u

typedef struct {
    uint32_t abi;                 /* HEPU_SYSTEM_STATUS_ABI */
    uint32_t size;                /* sizeof(hepu_system_status_t) */
    int32_t  battery_state;       /* HEPU_BATTERY_* */
    int32_t  battery_percent;     /* 0..100（仅 VALID） */
    int32_t  battery_charging;    /* 0/1（仅 VALID） */
    int32_t  battery_health;      /* 0..100 或 -1（不可算） */
    int32_t  battery_minutes;     /* 放电剩余分钟，-1 未知 */
    int32_t  battery_minutes_full;/* 充满剩余分钟，-1 未知 */
    int32_t  ac_present;          /* 1=ACPI 命名空间有 ACPI0003 */
    int32_t  ac_known;            /* 1=_PSR 求值成功 */
    int32_t  ac_online;           /* 1=外接电源，0=电池供电，-1 未知 */
    int32_t  audio_ready;         /* 1=AC97 已初始化 */
    int32_t  audio_volume;        /* 0..100 */
    int32_t  audio_muted;         /* 0/1 */
    int32_t  net_devices;         /* 已注册网卡数 */
    int32_t  net_link;            /* -1 无链路查询后端；0=Down；1=Up */
    int32_t  brightness_supported;/* 0=无背光驱动（当前 ring3 后端没有） */
    int32_t  brightness;          /* -1=不支持 */
    uint32_t uptime_sec;          /* 真实时钟秒，仅诊断用 */
} hepu_system_status_t;

#endif /* HEPU_SYSTEM_STATUS_H */