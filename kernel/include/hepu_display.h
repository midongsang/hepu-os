/* 赫普OS S3c：64 位 ring3 显示信息 ABI（唯一事实源）。
 * Settings Display 页通过 SYS_DISPLAY 的 INFO 命令读取当前模式、色深、
 * EDID/DPI 与运行时模式表；不改模式、不伪造刷新率。运行时切换在后续切片
 * 接入同一 ABI（SET_MODE），当前 INFO 的 switch_supported 如实反映 dispi 能力。 */
#ifndef HEPU_DISPLAY_H
#define HEPU_DISPLAY_H

#include <stdint.h>

#define HEPU_DISPLAY_ABI 1u

#define HEPU_DISPLAY_CMD_INFO 0u  /* a2 = hepu_display_info_t* 输出，任意 ring3 只读 */

#define HEPU_DISPLAY_MAX_MODES 16

typedef struct {
    uint32_t abi;              /* HEPU_DISPLAY_ABI */
    uint32_t size;             /* sizeof(hepu_display_info_t) */
    uint32_t width;            /* 当前扫描输出宽 */
    uint32_t height;           /* 当前扫描输出高 */
    uint32_t bpp;              /* 当前色深 */
    uint32_t pitch;            /* 当前行跨度（字节） */
    uint32_t switch_supported; /* 1=运行时模式切换后端可用（dispi） */
    uint32_t mode_count;       /* 运行时模式表条目数（0..HEPU_DISPLAY_MAX_MODES） */
    uint16_t mode_w[HEPU_DISPLAY_MAX_MODES];
    uint16_t mode_h[HEPU_DISPLAY_MAX_MODES];
    uint32_t edid_present;     /* 1=引导器提供了有效 EDID 摘要 */
    uint32_t edid_wmm;         /* 物理宽 mm */
    uint32_t edid_hmm;         /* 物理高 mm */
    uint32_t edid_pref_w;      /* EDID 首选时序宽 */
    uint32_t edid_pref_h;      /* EDID 首选时序高 */
    uint32_t dpi;              /* EDID 推算对角 DPI，0=未知 */
} hepu_display_info_t;

#endif /* HEPU_DISPLAY_H */