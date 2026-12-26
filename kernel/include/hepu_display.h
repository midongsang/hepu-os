/* 赫普OS S3c：64 位 ring3 显示 ABI（唯一事实源）。
 * Settings Display 页通过 SYS_DISPLAY 的 INFO 命令读取当前模式、色深、
 * EDID/DPI 与运行时模式表（任意 ring3 只读）。S3c-2b 起同一 ABI 增加
 * SET_MODE：仅唯一桌面 /bin/udesk64.elf 且必须是当前 FB owner 才能调用；
 * 成功后内核重映射桌面拿到的后台缓冲，SYS_FB_DESC 返回新的宽高/stride，
 * 桌面的映射 VA 保持不变。 */
#ifndef HEPU_DISPLAY_H
#define HEPU_DISPLAY_H

#include <stdint.h>

#define HEPU_DISPLAY_ABI 2u

#define HEPU_DISPLAY_CMD_INFO 0u      /* a2 = hepu_display_info_t* 输出，任意 ring3 只读 */
/* a2 = ((uint64_t)w << 32) | (uint32_t)h；返回 0 成功，负值为错误码见下。 */
#define HEPU_DISPLAY_CMD_SET_MODE 1u

#define HEPU_DISPLAY_OK          0
#define HEPU_DISPLAY_ERR_MODE   (-1)  /* 模式不在运行时模式表/参数非法 */
#define HEPU_DISPLAY_ERR_PERM   (-2)  /* 非唯一桌面，或调用者不是当前 FB owner/无映射 */
#define HEPU_DISPLAY_ERR_SWITCH (-3)  /* dispi/后台缓冲切换失败，保持或已回滚旧模式 */
#define HEPU_DISPLAY_ERR_REMAP  (-4)  /* 模式已切但桌面 FB 映射重建失败（已尽力恢复旧模式） */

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