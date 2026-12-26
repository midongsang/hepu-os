/* ============================================================================
 * HepuOS K0/K1 — 用户态桌面协议与最小 UI 库（libhepuui）
 *
 * 边界：
 *   - compositor 是唯一持有 framebuffer 前台所有权的进程；
 *   - GUI 应用不再碰 LFB / SYS_INPUT_POLL，只通过 IPC 控制消息 + 共享内存
 *     窗口表面与 compositor 交互；
 *   - 像素格式与现有 fb 后台缓冲一致：32bpp BGRX（低字节 B，随后 G/R/X）。
 * ========================================================================== */
#ifndef HEPU_DESK_H
#define HEPU_DESK_H

#include <stdint.h>

#define HDESK_IPC_DATA_MAX 256

/* 与 kernel/arch/x86_64/ipc64.h 的 ipc64_message_t 逐字段一致（268 字节）。 */
typedef struct {
    uint32_t sender_pid;
    uint32_t type;
    uint32_t length;
    uint8_t  data[HDESK_IPC_DATA_MAX];
} hdesk_ipc_msg_t;

/* IPC 外层 type 字段与 wire->type 保持一致，方便调试/抓包。 */
enum {
    HDESK_MSG_CONNECT = 1,   /* app -> compositor: 请求窗口 + 初始表面尺寸 */
    HDESK_MSG_WELCOME = 2,   /* compositor -> app: 窗口 id / shm id / 尺寸 */
    HDESK_MSG_COMMIT  = 3,   /* app -> compositor: 表面已更新，提交脏矩形 */
    HDESK_MSG_CLOSE   = 4,   /* app -> compositor: 主动关闭窗口 */
    HDESK_MSG_EVENT   = 5,   /* compositor -> app: 键鼠事件（窗口本地坐标） */
    HDESK_MSG_PING    = 6,
    HDESK_MSG_PONG    = 7
};

enum {
    HDESK_EV_KEY   = 1,
    HDESK_EV_MOUSE = 2
};

/* 96 字节定长控制消息（<= 256 字节 IPC 载荷）。 */
typedef struct {
    uint32_t type;
    uint32_t win_id;
    int32_t  a, b, c, d, e;
    uint32_t width, height, stride, shm_id;
    char     title[48];
} hdesk_wire_t;

typedef char hdesk_wire_size_check[(sizeof(hdesk_wire_t) <= HDESK_IPC_DATA_MAX) ? 1 : -1];
typedef char hdesk_ipc_size_check[(sizeof(hdesk_ipc_msg_t) == 268) ? 1 : -1];

#define HDESK_TITLE_H 28
#define HDESK_PATH_PID "/desk.pid"
#define HDESK_PATH_PID_DATA "/data/desk.pid"
#define HDESK_PATH_APP "/desk_app"

/* 调色板：hpdesk 0.69 浅暖色桌面（BGRX8888 内存序，源码常量按 0x00RRGGBB 书写） */
#define HUI_COLOR_BG       0x001B3D46u
#define HUI_COLOR_TOPBAR   0x00E8DFD0u
#define HUI_COLOR_ACCENT   0x008C6A36u
#define HUI_COLOR_WINDOW   0x00FAF6EEu
#define HUI_COLOR_TITLE    0x00E8DFD0u
#define HUI_COLOR_BORDER   0x00C9B99Cu
#define HUI_COLOR_TEXT     0x003D3226u
#define HUI_COLOR_MUTED    0x008A7A66u
#define HUI_COLOR_BTN      0x00EFE6D7u
#define HUI_COLOR_BTN_HOT  0x00DCC9A8u
#define HUI_COLOR_OK       0x005A8C5Au
#define HUI_COLOR_ERR      0x00B24A3Cu
#define HUI_COLOR_CURSOR   0x00FFFFFFu
#define HUI_COLOR_CURSOR2  0x00000000u

/* 通用像素表面（compositor 的 FB 和 app 的共享窗口缓冲共用同一套绘制函数）。 */
typedef struct {
    uint32_t *px;
    int w, h, stride;
} hui_surf_t;

void hui_fill_rect(hui_surf_t *s, int x, int y, int w, int h, uint32_t color);
void hui_draw_text(hui_surf_t *s, int x, int y, const char *text, int scale, uint32_t color);
void hui_draw_frame(hui_surf_t *s, int x, int y, int w, int h, int t, uint32_t color);
void hui_draw_text_center(hui_surf_t *s, int x, int y, int w, const char *text,
                          int scale, uint32_t color);

/* 客户端会话状态（一个进程一个窗口）。 */
typedef struct {
    hui_surf_t surf;
    int connected;
    int desk_pid;
    int win_id;
    int shm_id;
    int pid;
} hdesk_t;

int  hdesk_connect(hdesk_t *d, int width, int height, const char *title);
int  hdesk_poll_event(hdesk_t *d, int *kind, int *code, int *x, int *y, int *buttons);
int  hdesk_commit(hdesk_t *d);
int  hdesk_close(hdesk_t *d);
void hdesk_fill_rect(hdesk_t *d, int x, int y, int w, int h, uint32_t color);
void hdesk_draw_text(hdesk_t *d, int x, int y, const char *text, int scale, uint32_t color);
void hdesk_draw_frame(hdesk_t *d, int x, int y, int w, int h, int t, uint32_t color);
int  hdesk_hit(int x, int y, int rx, int ry, int rw, int rh);

#endif /* HEPU_DESK_H */