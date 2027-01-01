/* ============================================================================
 * HepuOS K2.0 — 64 位用户态桌面 shell（ring3 compositor + launcher + WM）
 *
 * 边界:
 *   - 本进程是唯一 framebuffer 前台 owner，独占 SYS_FB_* 与 SYS_INPUT_POLL；
 *   - 应用只通过 IPC 控制消息 + SHM 共享窗口表面绘图，不接触 LFB/输入端口；
 *   - 启动器在拿 framebuffer 之前 fork 出来，应用由它 fork+exec，避免继承
 *     compositor 的 LFB 映射；
 *   - 多窗口（最多 16 个）：点击聚焦/抬升、拖标题栏移动、边缘缩放、拖边贴靠、
 *     4 工作区、任务切换器、基础全屏与右键菜单；键盘事件只发给最上层窗口。
 *
 * K2.1/K2.2：64 位最终默认桌面（/bin/udesk64.elf）。
 * 支持最小化/最大化/任务栏、多应用启动；后台服务由 sys_sleep 泵驱动，
 * 本进程每 6 秒拉起一次 logd worker。桌面启动失败或退出时内核落文本模式。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_task.h"
#include "hepu_auth.h"
#include "hepu_display.h"
#include "hepu_systools.h"
#include "hepu/hpdesk_icons_data.h"
#include "input_uapi.h"
#include "ime.h"
#include "wp_png.h"
#include "wp_jpeg.h"
#include "oobe_ui.h"
#include "hepu_status.h"
#include "hepu/sysinfo.h"
#include "../../../kernel/shared/desktop/hs_battery_glyph.h"

typedef struct {
    uint64_t phys;
    uint32_t width, height, pitch, bpp, format, flags;
} hepu_fb_desc_t;

#define HEPU_FB_FLAG_DOUBLE_BUFFERED 0x1u
#define HEPU_FB_FLAG_ACQUIRE_32BPP    0x2u
#define O_WRONLY 1
#define O_CREAT  0x40

#define MAX_WINS       32
#define NUM_WS         9
#define MAX_WIN_RULES  8
#define TAB_STRIP_H    26
#define CTX_HALO       24
#define CTX_CLOSE_TICKS 18
#define TOPBAR_H       44
#define TASKBAR_H      34
#define LAUNCH_CMD_MAX 128
#define MAX_EXT_APPS   16
#define EXT_ERR_PATH   "/tmp/hepu-runapp.err"

/* hpdesk-style ring3 appearance */
#define SIDE_X         10
#define SIDE_Y         48
#define SIDE_W         280
#define SIDE_H         500
#define APP_CELL_W     80
#define APP_CELL_H     88
#define APP_COLS       3
#define APP_ROWS       4
#define APP_GRID_X     20
#define APP_GRID_Y     87
#define APP_ICON_SZ    48
#define N_BUILTIN_APPS 9
#define MAX_APPS_TOTAL (N_BUILTIN_APPS + MAX_EXT_APPS)
#define BG_CACHE_MAX_PIXELS (1600 * 1200) /* S3c-2b: 覆盖运行时最大模式 */
#define K2_RESOLUTION_PATH "/data/k2_resolution"
#define SHM_SURFACE_MAX_BYTES (2048ULL * 4096ULL) /* 与 shm64 SHM64_MAX_PAGES 对齐 */
/* S3c-2a: 壁纸切换淡入：旧壁纸降采样快照 192x144（110KB），16 帧只淡化壁纸层。 */
#define WP_FADE_W 192
#define WP_FADE_H 144
#define WP_FADE_FRAMES 16
/* hpdesk hs_launcher_render 同源几何：500x350 卡片、6 列 x 3 可见行。 */
#define LAUNCH_W 500
#define LAUNCH_H 350
#define LAUNCH_COLS 6
#define LAUNCH_ROWS 3
#define LAUNCH_QUERY_MAX 64
#define NOTIF_MAX 32
#define NOTIF_TTL_TICKS 600
#define NOTIF_SIDE_W 288
#define NOTIF_SIDE_H 64
#define CC_W 400
#define CC_H 520
#define POWER_MENU_W 200
/* S3e-3: hpdesk hs_dock_render 同源悬停展开图标 Dock。
 * 面板开关 TASKBAR / DOCK 同时控制窗口任务条与图标 Dock；默认几何来自
 * hpdesk qml（400x64、底边距 12、图标 44），宽高/图标由 Settings Panels 持久化。 */
#define DOCK_HOVER_ZONE 60
#define DOCK_MARGIN_BOTTOM 12
#define DOCK_APP_MAX N_BUILTIN_APPS
#define DESK_FS_BIT_IMMERSIVE 1u
#define DESK_FS_BIT_CONTENT   2u
#define DESK_GENERIC_MIN_W 320
#define DESK_GENERIC_MIN_H 200
#define DOCK_HANDLE_W 120
#define DOCK_HANDLE_H 6

/* P3 OPEN-DESK-SHELL-02: /etc/hepushell/config.hsqml UI 键驱动桌面面板几何/字号。
 * 语义与 hpdesk 0.69.x 对齐：weather_margin_right/bottom 是卡片左/上边到屏右/下缘
 * 的距离（即 x=fw-margin_right, y=fh-margin_bottom）；缺配置键时回落基线默认值，
 * 几何 helper 再按当前逻辑屏做钳制，保证 200%/125% 不越界。 */
typedef struct {
    int clock_x, clock_y, clock_font_size, date_font_size;
    int weather_margin_right, weather_margin_bottom;
    int weather_width, weather_height, weather_temp_font, weather_desc_font;
    int sidebar_x, sidebar_y, sidebar_width, sidebar_height, sidebar_collapsed;
    int cc_width, cc_height;
    int bar_height, island_width, island_height, island_font_size;
    int dock_width, dock_height, dock_margin_bottom, dock_icon_size;
    int corner_radius, font_small, font_normal, font_large;
} desk_ui_cfg_t;
static desk_ui_cfg_t g_ui_cfg;
static int g_ui_cfg_loaded;

static void ui_cfg_defaults(void)
{
    g_ui_cfg.clock_x = 380; g_ui_cfg.clock_y = 200;
    g_ui_cfg.clock_font_size = 48; g_ui_cfg.date_font_size = 20;
    g_ui_cfg.weather_margin_right = 140; g_ui_cfg.weather_margin_bottom = 160;
    g_ui_cfg.weather_width = 120; g_ui_cfg.weather_height = 120;
    g_ui_cfg.weather_temp_font = 36; g_ui_cfg.weather_desc_font = 16;
    g_ui_cfg.sidebar_x = 10; g_ui_cfg.sidebar_y = 50;
    g_ui_cfg.sidebar_width = 280; g_ui_cfg.sidebar_height = 500;
    g_ui_cfg.sidebar_collapsed = 1;
    g_ui_cfg.cc_width = 360; g_ui_cfg.cc_height = 390;
    g_ui_cfg.bar_height = 32;
    g_ui_cfg.island_width = 120; g_ui_cfg.island_height = 28;
    g_ui_cfg.island_font_size = 20;
    g_ui_cfg.dock_width = 400; g_ui_cfg.dock_height = 64;
    g_ui_cfg.dock_margin_bottom = 12; g_ui_cfg.dock_icon_size = 44;
    g_ui_cfg.corner_radius = 12;
    g_ui_cfg.font_small = 12; g_ui_cfg.font_normal = 14; g_ui_cfg.font_large = 18;
}

static void ui_cfg_assign(const char *key, int v)
{
    if (!strcmp(key, "clock_x")) g_ui_cfg.clock_x = v;
    else if (!strcmp(key, "clock_y")) g_ui_cfg.clock_y = v;
    else if (!strcmp(key, "clock_font_size")) g_ui_cfg.clock_font_size = v;
    else if (!strcmp(key, "date_font_size")) g_ui_cfg.date_font_size = v;
    else if (!strcmp(key, "weather_margin_right")) g_ui_cfg.weather_margin_right = v;
    else if (!strcmp(key, "weather_margin_bottom")) g_ui_cfg.weather_margin_bottom = v;
    else if (!strcmp(key, "weather_width")) g_ui_cfg.weather_width = v;
    else if (!strcmp(key, "weather_height")) g_ui_cfg.weather_height = v;
    else if (!strcmp(key, "weather_temp_font")) g_ui_cfg.weather_temp_font = v;
    else if (!strcmp(key, "weather_desc_font")) g_ui_cfg.weather_desc_font = v;
    else if (!strcmp(key, "sidebar_x")) g_ui_cfg.sidebar_x = v;
    else if (!strcmp(key, "sidebar_y")) g_ui_cfg.sidebar_y = v;
    else if (!strcmp(key, "sidebar_width")) g_ui_cfg.sidebar_width = v;
    else if (!strcmp(key, "sidebar_height")) g_ui_cfg.sidebar_height = v;
    else if (!strcmp(key, "sidebar_collapsed")) g_ui_cfg.sidebar_collapsed = v;
    else if (!strcmp(key, "cc_width")) g_ui_cfg.cc_width = v;
    else if (!strcmp(key, "cc_height")) g_ui_cfg.cc_height = v;
    else if (!strcmp(key, "bar_height")) g_ui_cfg.bar_height = v;
    else if (!strcmp(key, "island_width")) g_ui_cfg.island_width = v;
    else if (!strcmp(key, "island_height")) g_ui_cfg.island_height = v;
    else if (!strcmp(key, "island_font_size")) g_ui_cfg.island_font_size = v;
    else if (!strcmp(key, "dock_width")) g_ui_cfg.dock_width = v;
    else if (!strcmp(key, "dock_height")) g_ui_cfg.dock_height = v;
    else if (!strcmp(key, "dock_margin_bottom")) g_ui_cfg.dock_margin_bottom = v;
    else if (!strcmp(key, "dock_icon_size")) g_ui_cfg.dock_icon_size = v;
    else if (!strcmp(key, "corner_radius")) g_ui_cfg.corner_radius = v;
    else if (!strcmp(key, "font_small")) g_ui_cfg.font_small = v;
    else if (!strcmp(key, "font_normal")) g_ui_cfg.font_normal = v;
    else if (!strcmp(key, "font_large")) g_ui_cfg.font_large = v;
}

/* 只解析 UI { ... } 块内的 key: 整数行；Theme 块/字符串/十六进制值忽略。 */
static void load_ui_cfg(void)
{
    ui_cfg_defaults();
    g_ui_cfg_loaded = 1;
    int fd = open("/etc/hepushell/config.hsqml", 0);
    if (fd < 0) {
        printf("[DESK-SHELL] ui cfg missing /etc/hepushell/config.hsqml, using builtin defaults\n");
        return;
    }
    char buf[4096];
    int total = 0;
    while (total < (int)sizeof(buf) - 1) {
        int n = read(fd, buf + total, (size_t)((int)sizeof(buf) - 1 - total));
        if (n <= 0) break;
        total += n;
    }
    close(fd);
    buf[total] = 0;
    int in_ui = 0;
    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
            continue;
        }
        char *line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') *p++ = 0;
        char *q = line;
        while (*q == ' ' || *q == '\t' || *q == '\r') q++;
        if (!in_ui) {
            if (!strncmp(q, "UI", 2) && strchr(q, '{')) in_ui = 1;
            continue;
        }
        if (*q == '}') { in_ui = 0; continue; }
        if (q[0] == '/' && q[1] == '/') continue;
        char *colon = strchr(q, ':');
        if (!colon) continue;
        *colon = 0;
        char *ke = colon;
        while (ke > q && (ke[-1] == ' ' || ke[-1] == '\t' || ke[-1] == '\r')) ke--;
        *ke = 0;
        char *v = colon + 1;
        while (*v == ' ' || *v == '\t') v++;
        int sign = 1;
        if (*v == '-') { sign = -1; v++; }
        if (*v < '0' || *v > '9') continue;
        int val = 0;
        while (*v >= '0' && *v <= '9') { val = val * 10 + (*v - '0'); v++; }
        if (*v && *v != ' ' && *v != '\t' && *v != '\r' && *v != '/' && *v != 0) continue;
        ui_cfg_assign(q, sign * val);
    }
    printf("[DESK-SHELL] ui cfg loaded path=/etc/hepushell/config.hsqml "
           "bar=%d sidebar=%d,%d %dx%d island=%dx%d/%d weather=%d,%d %dx%d/%d/%d "
           "clock=%d,%d/%d/%d cc=%dx%d dock_margin=%d radius=%d fonts=%d/%d/%d\n",
           g_ui_cfg.bar_height, g_ui_cfg.sidebar_x, g_ui_cfg.sidebar_y,
           g_ui_cfg.sidebar_width, g_ui_cfg.sidebar_height,
           g_ui_cfg.island_width, g_ui_cfg.island_height, g_ui_cfg.island_font_size,
           g_ui_cfg.weather_margin_right, g_ui_cfg.weather_margin_bottom,
           g_ui_cfg.weather_width, g_ui_cfg.weather_height,
           g_ui_cfg.weather_temp_font, g_ui_cfg.weather_desc_font,
           g_ui_cfg.clock_x, g_ui_cfg.clock_y,
           g_ui_cfg.clock_font_size, g_ui_cfg.date_font_size,
           g_ui_cfg.cc_width, g_ui_cfg.cc_height, g_ui_cfg.dock_margin_bottom,
           g_ui_cfg.corner_radius, g_ui_cfg.font_small,
           g_ui_cfg.font_normal, g_ui_cfg.font_large);
}

typedef struct {
    int used;
    int id;
    char title[40];
    char body[116];
    int urgency;             /* 0=normal 1=warning */
    int toast;               /* 1=popup timeline still showing */
    int toast_until;         /* g_loop_ticks deadline */
    uint64_t born_sec;
    uint64_t born_tick;
} desk_notif_t;

typedef struct {
    char app_id[65];
    char name[49];
    char runtime[20];
    char session[16];
    char requires[192];
} ext_app_t;

typedef struct {
    char app[24];
    int layout;         /* 规则记录的默认布局（metadata；工作区布局由用户 F9/菜单选择） */
    int workspace;      /* -1=当前工作区；0..8=固定工作区 */
    int floating;       /* 1=在 TILE/BSP/COLUMNS 中保持浮动，不参与平铺/列排布 */
} desk_win_rule_t;

typedef struct desk_app_spec {
    int app_idx;                    /* g_app_labels / g_app_paths 索引 */
    const char *title;              /* hdesk_connect 上报的大写标题 */
    int default_w, default_h;
    int min_w, min_h;
    unsigned fullscreen_modes;      /* DESK_FS_BIT_*（hpdesk 同值） */
    int maximizable;
    int launcher_rank;
    int dock_rank;                  /* 0=不进 Dock */
} desk_app_spec_t;

typedef struct {
    int used;
    int win_id;
    int app_pid;
    int w, h, x, y;
    int surf_w, surf_h;   /* 当前可见表面尺寸；cap_resize=1 时随窗口内容重排 */
    int surf_stride;      /* 连接时分配的整屏上限缓冲行跨度（不随 resize 变化） */
    const desk_app_spec_t *app_spec; /* NULL=通用/外部应用兜底 */
    int min_w, min_h;     /* 当前逻辑屏下的有效缩放下限（屏幕自适应钳制） */
    int cap_resize;       /* 客户端通过 HDESK_MSG_CAPS 声明支持 HDESK_EV_RESIZE */
    int minimized;
    int maximized;
    int restore_x, restore_y, restore_w, restore_h;
    int shm_id;
    uint32_t *px;
    char title[48];
    int frames;
    int ws;             /* 所属工作区 0..8 */
    int rule_floating;  /* P2-2: 命中窗口规则 floating=1（Settings 等保持浮动） */
    int layout_hidden;  /* SINGLE/TAB 布局下非焦点窗：不绘制/不命中，但仍在任务条 */
    int layout_managed; /* 当前几何由布局器管理；restore_* 保存进入布局前的自由几何 */
    int sd_hidden;      /* Win+D show desktop 隐藏标记（二次按恢复） */
    int snapped;        /* 1=左半屏 2=右半屏 */
    int fullscreen;     /* 基础全屏：隐藏标题栏/顶栏/任务栏 */
    int pre_fs_x, pre_fs_y, pre_fs_w, pre_fs_h;
    int pre_fs_max, pre_fs_snap;
    /* S3b-5: 文本目标光标（窗口本地坐标；仅 editor/notes/terminal 上报） */
    int text_active;
    int text_cx, text_cy, text_ch;
} shell_win_t;

typedef struct {
    int open;
    int kind;           /* 0=桌面 1=窗口 */
    int target_win;     /* 窗口菜单目标 win_id */
    int ox, oy;         /* 原始点击坐标（用于贴边翻转） */
    int x, y, w, h;
    int n;
    char labels[5][24];
    int ids[5];
    int hover;
    int out_since;      /* 指针离开 24px 容错热区后的 tick；-1=在区内 */
    int flip_x, flip_y;
} ctx_menu_t;

static volatile uint32_t *g_fb;
static uint32_t g_fw, g_fh, g_fstride;   /* S3c-2c: g_fw/g_fh 为逻辑界面尺寸 */
static int g_pw, g_ph;                   /* 物理显示尺寸（FB/壁纸/窗口表面像素） */
static int g_ui_scale_pct = 100;         /* S3c-2c: /data/k2_uiscale，100..200 */
static int g_fb_db_flag;              /* 双缓冲：back 行宽=width*4 */
static int g_surf_ceil_w, g_surf_ceil_h; /* 窗口 SHM 统一按运行时最大模式分配 */
static int g_res_seen_valid;
static char g_res_seen[24];
static hui_surf_t g_surf;                /* 逻辑界面表面（ui_scale_pct=g_ui_scale_pct） */
static hui_surf_t g_fb_surf;             /* 物理 framebuffer 表面（scale=100，壁纸/窗口位图/光标） */
static shell_win_t g_wins[MAX_WINS];
static int g_nwin;
static int g_next_win_id = 1;
static int g_ws;            /* 当前工作区 0..8 */
/* P2-2: 每工作区布局模式（TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS）、
 * Columns 横向滚动偏移（需跨工作区保留）、Win+D 显隐切换标记与窗口规则。 */
enum {
    LAYOUT_TILE = 0,
    LAYOUT_FLOATING,
    LAYOUT_TAB,
    LAYOUT_SINGLE,
    LAYOUT_BSP,
    LAYOUT_COLUMNS,
    LAYOUT_COUNT
};
static int g_ws_layout[NUM_WS];
static int g_col_scroll[NUM_WS];
static int g_ws_show_desktop[NUM_WS];
static int g_focus_id[NUM_WS];  /* 每工作区焦点窗口 win_id（SINGLE/TAB/COLUMNS F10 依据） */
static desk_win_rule_t g_rules[MAX_WIN_RULES];
static int g_rule_count;
static const char *layout_mode_name(int mode);
static void layout_apply_ws(int ws);
static void layout_cycle_current(const char *why);
static void columns_scroll(int dir);
static void columns_cycle_focus(int dir);
static int tab_strip_hit(int x, int y);
static int g_drag_id;
static int g_drag_dx, g_drag_dy;
static int g_snap_preview;  /* 0=无 1=左半 2=右半 3=最大化 */
static int g_resize_id, g_resize_edges;
static int g_resize_sx, g_resize_sy;
static int g_resize_x, g_resize_y, g_resize_w, g_resize_h;
static int g_sw_open, g_sw_sel, g_sw_n;
static int g_sw_idx[MAX_WINS];
static ctx_menu_t g_ctx;
static int g_last_title_click_win, g_last_title_click_tick;
static int g_cursor_x = -1, g_cursor_y = -1;
/* 2026-12-28: Dock 展开态锁存：展开后光标进入图标区（会落在收起任务栏的
 * 旧矩形内）仍保持展开；移出底部悬停带/到工作区点/天气卡再收起。 */
static int g_dock_open_state = 0;
static uint32_t g_prev_buttons;
static int g_redraw;
static int g_quit;
static hdesk_ipc_msg_t g_rx __attribute__((aligned(4096)));
static int g_fd_launch = -1;
static int g_loop_ticks;
/* S3a: 真实系统状态、控制中心、电源菜单、通知与四角位置 */
static hepu_system_status_t g_sys_status;
static int g_sys_status_ok;
static int g_cc_open;
static int g_cc_page;            /* P2-3: 0=QUICK CONTROLS 1=DEVICES 2=AUDIO */
static int g_cc_vol_drag;
static int g_tray_open;          /* P2-3: topbar system tray popover */
static int g_tray_scroll;
static int g_power_menu_open;
static int g_notif_center_open;
static int g_notif_scroll;
static int g_battery_panel_open;
static int g_dnd;
/* P3 OPEN-DESK-SHELL-02: 灵动岛展开态（hpdesk g_island_t 0..100 ease-out cubic）。
 * 点击顶栏中央时钟岛展开，再点岛/点外部/ESC 收起；通知中心仍可从控制中心
 * Notifications 按钮与桌面 toast 打开。 */
static int g_island_expanded;
static int g_island_t;           /* 动画进度 0=收起 100=展开 */
static int g_island_target;
static int g_island_cpu_pct, g_island_mem_pct;
static int g_island_cpu_valid, g_island_mem_valid;
static hepu_task_sample_t g_island_stat_prev;
static int g_island_stat_prev_ok;
static desk_notif_t g_notifs[NOTIF_MAX];
static int g_notif_count;
static int g_next_notif_id = 1;
static int g_notif_pos;
/* S3b: 锁屏/登录状态（快照为 1/4 降采样，约 196 KiB） */
static int g_locked;            /* 0=桌面 1=锁屏 2=登录口令 */
static int g_login_err;
static char g_login_pw[64];
static int g_login_pw_len;
static hepu_auth_status_t g_auth_status;
static int g_auth_status_ok;
static hepu_auth_list_t g_auth_list;
static int g_auth_list_ok;
static int g_login_acct_idx;
static int g_vkb_visible;
typedef struct { int x, y, w, h; } rect_t;
static void lock_enter(void);
static int lock_handle_key(int code);
static int lock_handle_mouse(int x, int y, int down, int up);
static void draw_lock_screen(void);
static void lock_anim_tick(void);
static void lock_reset_anim(void);
/* S3b-5: ring3 全局输入法（候选条/配置/文本目标） */
static void ime_config_init(void);
static void ime_config_poll(void);
/* S3c-1: 显示外观配置 / 屏保（/data/k2_display.conf 与 Settings Display 联动） */
static hui_display_cfg_t g_disp_cfg = { 1, 0, 0 };
static int g_saver_active;
static int g_saver_swallow_mouse;
static uint64_t g_last_activity_sec;
static void display_cfg_init(void);
static void display_cfg_poll(void);
static void screensaver_tick(void);
static void ime_sync_target(void);
static void ime_reset_all(void);
static int  ime_handle_key(int code, int mods);
static int  ime_mouse_down(int x, int y);
static void draw_ime_bar(void);
static int  notif_push(const char *title, const char *body, int urgency);
/* S3b-5 global IME state (defined before handle_input uses swallow flag). */
static int g_ime_mode;          /* 0=EN 1=ZH */
static int g_ime_cfg_cand = 9;  /* 5/7/9 */
static int g_ime_cfg_freq = 1;  /* 0/1 */
static int g_ime_owner_win;     /* 当前组合所属窗口 */
static int g_ime_swallow_up;
static int g_ime_hit_n;
static int g_ime_hit_cand[10];
static rect_t g_ime_hits[10];
static int g_ime_bar_x, g_ime_bar_y, g_ime_bar_w, g_ime_bar_h;
/* S3b-2: 首启向导与账户状态刷新 */
static void auth_refresh_status(void);
static void oobe_poll_completed(void);

typedef enum {
    TB_ICON_NONE = 0, TB_ICON_WIFI, TB_ICON_SPEAKER, TB_ICON_BATTERY,
    TB_ICON_GEAR, TB_ICON_POWER, TB_ICON_CLOCK, TB_ICON_TRAY
} topbar_icon_t;
/* S3a input 入口在绘制/几何函数之前，先声明再由后文实现。 */
static int overlays_handle_mouse(int x, int y, int lbtn, int down, int up, int right_down, int wheel);
static int overlays_handle_key(int code);
static int topbar_handle_down(int x, int y);
/* P3 OPEN-DESK-SHELL-02：ring3 内置应用的单一窗口布局规格表。
 * 对齐 hpdesk HEPU_APP_LIST（kernel/shared/desktop/hpdesk.h:455）：
 * 默认/最小尺寸、全屏能力位、最大化能力、启动器与 Dock 排序。
 * System Tools 是 ring3 合并应用（hpdesk DevMgr/DiskMgr/LogViewer），
 * 规格沿用 S3d-2 基线 760x500、min 600x400，并保留 LogViewer 的沉浸全屏位。
 * 全屏能力仅接受带 IMMERSIVE 位的内置应用；CONTENT 位保留同源语义，
 * 当前 ring3 内置项没有仅 CONTENT 的应用。 */
static const desk_app_spec_t g_app_specs[N_BUILTIN_APPS] = {
    /* app_idx, title,          default     min        fs_modes                    max, launcher, dock */
    { 0, "TERMINAL",           720, 460,   480, 300,  DESK_FS_BIT_IMMERSIVE,      1, 1, 1 },
    { 1, "FILES",              780, 500,   560, 360,  DESK_FS_BIT_IMMERSIVE,      1, 2, 2 },
    { 2, "TASKS",              680, 480,   560, 360,  0,                         1, 8, 0 },
    { 3, "SETTINGS",           600, 560,   480, 440,  0,                         1, 4, 4 },
    { 4, "NOTES",              560, 460,   400, 320,  DESK_FS_BIT_IMMERSIVE,      1, 7, 7 },
    { 5, "CALCULATOR",         340, 440,   300, 380,  0,                         1, 6, 6 },
    { 6, "EDITOR",             820, 560,   600, 400,  DESK_FS_BIT_IMMERSIVE,      1, 5, 5 },
    { 7, "ABOUT",              620, 440,   440, 320,  0,                         1, 10, 8 },
    { 8, "SYSTEM TOOLS",       760, 500,   600, 400,  DESK_FS_BIT_IMMERSIVE,      1, 11, 0 },
};
static int g_launch_order[N_BUILTIN_APPS];
static int g_dock_order[DOCK_APP_MAX];
static int g_dock_count;
static const char *const g_app_labels[N_BUILTIN_APPS] = {
    "Terminal", "Files", "Tasks", "Settings", "Notes", "Calculator",
    "Editor", "About", "System Tools"
};
/* hpdesk HEPU_APP_LIST 同源图标映射（顺序与本表一致）。 */
static const uint32_t *const g_app_icons[N_BUILTIN_APPS] = {
    hs_ico_menu_bar, hs_ico_home_v2, hs_ico_clock,
    hs_ico_settings, hs_ico_doc_list, hs_ico_add,
    hs_ico_read, hs_ico_person, hs_ico_slider
};
static const char *const g_app_paths[N_BUILTIN_APPS] = {
    "/bin/terminal_gui.elf", "/bin/files_gui.elf", "/bin/tasks_gui.elf",
    "/bin/settings_gui.elf", "/bin/notes_gui.elf", "/bin/calculator_gui.elf",
    "/bin/editor_gui.elf", "/bin/about_gui.elf", "/bin/systools_gui.elf"
};

static const desk_app_spec_t *app_spec_by_idx(int idx)
{
    for (int i = 0; i < N_BUILTIN_APPS; i++)
        if (g_app_specs[i].app_idx == idx) return &g_app_specs[i];
    return 0;
}

static const desk_app_spec_t *app_spec_by_title(const char *title)
{
    if (!title) return 0;
    for (int i = 0; i < N_BUILTIN_APPS; i++)
        if (strcmp(title, g_app_specs[i].title) == 0) return &g_app_specs[i];
    return 0;
}

static int app_ordinal_at(int ord)
{
    if (ord >= 0 && ord < N_BUILTIN_APPS) return g_launch_order[ord];
    return ord;   /* 外部应用在有序表尾部按注册顺序追加 */
}

static void app_spec_init(void)
{
    for (int i = 0; i < N_BUILTIN_APPS; i++)
        g_launch_order[i] = g_app_specs[i].app_idx;
    for (int i = 1; i < N_BUILTIN_APPS; i++) {
        int v = g_launch_order[i];
        const desk_app_spec_t *sv = app_spec_by_idx(v);
        int j = i - 1;
        while (j >= 0) {
            const desk_app_spec_t *sj = app_spec_by_idx(g_launch_order[j]);
            if (sj->launcher_rank <= sv->launcher_rank) break;
            g_launch_order[j + 1] = g_launch_order[j];
            j--;
        }
        g_launch_order[j + 1] = v;
    }
    g_dock_count = 0;
    for (int i = 0; i < N_BUILTIN_APPS; i++) {
        const desk_app_spec_t *sp = &g_app_specs[i];
        if (sp->dock_rank <= 0) continue;
        int j = g_dock_count++;
        while (j > 0) {
            const desk_app_spec_t *pj = app_spec_by_idx(g_dock_order[j - 1]);
            if (pj->dock_rank <= sp->dock_rank) break;
            g_dock_order[j] = g_dock_order[j - 1];
            j--;
        }
        g_dock_order[j] = sp->app_idx;
    }
    printf("[DESK-SHELL] app specs n=%d launcher_order=", N_BUILTIN_APPS);
    for (int i = 0; i < N_BUILTIN_APPS; i++)
        printf("%s%d", i ? "," : "", g_launch_order[i]);
    printf(" dock_order=");
    for (int i = 0; i < g_dock_count; i++)
        printf("%s%d", i ? "," : "", g_dock_order[i]);
    printf(" dock_count=%d\n", g_dock_count);
}
static ext_app_t g_ext[MAX_EXT_APPS];
static int g_ext_count;
static char g_ext_err[128];
static char g_ext_err_seen[128];
static int g_sidebar_open;
static int g_side_tab; /* 0=apps, 1=weather */
/* S3e-1: Settings -> Panels 真实开关（/data/k2_panel_*，0/1 单字节，默认全开）。
 * desk_shell 每 16 tick 轮询；关闭后对应组件不绘制且不参与命中。 */
static int g_panel_sidebar = 1;
static int g_panel_weather = 1;
static int g_panel_clock = 1;
static int g_panel_widgets = 1;
static int g_panel_taskbar = 1;
static int g_panel_wsdots = 1;
/* P1-1/P2-3: F3 + Settings->Panels 的 DYNAMIC ISLAND 开关（仅隐藏顶栏时钟岛）。 */
static int g_panel_island = 1;
#define PANEL_ISLAND_PATH "/data/k2_panel_island"
/* P2-3: Settings->Panels 的 CONTROL CENTER 开关（隐藏顶栏齿轮入口）。 */
static int g_panel_cc = 1;
#define PANEL_CC_PATH "/data/k2_panel_control_center"
/* S3e-3: Dock 尺寸索引（0..N-1）与像素值；/data/k2_dock_width|height|icon 单字节索引。 */
static int g_dock_cfg_idx[3] = {2, 1, 2};
static int g_dock_w = 400, g_dock_h = 64, g_dock_icon = 44;
static const char *const g_dock_cfg_paths[3] = {
    "/data/k2_dock_width", "/data/k2_dock_height", "/data/k2_dock_icon"
};
static const int g_dock_w_opts[5] = {320, 360, 400, 440, 480};
static const int g_dock_h_opts[4] = {56, 64, 72, 80};
static const int g_dock_i_opts[4] = {36, 40, 44, 48};
static const char *const g_panel_paths[6] = {
    "/data/k2_panel_sidebar", "/data/k2_panel_weather",
    "/data/k2_panel_clock", "/data/k2_panel_widgets",
    "/data/k2_panel_taskbar", "/data/k2_panel_wsdots"
};
static int g_side_scroll; /* Apps 网格可见行起点（0..rows-5） */
static int g_launcher_open;
static char g_launcher_query[LAUNCH_QUERY_MAX];
static int g_launcher_sel = -1;
static int g_launcher_scroll;
static void sidebar_set_open(int v);

typedef struct {
    uint32_t topbar, topfg, side, sidefg, sidemuted, sideborder;
    uint32_t accent, tile, tilehot, tileglyph;
    uint32_t window, title, titleunf, border, text, muted, btn, btnhot;
    uint32_t err, ok, shadow, bg;
} desk_pal_t;
static desk_pal_t g_pal;
/* S3c-2b: 壁纸缓存改为运行时按最大模式 brk 分配。
 * 静态 1600x1200 数组会把 udesk64.elf 的 PT_LOAD MemSiz 推过内核
 * ELF64_MAX_LOADSZ(16 MiB)；动态分配保持 ELF < 16 MiB，缓存容量仍覆盖 1600x1200。 */
static uint32_t *g_bg_cache;
static int g_bg_cache_cap_px;
static int g_bg_cache_theme = -1;
static int g_bg_cache_wp = -1;
static int g_bg_cache_layout = -1;
static uint32_t g_bg_cache_bg;
static int g_bg_cache_w, g_bg_cache_h;
static uint32_t g_wp_fade_buf[WP_FADE_W * WP_FADE_H];
static int g_wp_fade_left, g_wp_fade_sw, g_wp_fade_sh;
/* S3c-2a: 高级配色配置 + AUTO 取色解析结果（与 /data/k2_colors.* 同步）。 */
static hui_color_cfg_t g_color_cfg = { HUI_COLOR_ACCENT_THEME, HUI_COLOR_BG_THEME };
static uint32_t g_color_auto_rgb;
static int g_color_inited;
static int g_color_seen_theme = -1, g_color_seen_wp = -1, g_color_seen_layout = -1;
/* Settings 点背景色块会先后写 k2_colors.conf 与 k2_wallpaper；SMP2 下合成器可能
 * 恰好在两次写入之间轮询。检测到配色/壁纸变化后暂缓 3 tick 再重绘，让同一次
 * 操作的多文件落盘合并成一帧，避免旧底色 SOLID 闪一帧并重放淡入。 */
static int g_color_settle;
static int g_auto_logged;
static const char *const g_wp_names[6] = {
    "DEFAULT", "WARM", "SANTORINI", "DUSK", "OCEAN", "SOLID"
};
static const char *const g_wp_png_paths[3] = {
    "/usr/share/wallpapers/wallpaper.png",
    "/usr/share/wallpapers/wallpaper-1.png",
    "/usr/share/wallpapers/wallpaper-2.png"
};
/* P2-1b: JPEG 壁纸路径；同编号 .jpg 存在时优先于 PNG（当前 wallpaper-2.jpg 随镜像发布）。 */
static const char *const g_wp_jpg_paths[3] = {
    "/usr/share/wallpapers/wallpaper.jpg",
    "/usr/share/wallpapers/wallpaper-1.jpg",
    "/usr/share/wallpapers/wallpaper-2.jpg"
};
static const char *const g_wp_layout_names[5] = {
    "FILL", "FIT", "STRETCH", "TILE", "CENTER"
};
static const char *const g_topbar_names[3] = {"FULL", "COMPACT", "HIDDEN"};
static int read_topbar_mode(void);
static int topbar_inset(void);
static uint64_t g_now_sec;
static int g_clock_minute = -1;

static void msleep(uint32_t ms) { syscall1(SYS_SLEEP, (uint64_t)ms); }

static void append_str(char *dst, int *pos, int max, const char *s)
{
    while (s && *s && *pos < max - 1) dst[(*pos)++] = *s++;
    dst[*pos] = 0;
}

static void append_int(char *dst, int *pos, int max, int v)
{
    char b[16];
    itoa(v, b, 10);
    append_str(dst, pos, max, b);
}

static void write_digit_file(const char *path, int v)
{
    char b[2];
    b[0] = (char)('0' + v);
    b[1] = 0;
    int fd = open(path, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        write(fd, b, 1);
        close(fd);
    }
}

static void write_small_file(const char *path, const char *s)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)path);
    int fd = open(path, O_WRONLY | O_CREAT);
    if (fd < 0) return;
    write(fd, s, strlen(s));
    close(fd);
}

static void publish_pid(void)
{
    char buf[16];
    itoa(getpid(), buf, 10);
    write_small_file(HDESK_PATH_PID, buf);
    write_small_file(HDESK_PATH_PID_DATA, buf);
}

/* -------------------------------------------------------------------------
 * 启动器：在 FB_ACQUIRE 之前 fork，不持有 LFB；父进程通过管道发路径，
 * 启动器 fork+exec 出真正 GUI 应用。应用不继承 compositor 的 LFB 映射。
 * ----------------------------------------------------------------------- */
static void launcher_loop(int rfd)
{
    /* 非阻塞读 + 周期 waitpid 回收：启动器每 fork 一个 GUI 应用都要收尸，
     * 否则反复开关窗口会在启动器下累积僵尸进程。空管道返回 EAGAIN，
     * 写端关闭（桌面退出）才返回 0。 */
    (void)syscall3(SYS_FCNTL, (uint64_t)rfd, 4, 0x800);
    for (;;) {
        int wst = 0;
        while (waitpid(-1, &wst, 1) > 0) { }
        unsigned char len = 0;
        int n = read(rfd, &len, 1);
        if (n < 0) {
            msleep(5);
            continue;
        }
        if (n == 0) exit(0);
        if (len == 0 || len >= LAUNCH_CMD_MAX) continue;
        char path[LAUNCH_CMD_MAX];
        int got = 0;
        while (got < (int)len) {
            int r = read(rfd, path + got, (size_t)((int)len - got));
            if (r <= 0) break;
            got += r;
        }
        if (got != (int)len) continue;
        path[len] = 0;
        /* D2: payload may carry extra argv separated by '\n'
         * (e.g. "/bin/hepu-runapp.elf\n<app_id>"); argv[0] is the target. */
        char *argv[5];
        int argc = 0;
        char *sp = path;
        while (argc < 4) {
            argv[argc++] = sp;
            char *nl = strchr(sp, '\n');
            if (!nl) break;
            *nl = 0;
            sp = nl + 1;
        }
        argv[argc] = 0;
        int pid = fork();
        if (pid < 0) {
            printf("[DESK-SHELL] FAIL launcher fork target=%s\n", path);
            continue;
        }
        if (pid == 0) {
            char *envp[1];
            envp[0] = 0;
            execve(argv[0], argv, envp);
            printf("[DESK-SHELL] FAIL execve %s\n", argv[0]);
            exit(127);
        }
        printf("[DESK-SHELL] launch pid=%d target=%s%s%s\n", pid, argv[0],
               argc > 1 ? " arg=" : "", argc > 1 ? argv[1] : "");
    }
}

static int spawn_launcher(void)
{
    int fds[2];
    memset(fds, 0, sizeof(fds));
    if ((int)syscall1(SYS_PIPE, (uint64_t)(uintptr_t)fds) != 0
        || fds[0] < 3 || fds[1] < 3) {
        printf("[DESK-SHELL] FAIL pipe for launcher\n");
        return -1;
    }
    int pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        printf("[DESK-SHELL] FAIL fork launcher\n");
        return -1;
    }
    if (pid == 0) {
        close(fds[1]);
        launcher_loop(fds[0]);
        exit(0);
    }
    close(fds[0]);
    g_fd_launch = fds[1];
    printf("[DESK-SHELL] launcher pid=%d\n", pid);
    return pid;
}

static void launch_cmd(const char *path, const char *arg)
{
    if (g_fd_launch < 0 || !path || !path[0]) return;
    int plen = (int)strlen(path);
    int alen = arg ? (int)strlen(arg) : 0;
    int len = plen + (arg ? 1 + alen : 0);
    if (plen <= 0 || len < plen || len >= LAUNCH_CMD_MAX) return;
    char buf[LAUNCH_CMD_MAX];
    int pos = 0;
    for (int i = 0; i < plen; i++) buf[pos++] = path[i];
    if (arg) {
        buf[pos++] = '\n';
        for (int i = 0; i < alen; i++) buf[pos++] = arg[i];
    }
    unsigned char l = (unsigned char)len;
    write(g_fd_launch, &l, 1);
    write(g_fd_launch, buf, (size_t)len);
    printf("[DESK-SHELL] launch request %s%s%s\n", path, arg ? " " : "", arg ? arg : "");
}

/* S2f: 内置系统应用单实例。启动请求到达时若已有对应窗口，切换工作区、
 * 还原最小化并置顶聚焦，而不是再 fork 一个同名进程。不能只靠窗口连入时
 * 拒绝，因为双击启动器可能在窗口 CONNECT 之前连发两次 launch。 */
static const char *builtin_title_for_path(const char *path)
{
    if (!path) return 0;
    for (int i = 0; i < N_BUILTIN_APPS; i++) {
        if (strcmp(path, g_app_paths[i]) == 0) {
            const desk_app_spec_t *sp = app_spec_by_idx(i);
            return sp ? sp->title : 0;
        }
    }
    return 0;
}

static int title_is_builtin(const char *title)
{
    return app_spec_by_title(title) != 0;
}

static void switch_workspace(int ws);
static void raise_win(int idx);

static int focus_existing_builtin(const char *path)
{
    const char *want = builtin_title_for_path(path);
    if (!want) return 0;
    for (int i = g_nwin - 1; i >= 0; i--) {
        if (!g_wins[i].used || strcmp(g_wins[i].title, want) != 0) continue;
        int wid = g_wins[i].win_id;
        g_wins[i].minimized = 0;
        g_wins[i].sd_hidden = 0;
        if (g_wins[i].ws != g_ws) switch_workspace(g_wins[i].ws);
        raise_win(i);
        printf("[DESK-SHELL] focus-existing app=%s win=%d (single-instance)\n",
               want, wid);
        g_redraw = 1;
        return 1;
    }
    return 0;
}

static void launch_app(const char *path)
{
    if (focus_existing_builtin(path)) return;
    launch_cmd(path, 0);
}

/* -------------------------------------------------------------------------
 * D2: /data/apps/registry.tsv external apps (9 columns; col 9 requires).
 * Reloaded periodically; any add/remove refreshes the right-side panel.
 * ----------------------------------------------------------------------- */
static int ext_list_equal(const ext_app_t *a, int an, const ext_app_t *b, int bn)
{
    if (an != bn) return 0;
    for (int i = 0; i < an; i++) {
        if (strcmp(a[i].app_id, b[i].app_id)) return 0;
        if (strcmp(a[i].name, b[i].name)) return 0;
        if (strcmp(a[i].runtime, b[i].runtime)) return 0;
        if (strcmp(a[i].session, b[i].session)) return 0;
        if (strcmp(a[i].requires, b[i].requires)) return 0;
    }
    return 1;
}

static void ext_copy_field(char *dst, size_t cap, const char *src, size_t n)
{
    size_t o = 0;
    while (n && (*src == ' ' || *src == '\t')) { src++; n--; }
    while (n && (src[n - 1] == ' ' || src[n - 1] == '\t')) n--;
    while (o + 1 < cap && o < n) {
        unsigned char c = (unsigned char)src[o];
        dst[o] = (c >= 32 && c < 127) ? (char)c : '?';
        o++;
    }
    dst[o] = 0;
}

static void reload_ext_apps(void)
{
    static char buf[16384];
    static ext_app_t next[MAX_EXT_APPS];
    int next_n = 0;
    int fd = open("/data/apps/registry.tsv", 0);
    if (fd >= 0) {
        int total = 0;
        for (;;) {
            int n = read(fd, buf + total, (size_t)((int)sizeof(buf) - 1 - total));
            if (n <= 0) break;
            total += n;
            if (total >= (int)sizeof(buf) - 1) break;
        }
        close(fd);
        buf[total] = 0;
        char *p = buf;
        while (*p && next_n < MAX_EXT_APPS) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            if (p[0] && p[0] != '#') {
                char *cols[9];
                int nc = 0;
                char *q = p;
                while (nc < 9) {
                    cols[nc++] = q;
                    char *tab = strchr(q, '\t');
                    if (!tab) break;
                    *tab = 0;
                    q = tab + 1;
                }
                if (nc >= 7 && cols[0][0] && cols[5][0] == '/') {
                    ext_app_t *e = &next[next_n];
                    memset(e, 0, sizeof(*e));
                    ext_copy_field(e->app_id, sizeof(e->app_id), cols[0], strlen(cols[0]));
                    ext_copy_field(e->name, sizeof(e->name), cols[1], strlen(cols[1]));
                    if (!e->name[0]) {
                        for (int k = 0; e->app_id[k] && k < (int)sizeof(e->name) - 1; k++)
                            e->name[k] = e->app_id[k];
                        e->name[sizeof(e->name) - 1] = 0;
                    }
                    ext_copy_field(e->runtime, sizeof(e->runtime), cols[3], strlen(cols[3]));
                    ext_copy_field(e->session, sizeof(e->session), cols[4], strlen(cols[4]));
                    if (nc >= 9) ext_copy_field(e->requires, sizeof(e->requires), cols[8], strlen(cols[8]));
                    if (e->app_id[0]) next_n++;
                }
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    if (!ext_list_equal(g_ext, g_ext_count, next, next_n)) {
        memcpy(g_ext, next, (size_t)next_n * sizeof(ext_app_t));
        g_ext_count = next_n;
        g_redraw = 1;
        printf("[DESK-SHELL] registry apps=%d\n", g_ext_count);
        for (int i = 0; i < g_ext_count; i++)
            printf("[DESK-SHELL] ext[%d] id=%s name=%s %s/%s\n",
                   i, g_ext[i].app_id, g_ext[i].name, g_ext[i].runtime, g_ext[i].session);
    }
}

static int tile_count(void)
{
    return N_BUILTIN_APPS + g_ext_count;
}

static int ui_clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int ui_bar_h(void) { return ui_clamp(g_ui_cfg.bar_height, 24, 64); }
static int ui_radius(void) { return ui_clamp(g_ui_cfg.corner_radius, 4, 28); }
static int ui_font_small(void) { return ui_clamp(g_ui_cfg.font_small, 8, 18); }
static int ui_font_normal(void) { return ui_clamp(g_ui_cfg.font_normal, 10, 24); }
static int ui_font_large(void) { return ui_clamp(g_ui_cfg.font_large, 12, 30); }
static int dock_margin_bottom(void) { return ui_clamp(g_ui_cfg.dock_margin_bottom, 0, 60); }

static int sidebar_x(void)
{
    int x = g_ui_cfg.sidebar_x;
    int maxx = (int)g_fw - 160;
    if (maxx < 0) maxx = 0;
    return ui_clamp(x, 0, maxx);
}
static int sidebar_y(void)
{
    int maxy = (int)g_fh - 120;
    if (maxy < 0) maxy = 0;
    return ui_clamp(g_ui_cfg.sidebar_y, 0, maxy);
}
static int sidebar_w(void)
{
    int w = ui_clamp(g_ui_cfg.sidebar_width, 160, 640);
    int maxw = (int)g_fw - sidebar_x() - 8;
    if (maxw < 160) maxw = 160;
    if (w > maxw) w = maxw;
    return w;
}
static int sidebar_rows(void)
{
    return (tile_count() + APP_COLS - 1) / APP_COLS;
}

/* S3c-2c: 高倍率（逻辑视口 <420 高）时侧栏压缩为最多 3 可见行/小图标，
 * 面板高度始终钳在逻辑屏内；P3 起 x/y/w/h 由 config.hsqml UI 键驱动。 */
static int sidebar_compact(void) { return (int)g_fh < 420; }
static int sidebar_h(void)
{
    int maxh = (int)g_fh - sidebar_y() - 4;
    if (maxh < 120) maxh = 120;
    int h = ui_clamp(g_ui_cfg.sidebar_height, 120, 900);
    return h < maxh ? h : maxh;
}
static int sidebar_cell_h(void)
{
    if (!sidebar_compact()) return APP_CELL_H;
    int avail = sidebar_h() - 58 - 8;
    int h = avail / 3;
    if (h > 88) h = 88;
    if (h < 56) h = 56;
    return h;
}
static int sidebar_vis_rows(void)
{
    int max_rows = APP_ROWS;
    if (sidebar_compact()) {
        max_rows = 3;
    } else {
        int fit = (sidebar_h() - APP_GRID_Y - 8) / APP_CELL_H;
        if (fit < 1) fit = 1;
        if (fit < max_rows) max_rows = fit;
    }
    return max_rows;
}
static int sidebar_grid_x(void) { return sidebar_compact() ? 16 : APP_GRID_X; }
static int sidebar_grid_y(void) { return sidebar_compact() ? 58 : APP_GRID_Y; }
static int sidebar_cell_w(void)
{
    return sidebar_compact() ? (sidebar_w() - 32) / APP_COLS : APP_CELL_W;
}
static int sidebar_icon_sz(void)
{
    if (!sidebar_compact()) return APP_ICON_SZ;
    return sidebar_cell_h() < 76 ? 34 : 42;
}

static int sidebar_max_scroll(void)
{
    int m = sidebar_rows() - sidebar_vis_rows();
    return m > 0 ? m : 0;
}

static void sidebar_clamp_scroll(void)
{
    int m = sidebar_max_scroll();
    if (g_side_scroll > m) g_side_scroll = m;
    if (g_side_scroll < 0) g_side_scroll = 0;
}

/* 可见槽位 0..11（普通 4 行 / 紧凑 3 行 x 3 列）；逻辑下标 = scroll*3 + slot。 */
static void sidebar_slot_rect(int slot, int *x, int *y, int *w, int *h)
{
    int col = slot % APP_COLS;
    int row = slot / APP_COLS;
    int cw = sidebar_cell_w(), ch = sidebar_cell_h();
    if (x) *x = sidebar_x() + sidebar_grid_x() + col * cw;
    if (y) *y = sidebar_y() + sidebar_grid_y() + row * ch;
    if (w) *w = cw;
    if (h) *h = ch;
}

static int sidebar_tile_at(int x, int y)
{
    if (!g_sidebar_open || g_side_tab != 0) return -1;
    int n = tile_count();
    int slots = APP_COLS * sidebar_vis_rows();
    for (int slot = 0; slot < slots; slot++) {
        int pos = g_side_scroll * APP_COLS + slot;
        if (pos >= n) break;
        int cx, cy, cw, ch;
        sidebar_slot_rect(slot, &cx, &cy, &cw, &ch);
        if (x >= cx && x < cx + cw && y >= cy && y < cy + ch)
            return app_ordinal_at(pos);
    }
    return -1;
}

/* 侧栏滚动条：总行数超出可见行时显示在右侧；点击轨道定位。 */
static int sidebar_sb_x(void) { return sidebar_x() + sidebar_w() - 10; }
static int sidebar_sb_y(void) { return sidebar_y() + (sidebar_compact() ? 46 : 84); }
static int sidebar_sb_h(void) { return sidebar_h() - (sidebar_compact() ? 54 : 102); }

static int sidebar_scrollbar_hit(int x, int y)
{
    if (!g_sidebar_open || g_side_tab != 0) return 0;
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) return 0;
    int sby = sidebar_sb_y(), sbh = sidebar_sb_h();
    return x >= sidebar_sb_x() - 8 && x < sidebar_sb_x() + 10 &&
           y >= sby && y < sby + sbh;
}

static void sidebar_scroll_to_y(int y)
{
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) { g_side_scroll = 0; return; }
    int sby = sidebar_sb_y(), sbh = sidebar_sb_h();
    int rel = y - sby;
    if (rel < 0) rel = 0;
    if (rel > sbh) rel = sbh;
    int v = (rel * maxs + sbh / 2) / sbh;
    if (v < 0) v = 0;
    if (v > maxs) v = maxs;
    g_side_scroll = v;
}

static int sidebar_key_scroll(int key)
{
    if (!g_sidebar_open || g_side_tab != 0) return 0;
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) return 0;
    int old = g_side_scroll;
    if (key == 0x90) g_side_scroll--;        /* UP */
    else if (key == 0x91) g_side_scroll++;   /* DOWN */
    else if (key == 0x94) g_side_scroll -= APP_ROWS; /* PGUP */
    else if (key == 0x95) g_side_scroll += APP_ROWS; /* PGDN */
    else return 0;
    sidebar_clamp_scroll();
    return g_side_scroll != old;
}

/* P2-2 / OPEN-DESK-WHEEL-01: 侧栏 Apps 网格滚轮，正=上滚（减小行起点）。 */
static int sidebar_wheel_scroll(int wheel)
{
    if (!g_sidebar_open || g_side_tab != 0) return 0;
    int maxs = sidebar_max_scroll();
    if (maxs <= 0) return 0;
    int old = g_side_scroll;
    g_side_scroll -= wheel;
    sidebar_clamp_scroll();
    return g_side_scroll != old;
}

static void launch_ext_app(int idx)
{
    if (idx < 0 || idx >= g_ext_count) return;
    printf("[DESK-SHELL] external app clicked id=%s\n", g_ext[idx].app_id);
    launch_cmd("/bin/hepu-runapp.elf", g_ext[idx].app_id);
}

static void poll_runapp_error(void)
{
    int fd = open(EXT_ERR_PATH, 0);
    if (fd < 0) return;
    char buf[128];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)EXT_ERR_PATH);
    if (n <= 0) return;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
    if (n <= 0) return;
    buf[n] = 0;
    if (!strcmp(buf, g_ext_err_seen)) return;
    int o = 0;
    while (buf[o] && o < (int)sizeof(g_ext_err_seen) - 1) {
        unsigned char c = (unsigned char)buf[o];
        g_ext_err[o] = (c >= 32 && c < 127) ? (char)c : '?';
        g_ext_err_seen[o] = g_ext_err[o];
        o++;
    }
    g_ext_err[o] = 0;
    g_ext_err_seen[o] = 0;
    printf("[DESK-SHELL] runapp error: %s\n", g_ext_err);
    g_redraw = 1;
}

/* -------------------------------------------------------------------------
 * 窗口表：0 是底层，g_nwin-1 是最上层。工作区只显示/命中当前 g_ws 的窗口。
 * ----------------------------------------------------------------------- */
static int win_on_cur_ws(const shell_win_t *w)
{
    return w && w->used && w->ws == g_ws;
}

static int win_hidden(const shell_win_t *w)
{
    return w->minimized || w->layout_hidden;
}

static int count_ws_wins(void)
{
    int n = 0;
    for (int i = 0; i < g_nwin; i++)
        if (win_on_cur_ws(&g_wins[i])) n++;
    return n;
}

/* 第 chip 个任务栏 chip 对应 g_wins 下标（按底层→顶层顺序）。 */
static int ws_chip_to_idx(int chip)
{
    int k = 0;
    for (int i = 0; i < g_nwin; i++) {
        if (!win_on_cur_ws(&g_wins[i])) continue;
        if (k == chip) return i;
        k++;
    }
    return -1;
}

static int find_win_by_pid(int pid)
{
    for (int i = 0; i < g_nwin; i++)
        if (g_wins[i].app_pid == pid) return i;
    return -1;
}

static int find_win_by_id(int id)
{
    for (int i = 0; i < g_nwin; i++)
        if (g_wins[i].win_id == id) return i;
    return -1;
}

static int top_visible_win(void)
{
    for (int i = g_nwin - 1; i >= 0; i--)
        if (win_on_cur_ws(&g_wins[i]) && !win_hidden(&g_wins[i])) return i;
    return -1;
}

static void bring_to_top_raw(int idx)
{
    if (idx < 0 || idx >= g_nwin || idx == g_nwin - 1) return;
    shell_win_t t = g_wins[idx];
    for (int i = idx; i < g_nwin - 1; i++) g_wins[i] = g_wins[i + 1];
    g_wins[g_nwin - 1] = t;
}

static void raise_win(int idx)
{
    if (idx < 0 || idx >= g_nwin) return;
    int wid = g_wins[idx].win_id;
    bring_to_top_raw(idx);
    if (g_wins[g_nwin - 1].ws == g_ws) g_focus_id[g_ws] = wid;
    /* P2-2: SINGLE/TAB 以焦点决定唯一可见窗；焦点变化后立即重排/换页。 */
    if (g_ws_layout[g_ws] == LAYOUT_SINGLE || g_ws_layout[g_ws] == LAYOUT_TAB)
        layout_apply_ws(g_ws);
}

static void ctx_close(int reason, int log_it);

static void remove_win(int idx)
{
    if (idx < 0 || idx >= g_nwin) return;
    int removed_id = g_wins[idx].win_id;
    int shm_id = g_wins[idx].shm_id;
    if (shm_id > 0) (void)syscall1(SYS_SHM_RELEASE, (uint64_t)shm_id);
    for (int i = idx; i < g_nwin - 1; i++) g_wins[i] = g_wins[i + 1];
    g_nwin--;
    memset(&g_wins[g_nwin], 0, sizeof(g_wins[g_nwin]));
    if (g_drag_id == removed_id) { g_drag_id = 0; g_snap_preview = 0; }
    if (g_resize_id == removed_id) g_resize_id = 0;
    if (g_ctx.open && g_ctx.kind == 1 && g_ctx.target_win == removed_id)
        ctx_close(0, 0);
    if (g_sw_open) g_sw_open = 0;
    if (g_ws_layout[g_ws] != LAYOUT_FLOATING) layout_apply_ws(g_ws);
    g_redraw = 1;
}

static void prune_dead_windows(void)
{
    if (g_nwin <= 0) return;
    hepu_task_info_t tasks[HEPU_TASK_MAX];
    int n = (int)syscall2(SYS_TASK_SNAPSHOT, (uint64_t)(uintptr_t)tasks, HEPU_TASK_MAX);
    if (n <= 0) return;
    for (int i = g_nwin - 1; i >= 0; i--) {
        int pid = g_wins[i].app_pid;
        if (pid <= 0) continue;
        int alive = 0;
        for (int k = 0; k < n; k++) {
            if (tasks[k].pid == pid) { alive = 1; break; }
        }
        if (!alive) {
            int wid = g_wins[i].win_id;
            printf("[DESK-SHELL] window owner gone app_pid=%d win=%d (pruned)\n", pid, wid);
            remove_win(i);
        }
    }
}

static int win_contains(const shell_win_t *w, int x, int y)
{
    if (!win_on_cur_ws(w) || win_hidden(w)) return 0;
    if (w->fullscreen)
        return x >= 0 && y >= 0 && x < (int)g_fw && y < (int)g_fh;
    return x >= w->x && y >= w->y &&
           x < w->x + w->w && y < w->y + w->h + HDESK_TITLE_H;
}

static int hit_window(int x, int y)
{
    for (int i = g_nwin - 1; i >= 0; i--)
        if (win_contains(&g_wins[i], x, y)) return i;
    return -1;
}

/* 工作区可用区域：顶栏下方到（收起态）任务栏上方，留 6px 间隙。
 * 2026-12-28：任务栏收起态贴底（100% 下 sy=fh-56），不再常驻预留给
 * Dock 展开的 106px 空带；Dock 悬停展开时任务栏再临时上移让位。 */
static void taskbar_base_metrics(int *sx, int *sy, int *sw, int *sh, int *chipw);
static int work_top(void) { return topbar_inset() + 4; }
static int work_bottom(void)
{
    int b = (int)g_fh - TASKBAR_H - 20;
    if (g_panel_taskbar) {
        int sx, sy, sw, sh;
        taskbar_base_metrics(&sx, &sy, &sw, &sh, 0);
        if (sy - 6 < b) b = sy - 6;
    }
    return b;
}

static void clamp_win(shell_win_t *w)
{
    if (w->maximized || w->snapped || w->fullscreen) return;
    int max_x = (int)g_fw - w->w - 4;
    int top = work_top();
    int max_y = work_bottom() - (w->h + HDESK_TITLE_H);
    if (max_x < 4) max_x = 4;
    if (max_y < top) max_y = top;
    if (w->x < 4) w->x = 4;
    if (w->x > max_x) w->x = max_x;
    if (w->y < top) w->y = top;
    if (w->y > max_y) w->y = max_y;
}

static int in_rect(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

/* 窗口边缘缩放命中带：6px 内侧抓取 + 3px 外侧容错，右上按钮区不做顶边缩放。 */
static int win_edge_flags(const shell_win_t *w, int x, int y)
{
    if (!win_on_cur_ws(w) || win_hidden(w) || w->fullscreen ||
        w->maximized || w->snapped) return 0;
    int edge = 6;
    int rgt = w->x + w->w;
    int bot = w->y + w->h + HDESK_TITLE_H;
    if (x < w->x - 3 || x > rgt + 3 || y < w->y - 3 || y > bot + 3) return 0;
    int f = 0;
    if (x <= w->x + edge) f |= 1;                 /* 左 */
    if (x >= rgt - edge) f |= 2;                  /* 右 */
    if (y <= w->y + edge) {                       /* 上：避开三个标题按钮 */
        if (x < rgt - 82) f |= 4;
    }
    if (y >= bot - edge) f |= 8;                  /* 下 */
    return f;
}

static int hit_resize_edge(int x, int y, int *out_flags)
{
    for (int i = g_nwin - 1; i >= 0; i--) {
        int f = win_edge_flags(&g_wins[i], x, y);
        if (f) {
            if (out_flags) *out_flags = f;
            return i;
        }
    }
    return -1;
}

/* 拖拽贴靠/最大化目标矩形：mode 1=左半 2=右半 3=最大化。 */
static void snap_rect(int mode, int *rx, int *ry, int *rw, int *rh)
{
    int top = work_top();
    int wh = work_bottom() - top - HDESK_TITLE_H;
    if (mode == 1) {
        *rx = 4; *ry = top; *rw = (int)g_fw / 2 - 6; *rh = wh;
    } else if (mode == 2) {
        *rx = (int)g_fw / 2 + 2; *ry = top; *rw = (int)g_fw / 2 - 6; *rh = wh;
    } else {
        *rx = 6; *ry = top; *rw = (int)g_fw - 12; *rh = wh;
    }
    if (*rw < 120) *rw = 120;
    if (*rh < 80) *rh = 80;
}

/* 底部工作区指示条：9 枚胶囊，当前工作区加宽（hpdesk 语义）。
 * S3e-3: 保持在屏幕底边上方 5px（Dock 容器底边距 12px），展开时不会被
 * Dock 覆盖；点击命中区在 dock_visible_now 中排除，避免误触展开。 */
static void ws_dot_rect(int slot, int *rx, int *ry, int *rw, int *rh)
{
    int y = (int)g_fh - 11;
    int x = ((int)g_fw - (18 + (NUM_WS - 1) * 10)) / 2;
    for (int i = 0; i < slot; i++) x += (i == g_ws ? 18 : 6) + 4;
    *rx = x; *ry = y; *rw = (slot == g_ws) ? 18 : 6; *rh = 6;
}

static int hit_ws_dot(int x, int y)
{
    if (!g_panel_wsdots) return -1;
    for (int i = 0; i < NUM_WS; i++) {
        int dx, dy, dw, dh;
        ws_dot_rect(i, &dx, &dy, &dw, &dh);
        if (in_rect(x, y, dx - 2, dy - 5, dw + 4, dh + 10)) return i;
    }
    return -1;
}

static int hit_weather_card(int x, int y);

/* 2026-12-28 Dock 悬停展开：
 * - 收起时任务栏贴底，底部 60px 悬停带但排除收起态任务栏矩形（防误触/保证可点）；
 * - 一旦展开用 g_dock_open_state 锁存，光标进入 Dock 图标区（与收起任务栏矩形
 *   重叠）不会闪退；离开悬停带、移到工作区点/天气卡或侧栏打开时收起；
 * - 任务栏展开态上移让位由 taskbar_metrics() 按 dock_visible_now() 决定。 */
static int dock_visible_now(void)
{
    if (!g_panel_taskbar || g_sidebar_open) {
        g_dock_open_state = 0;
        return 0;
    }
    if (g_cursor_y <= (int)g_fh - DOCK_HOVER_ZONE) {
        g_dock_open_state = 0;
        return 0;
    }
    if (hit_ws_dot(g_cursor_x, g_cursor_y) >= 0) {
        g_dock_open_state = 0;
        return 0;
    }
    /* 200% 紧凑逻辑屏上 Dock 会与右下天气卡横向重叠；鼠标在天气卡上时不展开，
     * 移入卡片即收起 Dock，保证“更换”等控件鼠标可点。 */
    if (hit_weather_card(g_cursor_x, g_cursor_y)) {
        g_dock_open_state = 0;
        return 0;
    }
    if (!g_dock_open_state && count_ws_wins() > 0) {
        int sx, sy, sw, sh;
        taskbar_base_metrics(&sx, &sy, &sw, &sh, 0);
        if (in_rect(g_cursor_x, g_cursor_y, sx - 2, sy - 2, sw + 4, sh + 4)) {
            return 0;
        }
    }
    g_dock_open_state = 1;
    return 1;
}

static int dock_effective_icon(void)
{
    int n = g_dock_count > 0 ? g_dock_count : 1;
    int base = g_dock_icon;
    int fit = (g_dock_w - (n + 1) * 2) / n;
    if (fit < 16) fit = 16;
    if (base > fit) base = fit;
    if (base < 16) base = 16;
    return base;
}

static void dock_slot_cx(int i, int base, int spacing, int *cx)
{
    int dock_x = ((int)g_fw - g_dock_w) / 2;
    *cx = dock_x + spacing + i * (base + spacing) + base / 2;
}

static int dock_calc_extra(int cx, int base)
{
    int range = 110;
    int d = g_cursor_x - cx;
    if (d < 0) d = -d;
    if (d >= range) return 0;
    return (range - d) * (base / 2) / range;
}

static int dock_max_extra(int base, int spacing)
{
    int m = 0;
    for (int i = 0; i < g_dock_count; i++) {
        int cx;
        dock_slot_cx(i, base, spacing, &cx);
        int e = dock_calc_extra(cx, base);
        if (e > m) m = e;
    }
    return m;
}

/* 返回 g_app_paths 索引；-1 非 Dock 区域。Dock 可见时先于任务栏/窗口命中和绘制。 */
static int hit_dock(int x, int y)
{
    if (!dock_visible_now() || g_dock_count <= 0) return -1;
    int base = dock_effective_icon();
    int spacing = (g_dock_w - g_dock_count * base) / (g_dock_count + 1);
    if (spacing < 0) spacing = 0;
    int max_extra = dock_max_extra(base, spacing);
    int dock_h = g_dock_h + max_extra;
    int dock_y = (int)g_fh - dock_h - dock_margin_bottom();
    if (x < ((int)g_fw - g_dock_w) / 2 || x >= ((int)g_fw - g_dock_w) / 2 + g_dock_w)
        return -1;
    if (y < dock_y || y > (int)g_fh - dock_margin_bottom())
        return -1;
    int best = -1, best_dist = 0x7FFFFFFF;
    for (int i = 0; i < g_dock_count; i++) {
        int cx;
        dock_slot_cx(i, base, spacing, &cx);
        int d = x - cx;
        if (d < 0) d = -d;
        int sz = base + dock_calc_extra(cx, base);
        if (d <= sz / 2 && d < best_dist) { best = i; best_dist = d; }
    }
    return best >= 0 ? g_dock_order[best] : -2;
}

/* Taskbar appears only while current workspace has windows (hpdesk style).
 * 16 窗口时自动压缩 chip 宽度，不挤出屏幕。
 * 2026-12-28：收起态贴底（100% sy=fh-56，给 Dock 把手/工作区点留 24px 带；
 * 紧凑态 sy=fh-48 保持旧布局）；Dock 悬停展开时再临时上移到 Dock 之上。 */
static void taskbar_base_metrics(int *sx, int *sy, int *sw, int *sh, int *chipw)
{
    int n = count_ws_wins();
    int pad = 8, gap = 4;
    int avail = (int)g_fw - 2 * 180;
    if (avail < 360) avail = (int)g_fw - 24;
    int cw = 140;
    if (n > 0) {
        cw = (avail - pad * 2 - (n - 1) * gap) / n;
        if (cw > 140) cw = 140;
        if (cw < 28) cw = 28;
    }
    int total = pad * 2 + (n > 0 ? n * cw + (n - 1) * gap : 0);
    if (sx) *sx = ((int)g_fw - total) / 2;
    if (sy) *sy = (int)g_fh - ((int)g_fh >= 700 ? 56 : 48);
    if (sw) *sw = total;
    if (sh) *sh = 32;
    if (chipw) *chipw = cw;
}

static void taskbar_metrics(int *sx, int *sy, int *sw, int *sh, int *chipw)
{
    int bx, by, bw, bh, bcw;
    taskbar_base_metrics(&bx, &by, &bw, &bh, &bcw);
    int ly = (int)g_fh - dock_margin_bottom() - g_dock_h - g_dock_icon / 2 - 40;
    /* Dock 展开时任务栏临时上移；光标从 Dock 移到抬起的任务栏上时 Dock 收起，
     * 但任务栏保持在原位可点（否则会在光标下跳回底部导致点空），离开后回落。 */
    int lifted = g_panel_taskbar &&
                 (dock_visible_now() ||
                  (count_ws_wins() > 0 &&
                   in_rect(g_cursor_x, g_cursor_y, bx - 2, ly - 2, bw + 4, bh + 4)));
    if (sx) *sx = bx;
    if (sy) *sy = lifted ? ly : by;
    if (sw) *sw = bw;
    if (sh) *sh = bh;
    if (chipw) *chipw = bcw;
}

static int hit_taskbar(int x, int y)
{
    if (!g_panel_taskbar) return -1;
    if (count_ws_wins() <= 0) return -1;
    int sx, sy, sw, sh, cw;
    taskbar_metrics(&sx, &sy, &sw, &sh, &cw);
    if (y < sy || y >= sy + sh) return -1;
    int n = count_ws_wins();
    for (int i = 0; i < n; i++) {
        int bx = sx + 8 + i * (cw + 4);
        if (x >= bx && x < bx + cw) return ws_chip_to_idx(i);
    }
    return -1;
}


static void weather_card_geom(int *x, int *y, int *w, int *h)
{
    int fw = (int)g_fw, fh = (int)g_fh;
    int ww = ui_clamp(g_ui_cfg.weather_width, 96, 360);
    int hh = ui_clamp(g_ui_cfg.weather_height, 84, 260);
    if (ww > fw - 16) ww = fw > 16 ? fw - 16 : 96;
    if (hh > fh - 16) hh = fh > 16 ? fh - 16 : 84;
    int wx = fw - g_ui_cfg.weather_margin_right;
    int wy = fh - g_ui_cfg.weather_margin_bottom;
    if (wx < 8) wx = 8;
    if (wx + ww > fw - 8) wx = fw - 8 - ww;
    if (wx < 8) wx = 8;
    if (wy < 8) wy = 8;
    if (wy + hh > fh - 8) wy = fh - 8 - hh;
    if (wy < 8) wy = 8;
    if (x) *x = wx;
    if (y) *y = wy;
    if (w) *w = ww;
    if (h) *h = hh;
}

static int hit_weather_card(int x, int y)
{
    if (!g_panel_weather) return 0;
    int wx, wy, ww, hh;
    weather_card_geom(&wx, &wy, &ww, &hh);
    return in_rect(x, y, wx, wy, ww, hh);
}

/* S3e-1: 桌面系统组件卡片（右上下方，100% 176x124）。工作区数字可点击切区。 */
static void widget_card_geom(int *x, int *y, int *w, int *h)
{
    int cw = 176, ch = 168; /* S3e-4: 新增真实 VOLUME/NETWORK 两行 */
    *w = cw; *h = ch;
    *x = (int)g_fw - cw - 14;
    if (*x < 8) *x = 8;
    *y = topbar_inset() + 12;
}

static void widget_ws_rect(int slot, int *rx, int *ry, int *rw, int *rh)
{
    int wx, wy, ww, wh;
    widget_card_geom(&wx, &wy, &ww, &wh);
    int bw = 12, gap = 1;
    int x0 = wx + ww - 10 - (NUM_WS * bw + (NUM_WS - 1) * gap);
    int y0 = wy + 72;
    *rx = x0 + slot * (bw + gap); *ry = y0; *rw = bw; *rh = bw;
}

static int hit_widget_ws(int x, int y)
{
    if (!g_panel_widgets) return -1;
    for (int i = 0; i < NUM_WS; i++) {
        int rx, ry, rw, rh;
        widget_ws_rect(i, &rx, &ry, &rw, &rh);
        if (in_rect(x, y, rx, ry, rw, rh)) return i;
    }
    return -1;
}

/* -------------------------------------------------------------------------
 * IPC
 * ----------------------------------------------------------------------- */
static int send_wire(int target, const hdesk_wire_t *w)
{
    int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, (uint64_t)w->type,
                           (uint64_t)(uintptr_t)w, sizeof(hdesk_wire_t));
    if (rc == 0) return 0;
    for (int i = 0; i < 20; i++) {
        msleep(2);
        rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, (uint64_t)w->type,
                           (uint64_t)(uintptr_t)w, sizeof(hdesk_wire_t));
        if (rc == 0) return 0;
    }
    return -1;
}

static void send_event_to_win(shell_win_t *w, int kind, int code,
                              int x, int y, int buttons)
{
    if (!w || !w->used || w->app_pid <= 0) return;
    hdesk_wire_t m;
    memset(&m, 0, sizeof(m));
    m.type = HDESK_MSG_EVENT;
    m.win_id = (uint32_t)w->win_id;
    m.a = kind;
    m.b = code;
    m.c = x;
    m.d = y;
    m.e = buttons;
    /* 事件可丢弃但尽量发：队列满时重试 4 次，不阻塞合成主循环太久 */
    for (int i = 0; i < 4; i++) {
        int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)w->app_pid,
                               (uint64_t)HDESK_MSG_EVENT,
                               (uint64_t)(uintptr_t)&m, sizeof(m));
        if (rc == 0) return;
    }
}

/* P1-2: 关闭动作统一入口。Terminal 收到 HDESK_KEY_CLOSE 才退出，ESC 留给终端
 * 自己处理（不再直接退出）；其余应用保持旧 ESC=27 关闭路径。 */
static void send_close_to_win(shell_win_t *w)
{
    if (!w || !w->used) return;
    int code = 27;
    if (w->title[0] && strcmp(w->title, "TERMINAL") == 0) code = HDESK_KEY_CLOSE;
    send_event_to_win(w, HDESK_EV_KEY, code, 0, 0, 0);
}

static void send_text_to_win(shell_win_t *w, const char *utf8)
{
    if (!w || !w->used || w->app_pid <= 0 || !utf8 || !utf8[0]) return;
    hdesk_wire_t m;
    memset(&m, 0, sizeof(m));
    m.type = HDESK_MSG_EVENT;
    m.win_id = (uint32_t)w->win_id;
    m.a = HDESK_EV_TEXT;
    int n = 0;
    while (utf8[n] && n < (int)sizeof(m.title) - 1) {
        m.title[n] = utf8[n];
        n++;
    }
    m.title[n] = 0;
    for (int i = 0; i < 4; i++) {
        int rc = (int)syscall4(SYS_IPC_SEND, (uint64_t)w->app_pid,
                               (uint64_t)HDESK_MSG_EVENT,
                               (uint64_t)(uintptr_t)&m, sizeof(m));
        if (rc == 0) return;
    }
}

/* 原生 resize：仅对声明 HDESK_CAP_RESIZE 的应用，表面缓冲仍是连接时分配
 * 的整屏上限，只改可见 w/h 并通知应用重排；旧应用保持 surf_w/h 不变，
 * 仍由 blit_window 缩放，不会误用新 stride。 */
static void sync_window_surface(shell_win_t *w)
{
    if (!w || !w->used || !w->cap_resize) return;
    int cw = w->w, ch = w->h;
    if (cw < 1 || ch < 1) return;
    if (cw == w->surf_w && ch == w->surf_h) return;
    w->surf_w = cw;
    w->surf_h = ch;
    printf("[DESK-SHELL] resize-event win=%d content=%dx%d\n", w->win_id, cw, ch);
    send_event_to_win(w, HDESK_EV_RESIZE, 0, cw, ch, 0);
    g_redraw = 1;
}

/* ---- S3c-2c: 全局界面缩放（/data/k2_uiscale，100..200%）---- */
static int k2_ui_scale_read(void)
{
    int fd = open("/data/k2_uiscale", 0);
    if (fd < 0) return 100;
    char buf[16];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 100;
    buf[n] = 0;
    int v = 0, seen = 0;
    for (int i = 0; i < n; i++) {
        if (buf[i] >= '0' && buf[i] <= '9') { v = v * 10 + (buf[i] - '0'); seen = 1; }
        else if (seen) break;
    }
    if (!seen) return 100;
    if (v < 100) v = 100;
    if (v > 200) v = 200;
    return v;
}

/* P2-3: EDID 自动缩放策略（对齐 hpdesk）：仅在 AUTO 未被手动档位覆盖、
 * EDID 带物理尺寸且 DPI>200 时使用 150%，其余 100%。
 * 若 /data/k2_uiscale 已由旧版本写入而 _auto 不存在，视为手动覆盖，不篡改。 */
#define UI_SCALE_AUTO_PATH "/data/k2_uiscale_auto"
static int k2_ui_auto_enabled(void)
{
    int fd = open(UI_SCALE_AUTO_PATH, 0);
    if (fd >= 0) {
        char c = 0;
        int n = read(fd, &c, 1);
        close(fd);
        if (n == 1 && (c == '0' || c == '1')) return c == '1';
    }
    fd = open("/data/k2_uiscale", 0);
    if (fd >= 0) { close(fd); return 0; }
    return 1;
}
static int k2_display_auto_target_pct(void)
{
    hepu_display_info_t info;
    memset(&info, 0, sizeof(info));
    int64_t r = syscall2(SYS_DISPLAY, HEPU_DISPLAY_CMD_INFO,
                         (uint64_t)(uintptr_t)&info);
    if (r == 0 && info.abi == HEPU_DISPLAY_ABI && info.size == sizeof(info) &&
        info.edid_present && info.dpi > 200)
        return 150;
    return 100;
}
static void k2_ui_scale_write_file(int pct)
{
    char buf[16];
    int p = 0;
    itoa(pct, buf, 10);
    while (buf[p]) p++;
    buf[p++] = '\n';
    buf[p] = 0;
    write_small_file("/data/k2_uiscale", buf);
}
static void k2_ui_auto_apply(const char *why)
{
    if (!k2_ui_auto_enabled()) return;
    int target = k2_display_auto_target_pct();
    int cur = k2_ui_scale_read();
    if (cur != target) {
        k2_ui_scale_write_file(target);
        printf("[DESK-SHELL] ui_scale auto %s target=%d%% prev=%d%%\n", why, target, cur);
    } else {
        printf("[DESK-SHELL] ui_scale auto %s target=%d%% active\n", why, target);
    }
}

/* 由物理尺寸与缩放倍率推导逻辑界面尺寸，并同步两块绘制表面。 */
static void k2_apply_scale_geometry(void)
{
    if (g_ui_scale_pct < 100) g_ui_scale_pct = 100;
    if (g_ui_scale_pct > 200) g_ui_scale_pct = 200;
    g_fw = (uint32_t)(g_pw * 100 / g_ui_scale_pct);
    g_fh = (uint32_t)(g_ph * 100 / g_ui_scale_pct);
    if (g_fw < 80) g_fw = 80;
    if (g_fh < 60) g_fh = 60;
    g_surf.w = (int)g_fw;
    g_surf.h = (int)g_fh;
    g_surf.stride = (int)g_fstride;
    g_surf.ui_scale_pct = g_ui_scale_pct;
    g_fb_surf.px = (uint32_t *)(uintptr_t)g_fb;
    g_fb_surf.w = g_pw;
    g_fb_surf.h = g_ph;
    g_fb_surf.stride = (int)g_fstride;
    g_fb_surf.ui_scale_pct = 100;
}

/* ---- S3c-2b: 运行时分辨率（/data/k2_resolution + SYS_DISPLAY SET_MODE）---- */
static int fb_desc_refresh_from_kernel(void)
{
    hepu_fb_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    if ((int64_t)syscall1(SYS_FB_DESC, (uint64_t)(uintptr_t)&desc) < 0)
        return -1;
    if (!desc.width || !desc.height) return -1;
    g_pw = (int)desc.width;
    g_ph = (int)desc.height;
    g_fstride = g_fb_db_flag ? desc.width : desc.pitch / 4;
    k2_apply_scale_geometry();
    return 0;
}

static int k2_resolution_read(char *out, int cap)
{
    int fd = open(K2_RESOLUTION_PATH, 0);
    if (fd < 0) return 0;
    int n = read(fd, out, cap - 1);
    close(fd);
    if (n <= 0) return 0;
    out[n] = 0;
    return 1;
}

static int k2_resolution_parse(const char *s, int *ow, int *oh)
{
    if (!s) return 0;
    int i = 0;
    while (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n') i++;
    int w = 0, d = 0;
    while (s[i] >= '0' && s[i] <= '9' && d < 5) { w = w * 10 + (s[i] - '0'); i++; d++; }
    if (d < 3) return 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (s[i] != 'x' && s[i] != 'X' && s[i] != '*') return 0;
    i++;
    while (s[i] == ' ' || s[i] == '\t') i++;
    int h = 0; d = 0;
    while (s[i] >= '0' && s[i] <= '9' && d < 5) { h = h * 10 + (s[i] - '0'); i++; d++; }
    if (d < 3) return 0;
    if (w < 320 || h < 240 || w > 4096 || h > 4096) return 0;
    *ow = w; *oh = h;
    return 1;
}

static void k2_resolution_format(char *out, int cap, int w, int h)
{
    int p = 0;
    out[0] = 0;
    append_int(out, &p, cap, w);
    append_str(out, &p, cap, "X");
    append_int(out, &p, cap, h);
    append_str(out, &p, cap, "\n");
}

static void k2_resolution_write_current(void)
{
    char s[24];
    k2_resolution_format(s, (int)sizeof(s), g_pw, g_ph);
    int fd = open(K2_RESOLUTION_PATH, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        write(fd, s, strlen(s));
        close(fd);
    }
}

static void k2_surface_ceiling_init(void)
{
    g_surf_ceil_w = g_pw;
    g_surf_ceil_h = g_ph;
    hepu_display_info_t info;
    memset(&info, 0, sizeof(info));
    int64_t r = syscall2(SYS_DISPLAY, HEPU_DISPLAY_CMD_INFO,
                         (uint64_t)(uintptr_t)&info);
    int modes = 0;
    if (r == 0 && info.abi == HEPU_DISPLAY_ABI && info.size == sizeof(info)) {
        int n = (int)info.mode_count;
        if (n > HEPU_DISPLAY_MAX_MODES) n = HEPU_DISPLAY_MAX_MODES;
        modes = n;
        long best = (long)g_pw * (long)g_ph;
        for (int i = 0; i < n; i++) {
            int mw = (int)info.mode_w[i], mh = (int)info.mode_h[i];
            if (mw < 320 || mh < 240 || mw > 4096 || mh > 4096) continue;
            uint64_t bytes = (uint64_t)mw * (uint64_t)mh * 4ULL;
            if (bytes > SHM_SURFACE_MAX_BYTES) continue;
            long area = (long)mw * (long)mh;
            if (area > best) {
                best = area;
                g_surf_ceil_w = mw;
                g_surf_ceil_h = mh;
            }
        }
        printf("[DESK-SHELL] display backend switch=%d modes=%d cur=%dx%d scale=%d%%\n",
               (int)info.switch_supported, modes, g_pw, g_ph, g_ui_scale_pct);
    }
    int need_px = g_surf_ceil_w * g_surf_ceil_h;
    if (need_px > BG_CACHE_MAX_PIXELS) need_px = BG_CACHE_MAX_PIXELS;
    if (need_px > 0 && !g_bg_cache) {
        uint64_t cur = (uint64_t)syscall1(SYS_BRK, 0);
        uint64_t base = (cur + 4095ULL) & ~4095ULL;
        uint64_t end = base + (uint64_t)need_px * 4ULL + 4096ULL;
        uint64_t nb = (uint64_t)syscall1(SYS_BRK, end);
        if ((int64_t)nb >= 0 && nb >= end) {
            g_bg_cache = (uint32_t *)(uintptr_t)base;
            g_bg_cache_cap_px = need_px;
        } else {
            g_bg_cache = 0;
            g_bg_cache_cap_px = 0;
        }
    }
    printf("[DESK-SHELL] window surface ceiling=%dx%d bytes=%d\n",
           g_surf_ceil_w, g_surf_ceil_h, g_surf_ceil_w * g_surf_ceil_h * 4);
    printf("[DESK-SHELL] wallpaper cache px=%d bytes=%d\n",
           g_bg_cache_cap_px, g_bg_cache_cap_px * 4);
}

static int k2_mode_available(int w, int h)
{
    hepu_display_info_t info;
    memset(&info, 0, sizeof(info));
    int64_t r = syscall2(SYS_DISPLAY, HEPU_DISPLAY_CMD_INFO,
                         (uint64_t)(uintptr_t)&info);
    if (r != 0 || info.abi != HEPU_DISPLAY_ABI || info.size != sizeof(info) ||
        !info.switch_supported)
        return 0;
    int n = (int)info.mode_count;
    if (n > HEPU_DISPLAY_MAX_MODES) n = HEPU_DISPLAY_MAX_MODES;
    for (int i = 0; i < n; i++)
        if ((int)info.mode_w[i] == w && (int)info.mode_h[i] == h) return 1;
    return 0;
}

/* P3 OPEN-DESK-SHELL-02：窗口默认/最小尺寸与能力位。
 * 默认尺寸只对内置应用查规格表覆盖；外部/未知应用保留其请求尺寸。
 * 最小尺寸必须随当前逻辑屏钳制：200% 逻辑屏 512x384 小于 per-app min 时，
 * 窗口仍不得超过屏幕可用工作区。 */
static void win_connect_max(int *maxw, int *maxh)
{
    int mw = (int)g_fw - 24;
    int mh = (int)g_fh - topbar_inset() - TASKBAR_H - 48;
    if (mw < 80) mw = 80;
    if (mh < 60) mh = 60;
    *maxw = mw;
    *maxh = mh;
}

static void win_screen_max(int *maxw, int *maxh)
{
    int mw = (int)g_fw - 8;
    if (mw < 80) mw = 80;
    int top = work_top();
    int mh = work_bottom() - top - HDESK_TITLE_H;
    if (mh < 60) mh = 60;
    *maxw = mw;
    *maxh = mh;
}

static void win_effective_min(const desk_app_spec_t *spec, int *minw, int *minh)
{
    int mw = spec ? spec->min_w : DESK_GENERIC_MIN_W;
    int mh = spec ? spec->min_h : DESK_GENERIC_MIN_H;
    int sw, sh;
    win_screen_max(&sw, &sh);
    if (mw > sw) mw = sw;
    if (mh > sh) mh = sh;
    if (mw < 80) mw = 80;
    if (mh < 60) mh = 60;
    *minw = mw;
    *minh = mh;
}

static int win_fullscreen_allowed(const shell_win_t *w)
{
    /* 无规格（通用/外部）按 hpdesk Generic 兜底允许全屏。 */
    return !w || !w->app_spec || (w->app_spec->fullscreen_modes != 0);
}

static int win_maximize_allowed(const shell_win_t *w)
{
    return !w || !w->app_spec || w->app_spec->maximizable;
}

static const char *win_app_name(const shell_win_t *w)
{
    return (w && w->app_spec) ? w->app_spec->title : "GENERIC";
}

static void clamp_geom_to_screen(int *x, int *y, int *w, int *h)
{
    int maxw = (int)g_fw - 8;
    if (maxw < 80) maxw = 80;
    int top = work_top();
    int maxh = work_bottom() - top - HDESK_TITLE_H;
    if (maxh < 60) maxh = 60;
    if (*w > maxw) *w = maxw;
    if (*h > maxh) *h = maxh;
    int maxx = (int)g_fw - *w - 4;
    if (maxx < 4) maxx = 4;
    int maxy = work_bottom() - (*h + HDESK_TITLE_H);
    if (maxy < top) maxy = top;
    if (*x < 4) *x = 4;
    if (*x > maxx) *x = maxx;
    if (*y < top) *y = top;
    if (*y > maxy) *y = maxy;
}

/* 屏幕尺寸变化：窗口不能靠缩放整窗位图适配；对每个窗口按新屏幕重排：
 * 全屏/最大化/贴靠重算目标矩形，普通窗口超出部分夹回工作区，然后对支持
 * 原生 resize 的应用发 HDESK_EV_RESIZE（旧应用仍走合成器盒式滤波回退）。 */
static void apply_screen_size_to_windows(void)
{
    int reflow = 0;
    for (int i = 0; i < g_nwin; i++) {
        shell_win_t *w = &g_wins[i];
        if (!w->used) continue;
        win_effective_min(w->app_spec, &w->min_w, &w->min_h);
        int ow = w->w, oh = w->h, ox = w->x, oy = w->y;
        if (w->fullscreen) {
            w->x = 0; w->y = 0; w->w = (int)g_fw; w->h = (int)g_fh;
            if (w->pre_fs_max) {
                snap_rect(3, &w->pre_fs_x, &w->pre_fs_y, &w->pre_fs_w, &w->pre_fs_h);
            } else if (w->pre_fs_snap == 1 || w->pre_fs_snap == 2) {
                snap_rect(w->pre_fs_snap, &w->pre_fs_x, &w->pre_fs_y,
                          &w->pre_fs_w, &w->pre_fs_h);
            } else {
                clamp_geom_to_screen(&w->pre_fs_x, &w->pre_fs_y,
                                     &w->pre_fs_w, &w->pre_fs_h);
            }
        } else if (w->maximized) {
            snap_rect(3, &w->x, &w->y, &w->w, &w->h);
        } else if (w->snapped == 1 || w->snapped == 2) {
            snap_rect(w->snapped, &w->x, &w->y, &w->w, &w->h);
        } else {
            clamp_geom_to_screen(&w->x, &w->y, &w->w, &w->h);
        }
        if (w->restore_w > 0 && w->restore_h > 0)
            clamp_geom_to_screen(&w->restore_x, &w->restore_y,
                                 &w->restore_w, &w->restore_h);
        if (w->x != ox || w->y != oy || w->w != ow || w->h != oh) reflow++;
        sync_window_surface(w);
    }
    if (g_cursor_x >= (int)g_fw) g_cursor_x = (int)g_fw - 1;
    if (g_cursor_y >= (int)g_fh) g_cursor_y = (int)g_fh - 1;
    if (g_cursor_x < 0) g_cursor_x = 0;
    if (g_cursor_y < 0) g_cursor_y = 0;
    g_drag_id = 0;
    g_resize_id = 0;
    g_snap_preview = 0;
    printf("[DESK-SHELL] reflow windows=%d moved=%d screen=%dx%d\n",
           g_nwin, reflow, (int)g_fw, (int)g_fh);
    /* P2-2: 分辨率/缩放变化后按各工作区当前布局重新排布。 */
    for (int ws = 0; ws < NUM_WS; ws++)
        if (g_ws_layout[ws] != LAYOUT_FLOATING) layout_apply_ws(ws);
}

static void apply_runtime_resolution(int nw, int nh)
{
    int ow = g_pw, oh = g_ph;
    g_pw = nw;
    g_ph = nh;
    g_fstride = g_fb_db_flag ? (uint32_t)nw : g_fstride;
    if (!g_fb_db_flag) (void)fb_desc_refresh_from_kernel();
    else k2_apply_scale_geometry();
    /* 壁纸缓存维度在 draw_wallpaper 内自动重建；跨分辨率不播淡入。 */
    g_wp_fade_left = 0;
    apply_screen_size_to_windows();
    g_redraw = 1;
    printf("[DESK-SHELL] resolution applied %dx%d -> %dx%d logical=%dx%d scale=%d%%\n",
           ow, oh, nw, nh, (int)g_fw, (int)g_fh, g_ui_scale_pct);
}

/* boot=1 只应用持久化文件；之后由主循环轮询同一文件里的新请求。 */
static void resolution_poll(int boot)
{
    char buf[24];
    if (!k2_resolution_read(buf, (int)sizeof(buf))) {
        if (boot) printf("[DESK-SHELL] resolution none persisted\n");
        return;
    }
    if (!boot && g_res_seen_valid && strcmp(buf, g_res_seen) == 0) return;
    int w = 0, h = 0;
    if (!k2_resolution_parse(buf, &w, &h)) {
        printf("[DESK-SHELL] resolution request invalid: %s\n", buf);
        if (boot) k2_resolution_write_current();
        return;
    }
    strncpy(g_res_seen, buf, sizeof(g_res_seen) - 1);
    g_res_seen[sizeof(g_res_seen) - 1] = 0;
    g_res_seen_valid = 1;
    if (w == g_pw && h == g_ph) {
        if (boot) printf("[DESK-SHELL] resolution persisted %dx%d (already active)\n", w, h);
        return;
    }
    if (!k2_mode_available(w, h)) {
        printf("[DESK-SHELL] resolution %dx%d unsupported, keep %dx%d\n",
               w, h, g_pw, g_ph);
        k2_resolution_write_current();
        return;
    }
    uint64_t packed = ((uint64_t)(uint32_t)w << 32) | (uint32_t)h;
    int64_t rc = syscall2(SYS_DISPLAY, HEPU_DISPLAY_CMD_SET_MODE, packed);
    if (rc != 0) {
        printf("[DESK-SHELL] resolution set_mode %dx%d FAIL rc=%d\n", w, h, (int)rc);
        k2_resolution_write_current();
        return;
    }
    if (fb_desc_refresh_from_kernel() < 0) {
        printf("[DESK-SHELL] resolution set_mode %dx%d desc refresh FAIL\n", w, h);
        return;
    }
    printf("[DESK-SHELL] resolution set_mode %dx%d ok\n", w, h);
    apply_runtime_resolution(w, h);
}

/* S3c-2c: 轮询 /data/k2_uiscale；变化时重算逻辑屏幕、原生重排所有窗口并通知应用重绘。 */
static int g_ui_seen_valid;
static void ui_scale_poll(int boot)
{
    int pct = k2_ui_scale_read();
    if (boot) {
        g_ui_seen_valid = 1;
        if (pct != g_ui_scale_pct) {
            g_ui_scale_pct = pct;
            k2_apply_scale_geometry();
            printf("[DESK-SHELL] ui_scale=%d%% applied logical=%dx%d (boot)\n",
                   g_ui_scale_pct, (int)g_fw, (int)g_fh);
        } else {
            printf("[DESK-SHELL] ui_scale=%d%% (default/active)\n", g_ui_scale_pct);
        }
        return;
    }
    if (pct == g_ui_scale_pct) return;
    g_ui_scale_pct = pct;
    k2_apply_scale_geometry();
    g_wp_fade_left = 0;
    printf("[DESK-SHELL] ui_scale=%d%% applied logical=%dx%d\n",
           g_ui_scale_pct, (int)g_fw, (int)g_fh);
    apply_screen_size_to_windows();
    g_redraw = 1;
}

static void init_window_rules(void)
{
    /* P2-2: boot in FLOATING on every workspace (preserves pre-S2e-2 free
     * window placement); layouts are opt-in via menu/F9/F10. */
    for (int i = 0; i < NUM_WS; i++) {
        g_ws_layout[i] = LAYOUT_FLOATING;
        g_col_scroll[i] = 0;
        g_ws_show_desktop[i] = 0;
        g_focus_id[i] = 0;
    }
    g_rule_count = 0;
    static const char *apps[3] = {"TERMINAL", "FILES", "SETTINGS"};
    static const int lays[3] = {LAYOUT_TILE, LAYOUT_TILE, LAYOUT_FLOATING};
    static const int ws[3] = {-1, -1, -1};
    static const int fl[3] = {0, 0, 1};
    for (int i = 0; i < 3 && g_rule_count < MAX_WIN_RULES; i++) {
        desk_win_rule_t *r = &g_rules[g_rule_count++];
        memset(r, 0, sizeof(*r));
        int k = 0;
        while (apps[i][k] && k < (int)sizeof(r->app) - 1) { r->app[k] = apps[i][k]; k++; }
        r->app[k] = 0;
        r->layout = lays[i];
        r->workspace = ws[i];
        r->floating = fl[i];
    }
    printf("[DESK-SHELL] window rules=%d defaults: TERMINAL=tile FILES=tile SETTINGS=floating\n",
           g_rule_count);
}

static void handle_connect(int sender, const hdesk_wire_t *req)
{
    if (find_win_by_pid(sender) >= 0) {
        printf("[DESK-SHELL] reject duplicate CONNECT pid=%d\n", sender);
        return;
    }
    if (g_nwin >= MAX_WINS) {
        printf("[DESK-SHELL] reject CONNECT pid=%d reason=window-table-full max=%d n=%d\n",
               sender, MAX_WINS, g_nwin);
        return;
    }
    /* S2f race 兜底：内置系统应用已有窗口时拒绝第二个实例连入。 */
    if (req->title[0] && title_is_builtin(req->title)) {
        for (int i = 0; i < g_nwin; i++) {
            if (g_wins[i].used && strcmp(g_wins[i].title, req->title) == 0) {
                printf("[DESK-SHELL] reject duplicate builtin pid=%d title=%s existing_win=%d\n",
                       sender, req->title, g_wins[i].win_id);
                return;
            }
        }
    }
    int req_w = (int)req->width, req_h = (int)req->height;
    const desk_app_spec_t *spec = app_spec_by_title(req->title);
    int w = spec ? spec->default_w : req_w;
    int h = spec ? spec->default_h : req_h;
    if (w < 80) w = 80;
    if (h < 60) h = 60;
    int max_w, max_h;
    win_connect_max(&max_w, &max_h);
    int min_w, min_h;
    win_effective_min(spec, &min_w, &min_h);
    if (min_w > max_w) min_w = max_w;
    if (min_h > max_h) min_h = max_h;
    if (w > max_w) w = max_w;
    if (h > max_h) h = max_h;
    if (w < min_w) w = min_w;
    if (h < min_h) h = min_h;
    /* S3c-2b: 连接时按运行时模式表里最大模式分配表面缓冲（1600x1200x4 =
     * 7.68 MB <= 8 MB SHM 段上限），之后任意切换分辨率/贴靠/最大化/全屏
     * 只改可见 w/h 并通知应用原生重排，stride 保持分配时的 ceiling。 */
    int alloc_w = g_surf_ceil_w > (int)g_fw ? g_surf_ceil_w : (int)g_fw;
    int alloc_h = g_surf_ceil_h > (int)g_fh ? g_surf_ceil_h : (int)g_fh;
    if (alloc_w < w) alloc_w = w;
    if (alloc_h < h) alloc_h = h;
    uint64_t bytes = (uint64_t)alloc_w * (uint64_t)alloc_h * 4ULL;
    if (bytes > SHM_SURFACE_MAX_BYTES) {
        printf("[DESK-SHELL] reject CONNECT surface too large %dx%d\n", alloc_w, alloc_h);
        return;
    }
    int shm_id = (int)syscall1(SYS_SHM_CREATE, bytes);
    if (shm_id <= 0) {
        printf("[DESK-SHELL] FAIL shm_create bytes=%d pid=%d\n", (int)bytes, sender);
        return;
    }
    uint64_t va = syscall1(SYS_SHM_ATTACH, (uint64_t)shm_id);
    if ((int64_t)va <= 0 || va > 0x00007FFFFFFFFFFFULL) {
        printf("[DESK-SHELL] FAIL shm_attach id=%d\n", shm_id);
        (void)syscall1(SYS_SHM_RELEASE, (uint64_t)shm_id);
        return;
    }

    int idx = g_nwin;
    shell_win_t *win = &g_wins[idx];
    memset(win, 0, sizeof(*win));
    win->used = 1;
    win->win_id = g_next_win_id++;
    if (g_next_win_id <= 0) g_next_win_id = 1;
    win->app_pid = sender;
    win->app_spec = spec;
    win->min_w = min_w;
    win->min_h = min_h;
    win->w = w;
    win->h = h;
    win->surf_w = w;
    win->surf_h = h;
    win->surf_stride = alloc_w;
    win->cap_resize = 0;
    win->shm_id = shm_id;
    win->px = (uint32_t *)(uintptr_t)va;
    strncpy(win->title, req->title, sizeof(win->title) - 1);
    win->title[sizeof(win->title) - 1] = 0;
    win->ws = g_ws;
    win->rule_floating = 0;
    for (int r = 0; r < g_rule_count; r++) {
        if (strcmp(win->title, g_rules[r].app) != 0) continue;
        if (g_rules[r].workspace >= 0 && g_rules[r].workspace < NUM_WS)
            win->ws = g_rules[r].workspace;
        win->rule_floating = g_rules[r].floating;
        printf("[DESK-SHELL] rule match app=%s win=%d ws=%d floating=%d layout=%s\n",
               win->title, win->win_id, win->ws, win->rule_floating,
               layout_mode_name(g_rules[r].layout));
        break;
    }

    /* 层叠摆放，避免新窗口完全压住旧窗口（按目标工作区窗口数错位） */
    int slot = 0;
    for (int i = 0; i < g_nwin; i++)
        if (g_wins[i].used && g_wins[i].ws == win->ws) slot++;
    slot %= 3;
    win->x = ((int)g_fw - w) / 2 - 90 + slot * 70;
    win->y = work_top() + 28 + slot * 44;
    clamp_win(win);
    g_nwin++;
    g_focus_id[win->ws] = win->win_id;
    g_ws_show_desktop[win->ws] = 0;
    g_redraw = 1;

    hdesk_wire_t welcome;
    memset(&welcome, 0, sizeof(welcome));
    welcome.type = HDESK_MSG_WELCOME;
    welcome.win_id = (uint32_t)win->win_id;
    welcome.width = (uint32_t)w;
    welcome.height = (uint32_t)h;
    welcome.stride = (uint32_t)alloc_w;
    welcome.shm_id = (uint32_t)shm_id;
    if (send_wire(sender, &welcome) != 0)
        printf("[DESK-SHELL] FAIL send WELCOME pid=%d\n", sender);
    {
        int mode = g_ws_layout[win->ws];
        int skip = win->rule_floating &&
                   (mode == LAYOUT_TILE || mode == LAYOUT_BSP || mode == LAYOUT_COLUMNS);
        if (!skip && mode != LAYOUT_FLOATING) layout_apply_ws(win->ws);
    }
    printf("[DESK-SHELL] layout app=%s win=%d scope=%s default=%dx%d min=%dx%d actual=%dx%d fs_modes=0x%x maximizable=%d launcher_rank=%d dock_rank=%d req=%dx%d\n",
           req->title, win->win_id, spec ? "builtin" : "generic",
           spec ? spec->default_w : 0, spec ? spec->default_h : 0,
           win->min_w, win->min_h, w, h,
           spec ? spec->fullscreen_modes : (DESK_FS_BIT_IMMERSIVE | DESK_FS_BIT_CONTENT),
           spec ? spec->maximizable : 1,
           spec ? spec->launcher_rank : 0, spec ? spec->dock_rank : 0,
           req_w, req_h);
    printf("[DESK-SHELL] CONNECT app_pid=%d win=%d shm=%d size=%dx%d alloc=%dx%d at=%d,%d count=%d ws=%d layout=%s\n",
           sender, win->win_id, shm_id, w, h, alloc_w, alloc_h, win->x, win->y, g_nwin,
           win->ws, layout_mode_name(g_ws_layout[win->ws]));
}

static void process_messages(void)
{
    for (int i = 0; i < 24; i++) {
        int rc = (int)syscall1(SYS_IPC_RECV, (uint64_t)(uintptr_t)&g_rx);
        if (rc != 1) break;
        if (g_rx.length < sizeof(hdesk_wire_t)) continue;
        hdesk_wire_t m;
        memcpy(&m, g_rx.data, sizeof(m));
        if (m.type == HDESK_MSG_CONNECT && g_rx.type == HDESK_MSG_CONNECT) {
            handle_connect((int)g_rx.sender_pid, &m);
        } else if (m.type == HDESK_MSG_CAPS) {
            int idx = find_win_by_pid((int)g_rx.sender_pid);
            if (idx >= 0) {
                g_wins[idx].cap_resize = (m.a & (int)HDESK_CAP_RESIZE) ? 1 : 0;
                printf("[DESK-SHELL] caps win=%d resize=%d\n",
                       g_wins[idx].win_id, g_wins[idx].cap_resize);
                sync_window_surface(&g_wins[idx]);
            }
        } else if (m.type == HDESK_MSG_TEXT_CARET) {
            int idx = find_win_by_pid((int)g_rx.sender_pid);
            if (idx >= 0) {
                shell_win_t *cw = &g_wins[idx];
                int was = cw->text_active;
                int ocx = cw->text_cx, ocy = cw->text_cy, och = cw->text_ch;
                cw->text_active = m.a ? 1 : 0;
                cw->text_cx = m.b;
                cw->text_cy = m.c;
                cw->text_ch = m.d > 0 ? m.d : 18;
                if ((!cw->text_active && was) || ocx != cw->text_cx ||
                    ocy != cw->text_cy || och != cw->text_ch) g_redraw = 1;
            }
        } else if (m.type == HDESK_MSG_COMMIT) {
            int idx = find_win_by_pid((int)g_rx.sender_pid);
            if (idx < 0) continue;
            g_wins[idx].frames++;
            if (g_wins[idx].frames == 1)
                printf("[DESK-SHELL] COMMIT first frame app_pid=%d win=%d\n",
                       g_rx.sender_pid, g_wins[idx].win_id);
            g_redraw = 1;
        } else if (m.type == HDESK_MSG_CLOSE) {
            int idx = find_win_by_pid((int)g_rx.sender_pid);
            if (idx < 0) continue;
            printf("[DESK-SHELL] CLOSE app_pid=%d win=%d frames=%d remaining=%d\n",
                   g_rx.sender_pid, g_wins[idx].win_id, g_wins[idx].frames,
                   g_nwin - 1);
            remove_win(idx);
        }
    }
}

/* -------------------------------------------------------------------------
 * 输入
 * ----------------------------------------------------------------------- */
static void save_restore_geom(shell_win_t *w)
{
    w->restore_x = w->x; w->restore_y = w->y;
    w->restore_w = w->w; w->restore_h = w->h;
}

static void snap_apply(shell_win_t *w, int mode)
{
    if (!w) return;
    if (mode == 3 && !win_maximize_allowed(w)) {
        printf("[DESK-SHELL] maximize denied win=%d app=%s reason=not-maximizable\n",
               w->win_id, win_app_name(w));
        return;
    }
    if (!w->maximized && !w->snapped && !w->fullscreen) save_restore_geom(w);
    w->maximized = 0;
    w->snapped = 0;
    w->fullscreen = 0;
    if (mode == 3) w->maximized = 1;
    else if (mode == 1 || mode == 2) w->snapped = mode;
    snap_rect(mode, &w->x, &w->y, &w->w, &w->h);
    const char *name = mode == 1 ? "LEFT" : (mode == 2 ? "RIGHT" : "MAX");
    printf("[DESK-SHELL] snap win=%d mode=%s x=%d y=%d w=%d h=%d\n",
           w->win_id, name, w->x, w->y, w->w, w->h);
    sync_window_surface(w);
    g_redraw = 1;
}

static void restore_from_snap(shell_win_t *w)
{
    w->maximized = 0;
    w->snapped = 0;
    if (w->restore_w > 0 && w->restore_h > 0) {
        w->x = w->restore_x; w->y = w->restore_y;
        w->w = w->restore_w; w->h = w->restore_h;
    }
    clamp_win(w);
    sync_window_surface(w);
}

static void toggle_maximize(shell_win_t *w)
{
    if (!w) return;
    if (w->fullscreen) {
        /* 全屏下双击/最大化按钮：先退出全屏回到先前几何。 */
        extern void toggle_fullscreen_win(shell_win_t *ww);
        toggle_fullscreen_win(w);
        return;
    }
    if (w->maximized || w->snapped) {
        restore_from_snap(w);
        printf("[DESK-SHELL] maximize win=%d on=0 x=%d y=%d w=%d h=%d\n",
               w->win_id, w->x, w->y, w->w, w->h);
        g_redraw = 1;
    } else {
        if (!win_maximize_allowed(w)) {
            printf("[DESK-SHELL] maximize denied win=%d app=%s reason=not-maximizable\n",
                   w->win_id, win_app_name(w));
            return;
        }
        snap_apply(w, 3);
        printf("[DESK-SHELL] maximize win=%d on=1 x=%d y=%d w=%d h=%d\n",
               w->win_id, w->x, w->y, w->w, w->h);
    }
}

void toggle_fullscreen_win(shell_win_t *w)
{
    if (!w) return;
    if (!w->fullscreen && !win_fullscreen_allowed(w)) {
        printf("[DESK-SHELL] fullscreen denied win=%d app=%s reason=no-fullscreen-cap\n",
               w->win_id, win_app_name(w));
        return;
    }
    if (!w->fullscreen) {
        w->pre_fs_x = w->x; w->pre_fs_y = w->y;
        w->pre_fs_w = w->w; w->pre_fs_h = w->h;
        w->pre_fs_max = w->maximized; w->pre_fs_snap = w->snapped;
        w->fullscreen = 1;
        w->maximized = 0; w->snapped = 0;
        w->x = 0; w->y = 0; w->w = (int)g_fw; w->h = (int)g_fh;
    } else {
        w->fullscreen = 0;
        w->x = w->pre_fs_x; w->y = w->pre_fs_y;
        w->w = w->pre_fs_w; w->h = w->pre_fs_h;
        w->maximized = w->pre_fs_max ? 1 : 0;
        w->snapped = w->pre_fs_snap;
        if (!w->maximized && !w->snapped) clamp_win(w);
    }
    printf("[DESK-SHELL] fullscreen win=%d on=%d x=%d y=%d w=%d h=%d\n",
           w->win_id, w->fullscreen, w->x, w->y, w->w, w->h);
    sync_window_surface(w);
    g_redraw = 1;
}

static void switch_workspace(int ws)
{
    if (ws < 0 || ws >= NUM_WS || ws == g_ws) return;
    int from = g_ws;
    g_ws = ws;
    g_drag_id = 0;
    g_resize_id = 0;
    g_snap_preview = 0;
    g_sw_open = 0;
    ctx_close(0, 0);
    g_redraw = 1;
    printf("[DESK-SHELL] workspace switch from=%d to=%d layout=%s wins=%d\n",
           from, ws, layout_mode_name(g_ws_layout[ws]), count_ws_wins());
}

static void workspace_delta(int d)
{
    int ws = (g_ws + d + NUM_WS) % NUM_WS;
    switch_workspace(ws);
}

/* 旧 F8 移窗跟随；P1-1 起 F8 按 hpdesk 改为全屏，保留 helper 供后续快捷键复用。 */
static __attribute__((unused)) void move_focused_to_next_ws(void)
{
    int ti = top_visible_win();
    if (ti < 0) {
        printf("[DESK-SHELL] workspace move none\n");
        return;
    }
    int win_id = g_wins[ti].win_id;
    int from = g_ws;
    int to = (g_ws + 1) % NUM_WS;
    if (g_wins[ti].fullscreen) toggle_fullscreen_win(&g_wins[ti]);
    g_wins[ti].ws = to;
    printf("[DESK-SHELL] workspace move win=%d from=%d to=%d follow=1\n",
           win_id, from, to);
    switch_workspace(to);
}

/* -------------------------------------------------------------------------
 * P2-2 / S2e-2: 六种工作区布局（TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS）
 * + 窗口规则 + F10 列焦点循环 + 横向滚动。布局按 win_id 稳定排序，避免
 * 焦点抬升导致窗口在平铺/列之间跳位；restore_* 保存进入布局前的自由几何。
 * ----------------------------------------------------------------------- */
static const char *layout_mode_name(int mode)
{
    switch (mode) {
    case LAYOUT_TILE: return "TILE";
    case LAYOUT_FLOATING: return "FLOATING";
    case LAYOUT_TAB: return "TAB";
    case LAYOUT_SINGLE: return "SINGLE";
    case LAYOUT_BSP: return "BSP";
    case LAYOUT_COLUMNS: return "COLUMNS";
    default: return "TILE";
    }
}

static int layout_collect_ids(int ws, int ids[], int allow_rule_float, int only_visible)
{
    int n = 0;
    for (int i = 0; i < g_nwin; i++) {
        shell_win_t *w = &g_wins[i];
        if (!w->used || w->ws != ws || w->minimized) continue;
        if (only_visible && w->layout_hidden) continue;
        if (!allow_rule_float && w->rule_floating) continue;
        ids[n++] = i;
    }
    for (int i = 1; i < n; i++) {
        int v = ids[i];
        int j = i - 1;
        while (j >= 0 && g_wins[ids[j]].win_id > g_wins[v].win_id) {
            ids[j + 1] = ids[j];
            j--;
        }
        ids[j + 1] = v;
    }
    return n;
}

static int layout_focus_index(int ws)
{
    int idx = find_win_by_id(g_focus_id[ws]);
    /* Keep the focused window across Win+D (show-desktop minimizes only the
     * visible window; TAB/SINGLE siblings are layout_hidden, not minimized). */
    if (idx >= 0 && g_wins[idx].used && g_wins[idx].ws == ws &&
        (!g_wins[idx].minimized || (g_ws_show_desktop[ws] && g_wins[idx].sd_hidden)))
        return idx;
    int best = -1;
    for (int i = 0; i < g_nwin; i++) {
        shell_win_t *w = &g_wins[i];
        if (!w->used || w->ws != ws || w->minimized) continue;
        if (best < 0 || w->win_id > g_wins[best].win_id) best = i;
    }
    if (best >= 0) g_focus_id[ws] = g_wins[best].win_id;
    return best;
}

static void layout_prepare_window(shell_win_t *w)
{
    if (!w) return;
    if (w->fullscreen) toggle_fullscreen_win(w);
    if (!w->layout_managed) {
        if (!w->maximized && !w->snapped && !w->fullscreen) save_restore_geom(w);
        w->layout_managed = 1;
    }
    w->maximized = 0;
    w->snapped = 0;
}

static void layout_restore_floating(shell_win_t *w)
{
    if (!w) return;
    w->layout_hidden = 0;
    if (!w->layout_managed) return;
    w->layout_managed = 0;
    w->maximized = 0;
    w->snapped = 0;
    if (w->fullscreen) toggle_fullscreen_win(w);
    if (w->restore_w > 0 && w->restore_h > 0) {
        w->x = w->restore_x; w->y = w->restore_y;
        w->w = w->restore_w; w->h = w->restore_h;
        clamp_win(w);
        sync_window_surface(w);
    }
}

static void layout_set_geom(shell_win_t *w, const char *mode, int slot, int total,
                            int x, int y, int ww, int hh)
{
    if (ww < 120) ww = 120;
    if (hh < 80) hh = 80;
    w->x = x; w->y = y; w->w = ww; w->h = hh;
    printf("[DESK-SHELL] layout=%s win=%d slot=%d/%d x=%d y=%d w=%d h=%d\n",
           mode, w->win_id, slot, total, x, y, ww, hh);
    sync_window_surface(w);
}

static void columns_metrics(int *col_w, int *gap, int *margin)
{
    int cw = (int)g_fw * 3 / 5;
    if (cw < 320) cw = 320;
    int maxw = (int)g_fw - 16;
    if (maxw < 120) maxw = 120;
    if (cw > maxw) cw = maxw;
    *col_w = cw;
    *gap = 8;
    *margin = 8;
}

static int columns_max_scroll_n(int n)
{
    int cw, gap, margin;
    columns_metrics(&cw, &gap, &margin);
    int total = margin * 2 + n * cw + (n > 0 ? (n - 1) * gap : 0);
    int maxs = total - (int)g_fw;
    return maxs > 0 ? maxs : 0;
}

static void columns_ensure_visible_ids(int ws, int ids[], int n)
{
    int fi = find_win_by_id(g_focus_id[ws]);
    int idx = -1;
    for (int i = 0; i < n; i++)
        if (ids[i] == fi) { idx = i; break; }
    if (idx < 0) return;
    int cw, gap, margin;
    columns_metrics(&cw, &gap, &margin);
    int left = margin + idx * (cw + gap);
    int right = left + cw;
    int maxs = columns_max_scroll_n(n);
    int sc = g_col_scroll[ws];
    if (left < sc) sc = left;
    if (right > sc + (int)g_fw) sc = right - (int)g_fw;
    if (sc < 0) sc = 0;
    if (sc > maxs) sc = maxs;
    g_col_scroll[ws] = sc;
}

static void layout_apply_ws(int ws)
{
    if (ws < 0 || ws >= NUM_WS) return;
    int mode = g_ws_layout[ws];
    int ids[MAX_WINS];
    int n = 0;

    if (mode == LAYOUT_FLOATING) {
        for (int i = 0; i < g_nwin; i++) {
            if (!g_wins[i].used || g_wins[i].ws != ws) continue;
            layout_restore_floating(&g_wins[i]);
        }
        printf("[DESK-SHELL] layout=FLOATING ws=%d restored\n", ws);
        g_redraw = 1;
        return;
    }

    if (mode != LAYOUT_TAB && mode != LAYOUT_SINGLE) {
        for (int i = 0; i < g_nwin; i++) {
            if (g_wins[i].used && g_wins[i].ws == ws) g_wins[i].layout_hidden = 0;
        }
    }

    int top = work_top();
    int area_x = 4, area_y = top;
    int area_w = (int)g_fw - 8;
    int area_h = work_bottom() - top;

    if (mode == LAYOUT_TILE) {
        n = layout_collect_ids(ws, ids, 0, 1);
        if (n <= 0) return;
        if (n == 1) {
            shell_win_t *w = &g_wins[ids[0]];
            layout_prepare_window(w);
            layout_set_geom(w, "TILE", 1, 1, area_x, area_y, area_w, area_h - HDESK_TITLE_H);
        } else {
            int gap = 4;
            int main_w = (area_w - gap) * 2 / 3;
            int right_w = area_w - main_w - gap;
            int stack = n - 1;
            int stack_total = (area_h - gap * (stack - 1)) / stack;
            shell_win_t *mw = &g_wins[ids[0]];
            layout_prepare_window(mw);
            layout_set_geom(mw, "TILE", 1, n, area_x, area_y, main_w,
                            area_h - HDESK_TITLE_H);
            for (int k = 0; k < stack; k++) {
                shell_win_t *w = &g_wins[ids[k + 1]];
                layout_prepare_window(w);
                layout_set_geom(w, "TILE", k + 2, n,
                                area_x + main_w + gap,
                                area_y + k * (stack_total + gap),
                                right_w, stack_total - HDESK_TITLE_H);
            }
        }
    } else if (mode == LAYOUT_BSP) {
        n = layout_collect_ids(ws, ids, 0, 1);
        if (n <= 0) return;
        int rx = area_x, ry = area_y, rw = area_w, rh = area_h;
        int gap = 4;
        for (int k = 0; k < n; k++) {
            shell_win_t *w = &g_wins[ids[k]];
            layout_prepare_window(w);
            int wx = rx, wy = ry, ww = rw, wh = rh;
            if (k < n - 1) {
                if ((k & 1) == 0) {
                    ww = (rw - gap) / 2;
                    rx += ww + gap;
                    rw -= ww + gap;
                } else {
                    wh = (rh - gap) / 2;
                    ry += wh + gap;
                    rh -= wh + gap;
                }
            }
            layout_set_geom(w, "BSP", k + 1, n, wx, wy, ww, wh - HDESK_TITLE_H);
        }
    } else if (mode == LAYOUT_COLUMNS) {
        n = layout_collect_ids(ws, ids, 0, 1);
        if (n <= 0) { g_col_scroll[ws] = 0; return; }
        columns_ensure_visible_ids(ws, ids, n);
        int maxs = columns_max_scroll_n(n);
        if (g_col_scroll[ws] > maxs) g_col_scroll[ws] = maxs;
        if (g_col_scroll[ws] < 0) g_col_scroll[ws] = 0;
        int cw, gap, margin;
        columns_metrics(&cw, &gap, &margin);
        int ch = area_h - HDESK_TITLE_H;
        for (int k = 0; k < n; k++) {
            shell_win_t *w = &g_wins[ids[k]];
            layout_prepare_window(w);
            layout_set_geom(w, "COLUMNS", k + 1, n,
                            margin + k * (cw + gap) - g_col_scroll[ws],
                            top, cw, ch);
        }
        printf("[DESK-SHELL] layout=COLUMNS ws=%d n=%d scroll=%d/%d\n",
               ws, n, g_col_scroll[ws], maxs);
    } else if (mode == LAYOUT_SINGLE || mode == LAYOUT_TAB) {
        n = layout_collect_ids(ws, ids, 1, 0);
        if (n <= 0) return;
        int fi = layout_focus_index(ws);
        if (fi < 0) return;
        int strip = (mode == LAYOUT_TAB) ? TAB_STRIP_H + 2 : 0;
        int wy = area_y + strip;
        int wh = area_h - strip - HDESK_TITLE_H;
        int active_slot = 1;
        for (int k = 0; k < n; k++) if (ids[k] == fi) active_slot = k + 1;
        for (int k = 0; k < n; k++) {
            shell_win_t *w = &g_wins[ids[k]];
            layout_prepare_window(w);
            w->layout_hidden = (ids[k] != fi) ? 1 : 0;
            layout_set_geom(w, mode == LAYOUT_TAB ? "TAB" : "SINGLE",
                            active_slot, n, area_x, wy, area_w, wh);
        }
    }
    g_redraw = 1;
}

static void layout_set_ws(int ws, int mode, const char *why)
{
    if (ws < 0 || ws >= NUM_WS) return;
    if (mode < 0 || mode >= LAYOUT_COUNT) mode = LAYOUT_TILE;
    if (ws == g_ws && mode == LAYOUT_COLUMNS && g_ws_layout[ws] != LAYOUT_COLUMNS)
        g_col_scroll[ws] = 0;
    g_ws_layout[ws] = mode;
    printf("[DESK-SHELL] layout set ws=%d mode=%s reason=%s\n",
           ws, layout_mode_name(mode), why);
    layout_apply_ws(ws);
    g_redraw = 1;
}

static void layout_cycle_current(const char *why)
{
    int nm = (g_ws_layout[g_ws] + 1) % LAYOUT_COUNT;
    layout_set_ws(g_ws, nm, why);
}

static void columns_scroll(int dir)
{
    if (g_ws_layout[g_ws] != LAYOUT_COLUMNS) return;
    int ids[MAX_WINS];
    int n = layout_collect_ids(g_ws, ids, 0, 1);
    int maxs = columns_max_scroll_n(n);
    if (maxs <= 0) {
        printf("[DESK-SHELL] columns scroll=0/0 reason=no-overflow n=%d\n", n);
        return;
    }
    int step = (int)g_fw / 5;
    if (step < 64) step = 64;
    int sc = g_col_scroll[g_ws] + (dir > 0 ? step : -step);
    if (sc < 0) sc = 0;
    if (sc > maxs) sc = maxs;
    g_col_scroll[g_ws] = sc;
    /* 横滚后把焦点交给视口中心列（hpdesk hs_columns_focus_center 同源）。 */
    int center = sc + (int)g_fw / 2;
    int best = -1, best_d = 0x7fffffff;
    int cw, gap, margin;
    columns_metrics(&cw, &gap, &margin);
    for (int i = 0; i < n; i++) {
        int mid = margin + i * (cw + gap) + cw / 2;
        int d = mid > center ? mid - center : center - mid;
        if (d < best_d) { best_d = d; best = ids[i]; }
    }
    if (best >= 0) {
        g_focus_id[g_ws] = g_wins[best].win_id;
        bring_to_top_raw(best);
    }
    printf("[DESK-SHELL] columns scroll=%d/%d dir=%d n=%d\n", sc, maxs, dir, n);
    layout_apply_ws(g_ws);
}

static void columns_cycle_focus(int dir)
{
    if (g_ws_layout[g_ws] != LAYOUT_COLUMNS) return;
    int ids[MAX_WINS];
    int n = layout_collect_ids(g_ws, ids, 0, 1);
    if (n <= 0) {
        printf("[DESK-SHELL] hotkey F10 columns focus none\n");
        return;
    }
    int fi = layout_focus_index(g_ws);
    int cur = 0;
    for (int i = 0; i < n; i++) if (ids[i] == fi) { cur = i; break; }
    int next = (cur + (dir > 0 ? 1 : n - 1)) % n;
    int wid = g_wins[ids[next]].win_id;
    g_focus_id[g_ws] = wid;
    bring_to_top_raw(ids[next]);
    /* bring_to_top_raw 会移动 g_wins 数组，ids 索引已失效；由 layout_apply_ws
     * 重新按 win_id 收集列并调用 columns_ensure_visible_ids 校正滚动。 */
    layout_apply_ws(g_ws);
    printf("[DESK-SHELL] hotkey F10 columns focus win=%d col=%d/%d scroll=%d\n",
           wid, next + 1, n, g_col_scroll[g_ws]);
    g_redraw = 1;
}

/* 旧 F10 左右贴靠切换；P1-1 起 F10 让位 hpdesk Columns next（待 S2e-2），保留 helper。 */
static __attribute__((unused)) void snap_focused_toggle(void)
{
    int ti = top_visible_win();
    if (ti < 0) {
        printf("[DESK-SHELL] snap none\n");
        return;
    }
    shell_win_t *w = &g_wins[ti];
    if (w->fullscreen) return;
    if (w->snapped == 1) snap_apply(w, 2);
    else snap_apply(w, 1);
}

static void begin_drag_window(shell_win_t *w, int px, int py)
{
    if (!w) return;
    if ((w->maximized || w->snapped) && w->restore_w > 0 && w->restore_h > 0) {
        int frac = (px - w->x) * 1000 / (w->w > 0 ? w->w : 1);
        if (frac < 0) frac = 0;
        if (frac > 1000) frac = 1000;
        w->maximized = 0;
        w->snapped = 0;
        w->w = w->restore_w;
        w->h = w->restore_h;
        w->x = px - w->w * frac / 1000;
        w->y = py - 14;   /* 光标落在还原窗口标题栏中段，拖拽跟手 */
        clamp_win(w);
        sync_window_surface(w);
    }
    g_drag_id = w->win_id;
    g_drag_dx = px - w->x;
    g_drag_dy = py - w->y;
    g_snap_preview = 0;
    printf("[DESK-SHELL] drag start win=%d\n", w->win_id);
    g_redraw = 1;
}

static const char *snap_preview_name(int m)
{
    return m == 1 ? "LEFT" : (m == 2 ? "RIGHT" : (m == 3 ? "MAX" : "NONE"));
}

static void launch_tile(int idx)
{
    if (idx < 0) return;
    if (idx < N_BUILTIN_APPS) {
        launch_app(g_app_paths[idx]);
        return;
    }
    int e = idx - N_BUILTIN_APPS;
    if (e >= 0 && e < g_ext_count) launch_ext_app(e);
}

/* -------------------------------------------------------------------------
 * S2c：hpdesk 独立程序启动器（500x350 卡片、搜索前缀过滤、6 列 x 3 行网格）
 * 入口：顶栏左区（FULL 的 HEPU/工作区、COMPACT 的 HEPU 胶囊）点击；空桌面
 * 按空格。打开期间独占键盘，输入/退格/方向键/回车/Esc 与鼠标点击单元格。
 * ----------------------------------------------------------------------- */
static const char *app_name_at(int gi)
{
    if (gi >= 0 && gi < N_BUILTIN_APPS) return g_app_labels[gi];
    int e = gi - N_BUILTIN_APPS;
    if (e >= 0 && e < g_ext_count) return g_ext[e].name;
    return "";
}

static int app_query_match(const char *name, const char *q)
{
    if (!q || !q[0]) return 1;
    for (int i = 0; q[i]; i++) {
        int a = (unsigned char)name[i];
        int b = (unsigned char)q[i];
        if (!a) return 0;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

static int launcher_filter(int *out)
{
    int nm = 0;
    int total = N_BUILTIN_APPS + g_ext_count;
    for (int ord = 0; ord < total && nm < MAX_APPS_TOTAL; ord++) {
        int gi = app_ordinal_at(ord);
        const char *nm_en = app_name_at(gi);
        if (app_query_match(nm_en, g_launcher_query) ||
            app_query_match(hui_tr(nm_en), g_launcher_query))
            out[nm++] = gi;
    }
    return nm;
}

/* S3c-2c: 高倍率（逻辑视口不足以放下 500x350 卡片）时启动器改 4 列 x 2 行紧凑卡片，
 * 几何由 launcher_geom 统一提供，避免 150%/200% 卡片越出屏幕。 */
typedef struct {
    int x, y, w, h, list_y, pad, cols, rows, cw, ch;
    int search_x, search_y, search_w, search_h;
    int compact;
} launcher_geom_t;

static void launcher_geom(launcher_geom_t *L)
{
    int fw = (int)g_fw, fh = (int)g_fh;
    int compact = (fw < 560 || fh < 430);
    memset(L, 0, sizeof(*L));
    L->compact = compact;
    if (!compact) {
        int cx = (fw - LAUNCH_W) / 2;
        int cy = (fh - LAUNCH_H) / 2 - 50;
        if (cx < 0) cx = 0;
        if (cy < 0) cy = 0;
        L->x = cx; L->y = cy; L->w = LAUNCH_W; L->h = LAUNCH_H;
        L->list_y = cy + 68; L->pad = 18;
        L->cols = LAUNCH_COLS; L->rows = LAUNCH_ROWS;
        L->cw = (LAUNCH_W - 36) / LAUNCH_COLS; L->ch = 92;
        L->search_x = cx + 16; L->search_y = cy + 16;
        L->search_w = LAUNCH_W - 32; L->search_h = 40;
        return;
    }
    int w = fw - 14;
    if (w > 460) w = 460;
    /* 紧凑卡片固定 2 行：高度贴合 60 搜索区 + 2x92 卡片，避免大视口底部大片空白。 */
    int h = 60 + 2 * 92 + 16;
    if (h > fh - 64) h = fh - 64;
    if (h > 350) h = 350;
    int x = (fw - w) / 2;
    int y = (fh - h) / 2;
    int min_y = topbar_inset() + 4;
    if (y < min_y) y = min_y;
    L->x = x; L->y = y; L->w = w; L->h = h;
    L->search_x = x + 12; L->search_y = y + 10;
    L->search_w = w - 24; L->search_h = 36;
    L->list_y = y + 60; L->pad = 10;
    L->cols = 4; L->rows = 2;
    L->cw = (w - 2 * L->pad) / L->cols;
    int avail = h - 60 - 4;
    L->ch = avail / L->rows;
    if (L->ch > 92) L->ch = 92;
    if (L->ch < 56) L->ch = 56;
}

static int launcher_mouse_down(int x, int y)
{
    if (!g_launcher_open) return 0;
    launcher_geom_t L;
    launcher_geom(&L);
    if (x < L.x || x >= L.x + L.w || y < L.y || y >= L.y + L.h) {
        g_launcher_open = 0;
        printf("[DESK-SHELL] launcher close (outside click)\n");
        return 0;
    }
    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    int rows = (nm + L.cols - 1) / L.cols;
    int maxs = rows - L.rows;
    if (maxs < 0) maxs = 0;
    /* 右侧滚动条轨道点击：按比例定位可见行起点。 */
    int sb_x = L.x + L.w - 16;
    int sb_y = L.list_y + 6;
    int sb_h = L.rows * L.ch - 12;
    if (rows > L.rows && x >= sb_x && x < L.x + L.w - 2 &&
        y >= sb_y && y < sb_y + sb_h) {
        int rel = y - sb_y;
        if (rel < 0) rel = 0;
        if (rel > sb_h) rel = sb_h;
        int s = (rel * maxs + sb_h / 2) / sb_h;
        if (s < 0) s = 0;
        if (s > maxs) s = maxs;
        g_launcher_scroll = s;
        printf("[DESK-SHELL] launcher scroll=%d\n", g_launcher_scroll);
        return 1;
    }
    int gx = x - (L.x + L.pad);
    int gy = y - L.list_y;
    if (gx >= 0 && gx < L.cols * L.cw && gy >= 0 && gy < L.rows * L.ch) {
        int r = gy / L.ch;
        int c = gx / L.cw;
        int pos = (g_launcher_scroll + r) * L.cols + c;
        if (pos >= 0 && pos < nm) {
            int gi = match[pos];
            g_launcher_sel = pos;
            g_launcher_open = 0;
            printf("[DESK-SHELL] launcher click launch idx=%d name=%s\n",
                   gi, app_name_at(gi));
            launch_tile(gi);
            return 1;
        }
    }
    return 0;
}

/* P2-2 / OPEN-DESK-WHEEL-01: 启动器网格滚轮，一档一行。 */
static int launcher_wheel_scroll(int wheel)
{
    if (!g_launcher_open) return 0;
    launcher_geom_t L;
    launcher_geom(&L);
    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    int rows = (nm + L.cols - 1) / L.cols;
    int maxs = rows - L.rows;
    if (maxs < 0) maxs = 0;
    int old = g_launcher_scroll;
    g_launcher_scroll -= wheel;
    if (g_launcher_scroll > maxs) g_launcher_scroll = maxs;
    if (g_launcher_scroll < 0) g_launcher_scroll = 0;
    if (g_launcher_scroll != old) {
        /* draw_launcher 会让选中行保持可见；滚轮后保留相对行，否则选中行 0
         * 会在下一帧把 scroll 钳回 0，表现为滚轮只动 1 格/截图不滚。 */
        int rel = g_launcher_sel / L.cols - old;
        int col = g_launcher_sel % L.cols;
        if (rel < 0) rel = 0;
        if (rel >= L.rows) rel = L.rows - 1;
        int newsel = (g_launcher_scroll + rel) * L.cols + col;
        if (newsel >= nm) newsel = nm > 0 ? nm - 1 : 0;
        g_launcher_sel = newsel;
    }
    return g_launcher_scroll != old;
}

static void launcher_handle_key(int key)
{
    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    if (key == 27) { /* ESC */
        g_launcher_open = 0;
        printf("[DESK-SHELL] launcher close (esc)\n");
        return;
    }
    int dir = 0;
    launcher_geom_t LG;
    launcher_geom(&LG);
    if (key == 0x90) dir = -LG.cols;      /* UP (keyboard64/USB 0x90..0x93) */
    else if (key == 0x91) dir = LG.cols;  /* DOWN */
    else if (key == 0x92) dir = -1;       /* LEFT */
    else if (key == 0x93) dir = 1;        /* RIGHT */
    if (dir != 0) {
        if (nm > 0) {
            int cur = (g_launcher_sel >= 0 && g_launcher_sel < nm) ? g_launcher_sel : 0;
            int t = cur + dir;
            if (t >= 0 && t < nm) g_launcher_sel = t;
        }
        return;
    }
    if (key == '\n' || key == '\r') {
        if (g_launcher_sel >= 0 && g_launcher_sel < nm) {
            int gi = match[g_launcher_sel];
            printf("[DESK-SHELL] launcher enter launch idx=%d name=%s\n",
                   gi, app_name_at(gi));
            g_launcher_open = 0;
            launch_tile(gi);
        }
        return;
    }
    if (key == '\b' || key == 127) {
        int len = (int)strlen(g_launcher_query);
        if (len > 0) {
            g_launcher_query[len - 1] = 0;
            g_launcher_scroll = 0;
            int nm2 = launcher_filter(match);
            g_launcher_sel = nm2 > 0 ? 0 : -1;
        }
        return;
    }
    if (key >= 0x20 && key < 0x7F) {
        int len = (int)strlen(g_launcher_query);
        if (len < LAUNCH_QUERY_MAX - 1) {
            g_launcher_query[len] = (char)key;
            g_launcher_query[len + 1] = 0;
            g_launcher_scroll = 0;
            int nm2 = launcher_filter(match);
            g_launcher_sel = nm2 > 0 ? 0 : -1;
        }
    }
}

/* 顶栏左区 9 个工作区胶囊：与底部指示条/侧栏 WS 按钮共用点击切换。 */
static int hit_topbar_ws(int x, int y)
{
    if (y < 8 || y > 8 + ui_bar_h()) return -1;
    int wx = 14;
    for (int i = 0; i < NUM_WS; i++) {
        int dw = (i == g_ws) ? 14 : 5;
        if (x >= 10 + wx - 2 && x <= 10 + wx + dw + 2) return i;
        wx += dw + 5;
    }
    return -1;
}

static int hit_launcher_button(int x, int y)
{
    int m = read_topbar_mode();
    if (m == 2) return 0;
    if (y < 8 || y >= 8 + ui_bar_h()) return 0;
    if (m == 1) return x >= 10 && x < 142;
    return x >= 10 && x < 210;
}

static void launcher_toggle(void)
{
    if (g_launcher_open) {
        g_launcher_open = 0;
        printf("[DESK-SHELL] launcher close\n");
        g_redraw = 1;
        return;
    }
    reload_ext_apps();
    g_launcher_open = 1;
    g_launcher_query[0] = 0;
    g_launcher_sel = 0;
    g_launcher_scroll = 0;
    if (g_sidebar_open) sidebar_set_open(0);
    int total = N_BUILTIN_APPS + g_ext_count;
    if (total <= 0) g_launcher_sel = -1;
    printf("[DESK-SHELL] launcher open apps=%d\n", total);
    g_redraw = 1;
}

#define ERR_DLG_W 500
#define ERR_DLG_H 210
#define ERR_OK_W 132
#define ERR_OK_H 36

static void runapp_dialog_geom(int *dx, int *dy, int *dw, int *dh)
{
    int w = ERR_DLG_W, h = ERR_DLG_H;
    if (w > (int)g_fw - 60) w = (int)g_fw - 60;
    if (h > (int)g_fh - 80) h = (int)g_fh - 80;
    if (w < 300) w = (int)g_fw > 300 ? 300 : (int)g_fw;
    int x = ((int)g_fw - w) / 2;
    int y = ((int)g_fh - h) / 2 - 16;
    if (y < 8) y = 8;
    if (x < 0) x = 0;
    *dx = x; *dy = y; *dw = w; *dh = h;
}

static int runapp_dialog_ok_hit(int px, int py)
{
    int x, y, w, h;
    runapp_dialog_geom(&x, &y, &w, &h);
    int bx = x + w - 28 - ERR_OK_W;
    int by = y + h - 26 - ERR_OK_H;
    return in_rect(px, py, bx, by, ERR_OK_W, ERR_OK_H);
}

static void runapp_dialog_dismiss(void)
{
    g_ext_err[0] = 0;
    /* 清空去重缓存：同一应用再次启动失败时仍弹出提示。 */
    g_ext_err_seen[0] = 0;
    g_redraw = 1;
    printf("[DESK-SHELL] runapp dialog dismissed\n");
}

/* -------------------------------------------------------------------------
 * S2e：右键菜单（单层：桌面四操作 / 窗口关闭+取消，贴边翻转，24px 容错
 * 热区 + 180ms 延迟关闭）。当前菜单没有子菜单，因此不启用预测锥；未来
 * 若增加飞出菜单，可在 hover 判定里加入父项→子菜单的三角走廊。
 * ----------------------------------------------------------------------- */
static const char *ctx_reason_name(int r)
{
    if (r == 1) return "outside-click";
    if (r == 2) return "esc";
    if (r == 3) return "action";
    if (r == 4) return "hover-timeout";
    if (r == 5) return "toggle";
    return "silent";
}

static void ctx_close(int reason, int log_it)
{
    if (!g_ctx.open) return;
    g_ctx.open = 0;
    g_ctx.hover = -1;
    g_ctx.out_since = -1;
    if (log_it)
        printf("[DESK-SHELL] ctx close reason=%s\n", ctx_reason_name(reason));
    g_redraw = 1;
}

static void ctx_open(int px, int py, int kind, int target_win)
{
    ctx_menu_t *c = &g_ctx;
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->target_win = target_win;
    c->ox = px; c->oy = py;
    c->hover = -1;
    c->out_since = -1;
    if (kind == 0) {
        static const char *labs[5] = {"REFRESH", "OPEN FILES", "DISPLAY", "TASKS", "LAYOUT: TILE"};
        c->n = 5;
        for (int i = 0; i < 5; i++) {
            const char *src = labs[i];
            if (i == 4) {
                const char *ln = layout_mode_name(g_ws_layout[g_ws]);
                int k = 0;
                while (k < 8) { c->labels[i][k] = src[k]; k++; }
                int j = 0;
                while (ln[j] && k < 23) c->labels[i][k++] = ln[j++];
                c->labels[i][k] = 0;
            } else {
                int k = 0;
                while (src[k] && k < 23) { c->labels[i][k] = src[k]; k++; }
                c->labels[i][k] = 0;
            }
            c->ids[i] = i + 1;
        }
    } else {
        static const char *labs[2] = {"CLOSE", "CANCEL"};
        c->n = 2;
        for (int i = 0; i < 2; i++) {
            int k = 0;
            while (labs[i][k] && k < 23) { c->labels[i][k] = labs[i][k]; k++; }
            c->labels[i][k] = 0;
            c->ids[i] = i + 1;
        }
    }
    int maxw = 0;
    for (int i = 0; i < c->n; i++) {
        int tw = hui_text_width(c->labels[i], 13);
        if (tw > maxw) maxw = tw;
    }
    c->w = maxw + 36;
    if (c->w < 172) c->w = 172;
    c->h = c->n * 26 + 8;
    int x = px, y = py, fx = 0, fy = 0;
    if (x + c->w > (int)g_fw - 4) { x = px - c->w; fx = 1; }
    if (y + c->h > (int)g_fh - 4) { y = py - c->h; fy = 1; }
    if (x < 4) x = 4;
    if (y < 4) y = 4;
    int mintop = topbar_inset() + 4;
    if (y < mintop) y = mintop;
    c->x = x; c->y = y; c->flip_x = fx; c->flip_y = fy;
    c->open = 1;
    printf("[DESK-SHELL] ctx open kind=%s n=%d target=%d at=%d,%d origin=%d,%d w=%d h=%d flip=%d/%d\n",
           kind == 0 ? "desktop" : "window", c->n, target_win, x, y,
           px, py, c->w, c->h, fx, fy);
    g_redraw = 1;
}

static int ctx_item_at(int x, int y)
{
    ctx_menu_t *c = &g_ctx;
    if (!c->open) return -1;
    if (x < c->x || x >= c->x + c->w || y < c->y || y >= c->y + c->h) return -1;
    int rel = y - c->y - 4;
    if (rel < 0) return -1;
    int idx = rel / 26;
    if (idx < 0 || idx >= c->n) return -1;
    return idx;
}

static void ctx_execute(int idx)
{
    ctx_menu_t *c = &g_ctx;
    if (!c->open || idx < 0 || idx >= c->n) return;
    int id = c->ids[idx];
    if (c->kind == 0) {
        const char *name = id == 1 ? "refresh" :
                           (id == 2 ? "files" :
                           (id == 3 ? "display" :
                           (id == 4 ? "tasks" : "layout-cycle")));
        printf("[DESK-SHELL] ctx action kind=desktop action=%s item=%d\n", name, idx);
        ctx_close(3, 1);
        if (id == 1) {
            g_redraw = 1;
        } else if (id == 2) {
            launch_app("/bin/files_gui.elf");
        } else if (id == 3) {
            launch_app("/bin/settings_gui.elf");
        } else if (id == 4) {
            launch_app("/bin/tasks_gui.elf");
        } else {
            layout_cycle_current("ctx");
        }
        return;
    }
    int target = c->target_win;
    if (id == 1) {
        int wi = find_win_by_id(target);
        printf("[DESK-SHELL] ctx action kind=window action=close win=%d found=%d\n",
               target, wi >= 0);
        ctx_close(3, 1);
        if (wi >= 0)
            send_close_to_win(&g_wins[wi]);
    } else {
        printf("[DESK-SHELL] ctx action kind=window action=cancel win=%d\n", target);
        ctx_close(3, 1);
    }
}

static void ctx_mouse_move(int x, int y)
{
    if (!g_ctx.open) return;
    int h = ctx_item_at(x, y);
    if (h != g_ctx.hover) {
        g_ctx.hover = h;
        printf("[DESK-SHELL] ctx hover item=%d\n", h);
        g_redraw = 1;
    }
    if (in_rect(x, y, g_ctx.x - CTX_HALO, g_ctx.y - CTX_HALO,
                g_ctx.w + CTX_HALO * 2, g_ctx.h + CTX_HALO * 2)) {
        if (g_ctx.out_since >= 0)
            printf("[DESK-SHELL] ctx reenter halo=%d\n", CTX_HALO);
        g_ctx.out_since = -1;
    } else if (g_ctx.out_since < 0) {
        g_ctx.out_since = g_loop_ticks;
        printf("[DESK-SHELL] ctx out-zone halo=%d ticks=%d\n", CTX_HALO, CTX_CLOSE_TICKS);
    }
}

static void ctx_tick(void)
{
    if (!g_ctx.open || g_ctx.out_since < 0) return;
    if (g_prev_buttons & 1u) return;
    if (g_loop_ticks - g_ctx.out_since >= CTX_CLOSE_TICKS) {
        printf("[DESK-SHELL] ctx hover-close after=%d ticks halo=%d\n",
               g_loop_ticks - g_ctx.out_since, CTX_HALO);
        ctx_close(4, 0);
    }
}

static int ctx_handle_key(int key)
{
    if (!g_ctx.open) return 0;
    if (key == 27) {
        ctx_close(2, 1);
    } else if (key == 0x90 || key == 0x91) {
        if (g_ctx.n > 0) {
            int d = key == 0x90 ? -1 : 1;
            g_ctx.hover = (g_ctx.hover + d + g_ctx.n) % g_ctx.n;
            printf("[DESK-SHELL] ctx key-hover item=%d\n", g_ctx.hover);
            g_redraw = 1;
        }
    } else if (key == '\n' || key == '\r') {
        if (g_ctx.hover >= 0) ctx_execute(g_ctx.hover);
    }
    return 1;
}

/* -------------------------------------------------------------------------
 * S2e：任务切换器（F1 打开/循环，Enter 或点击卡片切换，Esc 取消）。
 * 卡片顺序：当前聚焦窗口优先，其余按 g_wins 顶层→底层；包含最小化窗口。
 * ----------------------------------------------------------------------- */
static void switcher_build(void)
{
    g_sw_n = 0;
    int ti = top_visible_win();
    if (ti >= 0) {
        g_sw_idx[g_sw_n++] = ti;
    }
    for (int i = g_nwin - 1; i >= 0 && g_sw_n < MAX_WINS; i--) {
        if (!win_on_cur_ws(&g_wins[i])) continue;
        if (i == ti) continue;
        g_sw_idx[g_sw_n++] = i;
    }
}

static void switcher_next(void)
{
    if (!g_sw_open) {
        switcher_build();
        if (g_sw_n <= 0) {
            printf("[DESK-SHELL] switcher none ws=%d\n", g_ws);
            return;
        }
        g_sw_open = 1;
        g_sw_sel = 0;
        printf("[DESK-SHELL] switcher open n=%d sel=0 win=%d\n",
               g_sw_n, g_wins[g_sw_idx[0]].win_id);
    } else {
        if (g_sw_n <= 0) { g_sw_open = 0; return; }
        g_sw_sel = (g_sw_sel + 1) % g_sw_n;
        printf("[DESK-SHELL] switcher select=%d n=%d win=%d\n",
               g_sw_sel, g_sw_n, g_wins[g_sw_idx[g_sw_sel]].win_id);
    }
    g_redraw = 1;
}

static void switcher_prev(void)
{
    if (!g_sw_open) {
        switcher_build();
        if (g_sw_n <= 0) {
            printf("[DESK-SHELL] switcher none ws=%d\n", g_ws);
            return;
        }
        g_sw_open = 1;
        g_sw_sel = g_sw_n - 1;
    } else {
        if (g_sw_n <= 0) { g_sw_open = 0; return; }
        g_sw_sel = (g_sw_sel + g_sw_n - 1) % g_sw_n;
    }
    printf("[DESK-SHELL] switcher select=%d n=%d win=%d\n",
           g_sw_sel, g_sw_n, g_wins[g_sw_idx[g_sw_sel]].win_id);
    g_redraw = 1;
}

static void switcher_commit(void)
{
    if (!g_sw_open) return;
    int idx = (g_sw_sel >= 0 && g_sw_sel < g_sw_n) ? g_sw_idx[g_sw_sel] : -1;
    if (idx >= 0 && idx < g_nwin) {
        int win_id = g_wins[idx].win_id;
        g_wins[idx].minimized = 0;
        g_wins[idx].sd_hidden = 0;
        raise_win(idx);
        g_sw_open = 0;
        printf("[DESK-SHELL] switcher commit win=%d sel=%d\n", win_id, g_sw_sel);
        g_redraw = 1;
    } else {
        g_sw_open = 0;
        printf("[DESK-SHELL] switcher cancel empty\n");
    }
}

static void switcher_cancel(void)
{
    if (!g_sw_open) return;
    g_sw_open = 0;
    printf("[DESK-SHELL] switcher cancel\n");
    g_redraw = 1;
}

static void switcher_card_rect(int i, int *rx, int *ry, int *rw, int *rh)
{
    int cols = g_sw_n <= 4 ? (g_sw_n > 0 ? g_sw_n : 1) : 4;
    int rows = (g_sw_n + cols - 1) / (cols > 0 ? cols : 1);
    int cw = 168, ch = 64, gap = 12;
    int total_w = cols * cw + (cols - 1) * gap;
    int total_h = rows * ch + (rows - 1) * gap;
    int x0 = ((int)g_fw - total_w) / 2;
    int y0 = ((int)g_fh - total_h) / 2 - 12;
    *rx = x0 + (i % cols) * (cw + gap);
    *ry = y0 + (i / cols) * (ch + gap);
    *rw = cw; *rh = ch;
}

static void switcher_mouse_down(int x, int y)
{
    if (!g_sw_open) return;
    for (int i = 0; i < g_sw_n; i++) {
        int cx, cy, cw, ch;
        switcher_card_rect(i, &cx, &cy, &cw, &ch);
        if (in_rect(x, y, cx, cy, cw, ch)) {
            g_sw_sel = i;
            printf("[DESK-SHELL] switcher click sel=%d win=%d\n",
                   i, g_wins[g_sw_idx[i]].win_id);
            switcher_commit();
            return;
        }
    }
    switcher_cancel();
}

/* -------------------------------------------------------------------------
 * P1-1: hpdesk 全局快捷键（对齐 kernel/arch/x86_64/hsinput.c hs_handle_shortcut
 * 与 hpdesk.c hpdesk_handle_key 的桌面键表）。
 * 修饰键来自 INPUT_UAPI_KEY 事件 buttons 高位（Ctrl/Shift/Alt/Win）；
 * F1-F12 事件码为 0xA0-0xAB，方向键 0x90-0x93，Delete=0x7F(USB)/0x98(PS2)。
 * 修饰键组合先于聚焦窗口消费；裸字母 L/T/C/W/Tab/数字/空格只在空桌面生效，
 * 避免应用文本输入被宿主抢键（ring3 应用在独立进程，宿主无消费回执）。
 * ----------------------------------------------------------------------- */
static int read_theme(void);
static int read_wallpaper(void);
static int read_sidebar_open(void);
static int color_reload(void);
static void launcher_toggle(void);

static int win_title_is(const shell_win_t *w, const char *title)
{
    return w && w->title[0] && strcmp(w->title, title) == 0;
}

/* Alt+Tab / Alt+Shift+Tab：按 win_id 稳定顺序循环当前工作区窗口（含最小化，选中即恢复）。
 * hpdesk 用切换器卡片选当前焦点并可循环；ring3 无按键抬起事件，直接改焦点更符合 Alt+Tab 预期。 */
static void hktop_cycle_focus(int dir)
{
    int ids[MAX_WINS], n = 0;
    for (int i = 0; i < g_nwin; i++)
        if (win_on_cur_ws(&g_wins[i])) ids[n++] = i;
    if (n <= 0) {
        printf("[DESK-SHELL] hotkey Alt+%sTab focus none\n", dir < 0 ? "Shift+" : "");
        return;
    }
    for (int i = 1; i < n; i++) {
        int v = ids[i];
        int j = i - 1;
        while (j >= 0 && g_wins[ids[j]].win_id > g_wins[v].win_id) {
            ids[j + 1] = ids[j];
            j--;
        }
        ids[j + 1] = v;
    }
    int cur = top_visible_win();
    int cur_id = cur >= 0 ? g_wins[cur].win_id : -1;
    int pos = -1;
    for (int i = 0; i < n; i++)
        if (g_wins[ids[i]].win_id == cur_id) { pos = i; break; }
    int np = (pos < 0) ? (dir < 0 ? n - 1 : 0)
                       : (pos + (dir < 0 ? n - 1 : 1)) % n;
    shell_win_t *w = &g_wins[ids[np]];
    int wid = w->win_id;
    w->minimized = 0;
    w->sd_hidden = 0;
    raise_win(ids[np]);
    g_redraw = 1;
    printf("[DESK-SHELL] hotkey Alt+%sTab focus win=%d from=%d n=%d\n",
           dir < 0 ? "Shift+" : "", wid, cur_id, n);
}

static void hktop_show_desktop(void)
{
    int ws = g_ws;
    int n = 0;
    if (!g_ws_show_desktop[ws]) {
        for (int i = 0; i < g_nwin; i++) {
            if (!win_on_cur_ws(&g_wins[i]) || win_hidden(&g_wins[i])) continue;
            g_wins[i].minimized = 1;
            g_wins[i].sd_hidden = 1;
            n++;
        }
        if (n > 0) g_ws_show_desktop[ws] = 1;
        printf("[DESK-SHELL] hotkey Win+D show-desktop action=hide hidden=%d ws=%d\n", n, ws);
    } else {
        for (int i = 0; i < g_nwin; i++) {
            if (!win_on_cur_ws(&g_wins[i]) || !g_wins[i].sd_hidden) continue;
            g_wins[i].sd_hidden = 0;
            g_wins[i].minimized = 0;
            n++;
        }
        g_ws_show_desktop[ws] = 0;
        if (g_ws_layout[ws] == LAYOUT_SINGLE || g_ws_layout[ws] == LAYOUT_TAB ||
            g_ws_layout[ws] == LAYOUT_TILE || g_ws_layout[ws] == LAYOUT_BSP ||
            g_ws_layout[ws] == LAYOUT_COLUMNS)
            layout_apply_ws(ws);
        printf("[DESK-SHELL] hotkey Win+D show-desktop action=restore restored=%d ws=%d\n", n, ws);
    }
    g_sw_open = 0;
    ctx_close(0, 0);
    g_redraw = 1;
}

static void hktop_close_focused(void)
{
    int ti = top_visible_win();
    if (ti < 0) {
        printf("[DESK-SHELL] hotkey Ctrl+W close none\n");
        return;
    }
    int wid = g_wins[ti].win_id;
    const char *title = g_wins[ti].title;
    send_close_to_win(&g_wins[ti]);
    printf("[DESK-SHELL] hotkey Ctrl+W close win=%d title=%s\n", wid, title);
    g_redraw = 1;
}

/* Ctrl+S 只对 Editor/Notes 转发保存（合成 F5，两应用都走保存动作）；其它焦点返回 0 走原键路。 */
static int hktop_save_focused(void)
{
    int ti = top_visible_win();
    if (ti < 0) return 0;
    if (!win_title_is(&g_wins[ti], "EDITOR") && !win_title_is(&g_wins[ti], "NOTES"))
        return 0;
    int wid = g_wins[ti].win_id;
    send_event_to_win(&g_wins[ti], HDESK_EV_KEY, 0xA4, 0, 0, 0);
    printf("[DESK-SHELL] hotkey Ctrl+S save win=%d title=%s key=F5\n",
           wid, g_wins[ti].title);
    g_redraw = 1;
    return 1;
}

static void hktop_snap_focused(int dir)
{
    const char *side = dir < 0 ? "Left" : "Right";
    int ti = top_visible_win();
    if (ti < 0) {
        printf("[DESK-SHELL] hotkey Win+%s snap none\n", side);
        return;
    }
    shell_win_t *w = &g_wins[ti];
    if (w->fullscreen) {
        printf("[DESK-SHELL] hotkey Win+%s snap ignored win=%d reason=fullscreen\n",
               side, w->win_id);
        return;
    }
    int mode = dir < 0 ? 1 : 2;
    if (w->snapped == mode) {
        int wid = w->win_id;
        restore_from_snap(w);
        printf("[DESK-SHELL] hotkey Win+%s snap restore win=%d\n", side, wid);
        g_redraw = 1;
        return;
    }
    printf("[DESK-SHELL] hotkey Win+%s snap win=%d\n", side, w->win_id);
    snap_apply(w, mode);
}

static void hktop_fullscreen(void)
{
    int ti = top_visible_win();
    if (ti < 0) {
        printf("[DESK-SHELL] hotkey F8 fullscreen none\n");
        return;
    }
    shell_win_t *w = &g_wins[ti];
    if (!w->fullscreen && !win_fullscreen_allowed(w)) {
        printf("[DESK-SHELL] fullscreen denied win=%d app=%s reason=no-fullscreen-cap src=F8\n",
               w->win_id, win_app_name(w));
        return;
    }
    printf("[DESK-SHELL] hotkey F8 fullscreen win=%d on=%d\n",
           w->win_id, !w->fullscreen);
    toggle_fullscreen_win(w);
}

static void hktop_panel_toggle(int code)
{
    if (code == 0xA1) {                         /* F2 top_bar */
        int cur = read_topbar_mode();
        int nw = (cur == 0) ? 2 : 0;
        write_digit_file("/data/k2_topbar", nw);
        printf("[DESK-SHELL] hotkey F2 panel=top_bar mode=%d(%s)\n",
               nw, g_topbar_names[nw]);
    } else if (code == 0xA2) {                  /* F3 dynamic_island */
        g_panel_island = !g_panel_island;
        write_digit_file(PANEL_ISLAND_PATH, g_panel_island);
        printf("[DESK-SHELL] hotkey F3 panel=dynamic_island enabled=%d\n",
               g_panel_island);
    } else if (code == 0xA3) {                  /* F4 dock(taskbar/dock) */
        g_panel_taskbar = !g_panel_taskbar;
        write_digit_file(g_panel_paths[4], g_panel_taskbar);
        printf("[DESK-SHELL] hotkey F4 panel=dock enabled=%d\n", g_panel_taskbar);
    } else if (code == 0xA4) {                  /* F5 desktop_clock */
        g_panel_clock = !g_panel_clock;
        write_digit_file(g_panel_paths[2], g_panel_clock);
        printf("[DESK-SHELL] hotkey F5 panel=desktop_clock enabled=%d\n", g_panel_clock);
    } else if (code == 0xA5) {                  /* F6 weather */
        g_panel_weather = !g_panel_weather;
        write_digit_file(g_panel_paths[1], g_panel_weather);
        printf("[DESK-SHELL] hotkey F6 panel=weather enabled=%d\n", g_panel_weather);
    } else if (code == 0xA6) {                  /* F7 sidebar */
        g_panel_sidebar = !g_panel_sidebar;
        write_digit_file(g_panel_paths[0], g_panel_sidebar);
        if (!g_panel_sidebar) g_sidebar_open = 0;
        else g_sidebar_open = read_sidebar_open();
        printf("[DESK-SHELL] hotkey F7 panel=sidebar enabled=%d\n", g_panel_sidebar);
    }
    g_redraw = 1;
}

/* Ctrl+T: 主题循环（hpdesk hpdesk_toggle_theme 1→2→3→1）。 */
static void hktop_theme_cycle(void)
{
    int cur = read_theme();
    int next = cur >= 3 ? 1 : cur + 1;
    write_digit_file("/data/k2_theme", next);
    color_reload();
    printf("[DESK-SHELL] hotkey Ctrl+T theme=%d\n", next);
    g_redraw = 1;
}

/* 空桌面 T: 浅/深切换（hpdesk 单键 T；WARM AMBER 归到浅色侧再切深色）。 */
static void hktop_theme_toggle_light_dark(void)
{
    int cur = read_theme();
    int next = (cur == 2) ? 1 : 2;
    write_digit_file("/data/k2_theme", next);
    color_reload();
    printf("[DESK-SHELL] hotkey T theme=%d\n", next);
    g_redraw = 1;
}

/* 空桌面 C: 循环强调色源（0..7 预设 → 8 AUTO → 9 THEME → 0），落
 * /data/k2_colors.conf 后即时 color_reload，Settings Appearance 同步显示。 */
static void hktop_accent_cycle(void)
{
    hui_color_cfg_t c;
    hui_color_cfg_load(&c);
    int cur = c.accent;
    if (cur < 0 || cur > 9) cur = 9;
    c.accent = (cur >= 9) ? 0 : cur + 1;
    hui_color_cfg_save(&c);
    color_reload();
    printf("[DESK-SHELL] hotkey C accent=%d\n", c.accent);
    g_redraw = 1;
}

/* 空桌面 W: 循环壁纸 0..5（PNG×3 / DUSK / OCEAN / SOLID）。 */
static void hktop_wallpaper_cycle(void)
{
    int cur = read_wallpaper();
    int next = (cur + 1) % 6;
    write_digit_file("/data/k2_wallpaper", next);
    color_reload();
    printf("[DESK-SHELL] hotkey W wallpaper=%d\n", next);
    g_redraw = 1;
}

/* 空桌面 Tab: 切侧栏 Apps/Weather 标签。 */
static void hktop_sidebar_tab_cycle(void)
{
    g_side_tab = (g_side_tab + 1) % 2;
    g_side_scroll = 0;
    printf("[DESK-SHELL] hotkey Tab sidebar_tab=%d\n", g_side_tab);
    g_redraw = 1;
}

static void handle_input(void)
{
    static int first_poll = 1;
    input_uapi_event_t ev;
    /* 每轮最多取 8 条，避免高事件率把合成主循环卡在输入泵里。
     * force 只在第一次 poll 传 1：sys_input64_poll 的 force=1 会无条件
     * 生成一条鼠标事件，每轮都传会把主循环变成持续重绘。 */
    for (int i = 0; i < 8; i++) {
        int force = first_poll;
        first_poll = 0;
        uint64_t n = syscall2(SYS_INPUT_POLL, (uint64_t)(uintptr_t)&ev,
                              (uint64_t)force);
        if ((int64_t)n != 1) break;
        /* S3c-2c: 输入事件物理坐标 → 逻辑界面坐标（合成器其余命中/窗口坐标全是逻辑）。 */
        if (ev.type == INPUT_UAPI_MOUSE) {
            ev.x = (uint32_t)((int)ev.x * 100 / g_ui_scale_pct);
            ev.y = (uint32_t)((int)ev.y * 100 / g_ui_scale_pct);
        }
        uint64_t now_sec = time();
        /* S3c-1: 屏保黑屏时任意输入唤醒，且该次输入不穿透到桌面/应用；
         * 若由鼠标按键按下唤醒，后续抬起事件也吞掉，直到主按键全部释放。 */
        if (g_saver_swallow_mouse) {
            if (ev.type == INPUT_UAPI_MOUSE) {
                g_cursor_x = (int)ev.x;
                g_cursor_y = (int)ev.y;
                g_prev_buttons = ev.buttons;
                if ((ev.buttons & 3u) == 0) g_saver_swallow_mouse = 0;
                g_last_activity_sec = now_sec;
                g_redraw = 1;
                continue;
            }
        }
        if (g_saver_active) {
            if (ev.type == INPUT_UAPI_MOUSE) {
                g_cursor_x = (int)ev.x;
                g_cursor_y = (int)ev.y;
                g_prev_buttons = ev.buttons;
                if (ev.buttons & 3u) g_saver_swallow_mouse = 1;
                printf("[SCREENSAVER] wake type=mouse x=%d y=%d buttons=%u\n",
                       (int)ev.x, (int)ev.y, (unsigned)ev.buttons);
            } else {
                printf("[SCREENSAVER] wake type=key code=0x%x\n", (unsigned)ev.code);
            }
            g_saver_active = 0;
            g_last_activity_sec = now_sec;
            g_redraw = 1;
            continue;
        }
        g_last_activity_sec = now_sec;
        if (ev.type == INPUT_UAPI_KEY) {
            if (oobe_ui_active()) {
                oobe_ui_handle_key((int)ev.code);
                oobe_poll_completed();
                g_redraw = 1;
                continue;
            }
            if (g_locked) {
                lock_handle_key((int)ev.code);
                g_redraw = 1;
                continue;
            }
            if (g_ext_err[0]) {
                if (ev.code == 27 || ev.code == '\n' || ev.code == '\r' || ev.code == 32)
                    runapp_dialog_dismiss();
                g_redraw = 1;
                continue;
            }
            if (g_launcher_open) {
                launcher_handle_key((int)ev.code);
                g_redraw = 1;
                continue;
            }
            if (g_sw_open) {
                if (ev.code == 27) switcher_cancel();
                else if (ev.code == 0xA0 || ev.code == '\t' || ev.code == 0x0F) {
                    if (ev.buttons & INPUT_UAPI_MOD_SHIFT) switcher_prev();
                    else switcher_next();
                } else if (ev.code == '\n' || ev.code == '\r') switcher_commit();
                g_redraw = 1;
                continue;
            }
            if (overlays_handle_key((int)ev.code)) {
                g_redraw = 1;
                continue;
            }
            if (g_ctx.open) {
                ctx_handle_key((int)ev.code);
                g_redraw = 1;
                continue;
            }
            /* S3b-5: 输入法先于桌面快捷键/聚焦窗口消费（Ctrl+Space/Esc/拼音/候选）。 */
            if (ime_handle_key((int)ev.code, (int)ev.buttons)) {
                g_redraw = 1;
                continue;
            }
            /* P1-1: 桌面快捷键对齐 hpdesk（修饰键组合 + F 键 + 空桌面裸键）。 */
            int code = (int)ev.code;
            unsigned mods = (unsigned)ev.buttons & INPUT_UAPI_MOD_MASK;
            int ctrl = (mods & INPUT_UAPI_MOD_CTRL) != 0;
            int shift = (mods & INPUT_UAPI_MOD_SHIFT) != 0;
            int alt = (mods & INPUT_UAPI_MOD_ALT) != 0;
            int winm = (mods & INPUT_UAPI_MOD_WIN) != 0;
            int plain = (mods & ~(unsigned)INPUT_UAPI_MOD_SHIFT) == 0;

            if (plain && code == 0xA0) { switcher_next(); continue; } /* F1 切换器 */

            /* --- 修饰键组合（先于聚焦窗口） --- */
            if (alt && !ctrl && (code == '\t' || code == 0x0F)) {
                hktop_cycle_focus(shift ? -1 : 1);
                continue;
            }
            if (ctrl && alt && (code == 0x7F || code == 0x98)) { /* Delete */
                lock_enter();
                printf("[DESK-SHELL] hotkey Ctrl+Alt+Delete lock\n");
                g_redraw = 1;
                continue;
            }
            if (ctrl && alt && (code == 0x90 || code == 0xE3 ||
                                code == 0x91 || code == 0xE2)) {
                int dir = (code == 0x90 || code == 0xE3) ? 1 : -1;
                printf("[DESK-SHELL] hotkey Ctrl+Alt+%s workspace_delta=%d\n",
                       dir > 0 ? "Up" : "Down", dir);
                workspace_delta(dir);
                continue;
            }
            if (ctrl && !alt && (code == '\t' || code == 0x0F)) {
                printf("[DESK-SHELL] hotkey Ctrl+%sTab workspace_delta=%d\n",
                       shift ? "Shift+" : "", shift ? -1 : 1);
                workspace_delta(shift ? -1 : 1);
                continue;
            }
            if (ctrl && !alt && (code == 'w' || code == 'W')) {
                hktop_close_focused();
                continue;
            }
            if (ctrl && !alt && (code == 's' || code == 'S')) {
                if (hktop_save_focused()) continue;
                /* 非 Editor/Notes：保持原键路下发给聚焦应用。 */
            }
            if (ctrl && !alt && (code == 'l' || code == 'L')) {
                lock_enter();
                printf("[DESK-SHELL] hotkey Ctrl+L lock\n");
                g_redraw = 1;
                continue;
            }
            if (ctrl && !alt && (code == 't' || code == 'T')) {
                hktop_theme_cycle();
                continue;
            }
            if (ctrl && !alt && (code == 'e' || code == 'E')) {
                printf("[DESK-SHELL] hotkey Ctrl+E open editor\n");
                launch_app(g_app_paths[6]);
                continue;
            }
            if (ctrl && !alt && code >= '1' && code <= '9') {
                int want = code - '1';
                if (want < NUM_WS) switch_workspace(want);
                printf("[DESK-SHELL] hotkey Ctrl+%c workspace=%d%s\n",
                       code, want, want < NUM_WS ? "" : " ignored");
                continue;
            }
            if (winm && !ctrl && !alt) {
                if (code == 'e' || code == 'E') {
                    printf("[DESK-SHELL] hotkey Win+E open files\n");
                    launch_app(g_app_paths[1]);
                    continue;
                }
                if (code == 't' || code == 'T') {
                    printf("[DESK-SHELL] hotkey Win+T open terminal\n");
                    launch_app(g_app_paths[0]);
                    continue;
                }
                if (code == 'c' || code == 'C') {
                    printf("[DESK-SHELL] hotkey Win+C open editor\n");
                    launch_app(g_app_paths[6]);
                    continue;
                }
                if (code == 'm' || code == 'M') {
                    printf("[DESK-SHELL] hotkey Win+M open tasks\n");
                    launch_app(g_app_paths[2]);
                    continue;
                }
                if (code == 'd' || code == 'D') { hktop_show_desktop(); continue; }
                if (code == 'l' || code == 'L') {
                    lock_enter();
                    printf("[DESK-SHELL] hotkey Win+L lock\n");
                    g_redraw = 1;
                    continue;
                }
                if (code == 'r' || code == 'R') {
                    printf("[DESK-SHELL] hotkey Win+R launcher\n");
                    launcher_toggle();
                    continue;
                }
                if (code == 0x92 || code == 0xE2) { hktop_snap_focused(-1); continue; }
                if (code == 0x93 || code == 0xE3) { hktop_snap_focused(1); continue; }
            }

            /* --- F2-F12（bare；hpdesk 面板开关 / 全屏 / 新建窗口） --- */
            if (plain && code >= 0xA1 && code <= 0xA6) {
                int ti_f = top_visible_win();
                /* Notes F2=清空 按 hpdesk 基线让给便签（其余窗口下 F2 仍切顶栏）。 */
                if (code == 0xA1 && ti_f >= 0 &&
                    win_title_is(&g_wins[ti_f], "NOTES")) {
                    send_event_to_win(&g_wins[ti_f], HDESK_EV_KEY, code, 0, 0, 0);
                    printf("[DESK-SHELL] hotkey F2 yield to NOTES win=%d\n",
                           g_wins[ti_f].win_id);
                    g_redraw = 1;
                    continue;
                }
                /* Editor F5=保存 / F6=重载 优先让给编辑器（hpdesk 同源 Ctrl+S 落 Editor）。 */
                if ((code == 0xA4 || code == 0xA5) && ti_f >= 0 &&
                    win_title_is(&g_wins[ti_f], "EDITOR")) {
                    send_event_to_win(&g_wins[ti_f], HDESK_EV_KEY, code, 0, 0, 0);
                    printf("[DESK-SHELL] hotkey F%d yield to EDITOR win=%d\n",
                           code - 0xA0, g_wins[ti_f].win_id);
                    g_redraw = 1;
                    continue;
                }
                hktop_panel_toggle(code);
                continue;
            }
            if (plain && code == 0xA7) { hktop_fullscreen(); continue; } /* F8 */
            if (plain && code == 0xA8) {                                /* F9 */
                int ti_f = top_visible_win();
                if (ti_f >= 0 && win_title_is(&g_wins[ti_f], "FILES")) {
                    send_event_to_win(&g_wins[ti_f], HDESK_EV_KEY, code, 0, 0, 0);
                    printf("[DESK-SHELL] hotkey F9 yield to FILES win=%d\n",
                           g_wins[ti_f].win_id);
                    g_redraw = 1;
                } else {
                    int nm = (g_ws_layout[g_ws] == LAYOUT_COLUMNS) ?
                             LAYOUT_TILE : LAYOUT_COLUMNS;
                    printf("[DESK-SHELL] hotkey F9 layout toggle mode=%s\n",
                           layout_mode_name(nm));
                    layout_set_ws(g_ws, nm, "F9");
                }
                continue;
            }
            if (plain && code == 0xA9) {                                /* F10 */
                if (g_ws_layout[g_ws] == LAYOUT_COLUMNS) {
                    columns_cycle_focus(1);
                } else {
                    printf("[DESK-SHELL] hotkey F10 ignored reason=not-columns layout=%s\n",
                           layout_mode_name(g_ws_layout[g_ws]));
                }
                continue;
            }
            if (plain && code == 0xAA) {                                /* F11 */
                printf("[DESK-SHELL] hotkey F11 open files\n");
                launch_app(g_app_paths[1]);
                continue;
            }
            if (plain && code == 0xAB) {                                /* F12 */
                printf("[DESK-SHELL] hotkey F12 open terminal\n");
                launch_app(g_app_paths[0]);
                continue;
            }

            int ti = top_visible_win();
            if (ti >= 0) {
                send_event_to_win(&g_wins[ti], HDESK_EV_KEY,
                                  (int)ev.code, 0, 0, (int)ev.buttons);
                g_redraw = 1;
            } else if (ev.code == 27 && g_sidebar_open) {
                sidebar_set_open(0);
                g_redraw = 1;
            } else if (plain && ev.code >= '1' && ev.code <= '0' + NUM_WS) {
                /* 空桌面数字键切换工作区（hpdesk 同源语义）。 */
                printf("[DESK-SHELL] hotkey %c workspace=%d\n",
                       (char)ev.code, (int)ev.code - '1');
                switch_workspace((int)ev.code - '1');
                g_redraw = 1;
            } else if (plain && ev.code == 32) {
                /* 空桌面空格：hpdesk 同源启动器入口。 */
                launcher_toggle();
            } else if (plain && (ev.code == 'l' || ev.code == 'L')) {
                lock_enter();
                printf("[DESK-SHELL] hotkey L lock\n");
                g_redraw = 1;
            } else if (plain && (ev.code == 't' || ev.code == 'T')) {
                hktop_theme_toggle_light_dark();
            } else if (plain && (ev.code == 'c' || ev.code == 'C')) {
                hktop_accent_cycle();
            } else if (plain && (ev.code == 'w' || ev.code == 'W')) {
                hktop_wallpaper_cycle();
            } else if (plain && (ev.code == '\t' || ev.code == 0x0F)) {
                hktop_sidebar_tab_cycle();
            } else if (plain && g_sidebar_open && sidebar_key_scroll((int)ev.code)) {
                g_redraw = 1;
            }
            /* 空桌面 ESC 不再退出桌面（最终桌面不允许误触退出）。 */
        } else if (ev.type == INPUT_UAPI_MOUSE) {
            g_cursor_x = ev.x;
            g_cursor_y = ev.y;
            int lbtn = (ev.buttons & 1u) != 0;
            int rbtn = (ev.buttons & 2u) != 0;
            int down = lbtn && !(g_prev_buttons & 1u);
            int up = !lbtn && (g_prev_buttons & 1u);
            int right_down = rbtn && !(g_prev_buttons & 2u);
            int wheel = (int32_t)ev.code;   /* P2-2: signed 滚轮增量（正=上滚） */
            g_prev_buttons = ev.buttons;

            if (oobe_ui_active()) {
                oobe_ui_handle_mouse(ev.x, ev.y, down, up);
                oobe_poll_completed();
                g_redraw = 1;
                continue;
            }

            if (g_locked) {
                lock_handle_mouse(ev.x, ev.y, down, up);
                g_redraw = 1;
                continue;
            }

            if (g_ext_err[0]) {
                if (down && runapp_dialog_ok_hit(ev.x, ev.y)) runapp_dialog_dismiss();
                g_redraw = 1;
                continue;
            }

            /* S3b-5: 候选条点击优先于启动器/顶栏/窗口；抬起一并吞掉防穿透。 */
            if (g_ime_swallow_up) {
                if (!lbtn) g_ime_swallow_up = 0;
                g_redraw = 1;
                continue;
            }
            if (down && ime_mouse_down(ev.x, ev.y)) {
                g_ime_swallow_up = 1;
                g_redraw = 1;
                continue;
            }

            if (g_launcher_open) {
                if (wheel) {
                    if (launcher_wheel_scroll(wheel)) {
                        printf("[DESK-SHELL] launcher wheel delta=%d scroll=%d\n",
                               wheel, g_launcher_scroll);
                    }
                } else if (down) {
                    launcher_mouse_down(ev.x, ev.y);
                }
                g_redraw = 1;
                continue;
            }

            if (g_sw_open) {
                if (down) switcher_mouse_down(ev.x, ev.y);
                else if (right_down) switcher_cancel();
                g_redraw = 1;
                continue;
            }

            /* S3a: 控制中心/电源菜单/通知中心/电池面板/toast 优先于窗口。 */
            if (overlays_handle_mouse(ev.x, ev.y, lbtn, down, up, right_down, wheel)) {
                g_redraw = 1;
                continue;
            }

            /* 右键：窗口内容区转发给应用（文件管理器属性菜单等）；标题栏、
             * 窗口边缘/桌面空白才打开合成器上下文菜单（单层，贴边翻转）。 */
            if (right_down) {
                /* S3e-3: Dock 可见时右键不穿透到桌面上下文菜单。 */
                if (hit_dock(ev.x, ev.y) != -1) { g_redraw = 1; continue; }
                printf("[DESK-SHELL] right click at=%d,%d ctx_open=%d\n",
                       ev.x, ev.y, g_ctx.open);
                if (g_ctx.open) {
                    ctx_close(5, 1);
                } else {
                    g_drag_id = 0;
                    g_snap_preview = 0;
                    int wi = hit_window(ev.x, ev.y);
                    int forwarded = 0;
                    if (wi >= 0) {
                        shell_win_t *rw = &g_wins[wi];
                        int cy0 = rw->fullscreen ? 0 : rw->y + HDESK_TITLE_H;
                        int cy1 = cy0 + rw->h;
                        int cw = rw->win_id;
                        if (ev.y >= cy0 && ev.y < cy1) {
                            raise_win(wi);
                            int ni = find_win_by_id(cw);
                            if (ni >= 0) {
                                shell_win_t *w = &g_wins[ni];
                                int lx = ev.x - w->x;
                                int ly = ev.y - (w->fullscreen ? 0 : w->y + HDESK_TITLE_H);
                                if (w->w != w->surf_w && w->w > 0)
                                    lx = lx * w->surf_w / w->w;
                                if (w->h != w->surf_h && w->h > 0)
                                    ly = ly * w->surf_h / w->h;
                                send_event_to_win(w, HDESK_EV_MOUSE, 0, lx, ly,
                                                  (int)ev.buttons);
                                printf("[DESK-SHELL] right click forwarded win=%d at=%d,%d\n",
                                       w->win_id, lx, ly);
                                forwarded = 1;
                            }
                        }
                    }
                    if (!forwarded) {
                        wi = hit_window(ev.x, ev.y);
                        if (wi >= 0) {
                            raise_win(wi);
                            wi = hit_window(ev.x, ev.y);
                            ctx_open(ev.x, ev.y, 1, g_wins[wi].win_id);
                        } else {
                            ctx_open(ev.x, ev.y, 0, 0);
                        }
                    }
                }
                g_redraw = 1;
                continue;
            }

            /* 菜单打开期间独占鼠标：项内点击执行，项外点击关闭，移动更新
             * hover 并维护 24px 容错热区/延迟关闭计时。 */
            if (g_ctx.open) {
                if (wheel) { g_redraw = 1; continue; }
                if (down) {
                    int it = ctx_item_at(ev.x, ev.y);
                    if (it >= 0) {
                        ctx_execute(it);
                    } else {
                        printf("[DESK-SHELL] ctx outside click at=%d,%d\n", ev.x, ev.y);
                        ctx_close(1, 1);
                    }
                    g_redraw = 1;
                    continue;
                }
                if (up) { g_redraw = 1; continue; }
                ctx_mouse_move(ev.x, ev.y);
                g_redraw = 1;
                continue;
            }

            /* P2-2 / OPEN-DESK-WHEEL-01: 滚轮路由（优先级：侧栏 → 窗口 → Columns 横滚）。
             * 滚轮事件不改按钮状态，因此不会触发 down/up 点击语义。 */
            if (wheel != 0) {
                if (g_sidebar_open &&
                    in_rect(ev.x, ev.y, sidebar_x(), sidebar_y(), sidebar_w(), sidebar_h())) {
                    int changed = sidebar_wheel_scroll(wheel);
                    printf("[DESK-SHELL] sidebar wheel delta=%d scroll=%d changed=%d tab=%d\n",
                           wheel, g_side_scroll, changed, g_side_tab);
                    g_redraw = 1;
                    continue;
                }
                int wi = hit_window(ev.x, ev.y);
                if (wi < 0) {
                    if (g_ws_layout[g_ws] == LAYOUT_COLUMNS) {
                        columns_scroll(wheel < 0 ? 1 : -1);
                    } else {
                        printf("[DESK-SHELL] wheel delta=%d at=%d,%d ignored layout=%s\n",
                               wheel, ev.x, ev.y, layout_mode_name(g_ws_layout[g_ws]));
                    }
                    g_redraw = 1;
                    continue;
                }
                int wid = g_wins[wi].win_id;
                raise_win(wi);
                int ni = find_win_by_id(wid);
                if (ni >= 0) {
                    shell_win_t *w = &g_wins[ni];
                    int lx = ev.x - w->x;
                    int ly = ev.y - (w->fullscreen ? 0 : w->y + HDESK_TITLE_H);
                    if (w->w != w->surf_w && w->w > 0)
                        lx = lx * w->surf_w / w->w;
                    if (w->h != w->surf_h && w->h > 0)
                        ly = ly * w->surf_h / w->h;
                    send_event_to_win(w, HDESK_EV_MOUSE, wheel, lx, ly,
                                      (int)ev.buttons);
                    printf("[DESK-SHELL] wheel forwarded win=%d delta=%d at=%d,%d\n",
                           w->win_id, wheel, lx, ly);
                }
                g_redraw = 1;
                continue;
            }

            /* 边缘缩放中：按抓边调整 x/y/w/h，不把事件转发给应用。 */
            if (g_resize_id > 0 && lbtn) {
                int di = find_win_by_id(g_resize_id);
                if (di >= 0) {
                    shell_win_t *w = &g_wins[di];
                    int dx = ev.x - g_resize_sx;
                    int dy = ev.y - g_resize_sy;
                    int nx = g_resize_x, ny = g_resize_y;
                    int nw = g_resize_w, nh = g_resize_h;
                    const int minw = w->min_w > 0 ? w->min_w : DESK_GENERIC_MIN_W;
                    const int minh = w->min_h > 0 ? w->min_h : DESK_GENERIC_MIN_H;
                    if (g_resize_edges & 1) {
                        nx = g_resize_x + dx;
                        nw = g_resize_w - dx;
                        if (nx < 4) { nw -= 4 - nx; nx = 4; }
                        if (nw < minw) { nx = g_resize_x + g_resize_w - minw; nw = minw; }
                    }
                    if (g_resize_edges & 2) {
                        nw = g_resize_w + dx;
                        int maxw = (int)g_fw - 4 - nx;
                        if (nw > maxw) nw = maxw;
                        if (nw < minw) nw = minw;
                    }
                    if (g_resize_edges & 4) {
                        ny = g_resize_y + dy;
                        nh = g_resize_h - dy;
                        if (ny < work_top()) { nh -= work_top() - ny; ny = work_top(); }
                        if (nh < minh) { ny = g_resize_y + g_resize_h - minh; nh = minh; }
                    }
                    if (g_resize_edges & 8) {
                        nh = g_resize_h + dy;
                        int maxh = work_bottom() - (ny + HDESK_TITLE_H);
                        if (nh > maxh) nh = maxh;
                        if (nh < minh) nh = minh;
                    }
                    w->x = nx; w->y = ny; w->w = nw; w->h = nh;
                }
                g_redraw = 1;
                continue;
            }
            if (g_resize_id > 0 && up) {
                int di = find_win_by_id(g_resize_id);
                if (di >= 0) {
                    printf("[DESK-SHELL] resize end win=%d x=%d y=%d w=%d h=%d\n",
                           g_wins[di].win_id, g_wins[di].x, g_wins[di].y,
                           g_wins[di].w, g_wins[di].h);
                    sync_window_surface(&g_wins[di]);
                }
                g_resize_id = 0;
                g_redraw = 1;
                continue;
            }
            if (g_resize_id > 0 && !lbtn) {
                /* 鼠标松开事件丢失时的兜底：同样触发一次原生 reflow。 */
                int di = find_win_by_id(g_resize_id);
                if (di >= 0) sync_window_surface(&g_wins[di]);
                g_resize_id = 0;
                g_redraw = 1;
            }

            /* 拖拽中：移动窗口并计算贴靠预览（左/右半屏、顶边最大化）。 */
            if (g_drag_id > 0 && lbtn) {
                int di = find_win_by_id(g_drag_id);
                if (di >= 0) {
                    shell_win_t *w = &g_wins[di];
                    w->x = ev.x - g_drag_dx;
                    w->y = ev.y - g_drag_dy;
                    clamp_win(w);
                    int np = 0;
                    if (ev.y <= work_top() + 4) np = 3;
                    else if (ev.x <= 10) np = 1;
                    else if (ev.x >= (int)g_fw - 10) np = 2;
                    if (np != g_snap_preview) {
                        g_snap_preview = np;
                        printf("[DESK-SHELL] snap preview=%s\n", snap_preview_name(np));
                    }
                }
                g_redraw = 1;
                continue;
            }
            if (up && g_drag_id > 0) {
                int di = find_win_by_id(g_drag_id);
                if (di >= 0) {
                    int mode = g_snap_preview;
                    int win_id = g_wins[di].win_id;
                    if (mode) snap_apply(&g_wins[di], mode);
                    printf("[DESK-SHELL] drag end win=%d x=%d y=%d snap=%s\n",
                           win_id, g_wins[di].x, g_wins[di].y, snap_preview_name(mode));
                }
                g_drag_id = 0;
                g_snap_preview = 0;
                g_redraw = 1;
                continue;
            }
            if (up) g_drag_id = 0;

            if (down) {
                /* P2-2: TAB 布局标签条点击切换焦点页。 */
                int tbi = tab_strip_hit(ev.x, ev.y);
                if (tbi >= 0) {
                    printf("[DESK-SHELL] tab click win=%d\n", g_wins[tbi].win_id);
                    raise_win(tbi);
                    g_redraw = 1;
                    continue;
                }
                /* hpdesk-style left sidebar overlay */
                if (!g_sidebar_open) {
                    if (g_panel_sidebar &&
                        in_rect(ev.x, ev.y, sidebar_x(), sidebar_y(), 34, 78) &&
                        hit_window(ev.x, ev.y) < 0) {
                        g_side_tab = 0;
                        g_side_scroll = 0;
                        sidebar_set_open(1);
                        g_redraw = 1;
                        continue;
                    }
                } else if (in_rect(ev.x, ev.y, sidebar_x(), sidebar_y(), sidebar_w(), sidebar_h())) {
                    int sby_tab = sidebar_y() + (sidebar_compact() ? 8 : 12);
                    int sbh_tab = sidebar_compact() ? 24 : 28;
                    int tab_w = (sidebar_w() - 24 - 28) / 2;
                    if (in_rect(ev.x, ev.y, sidebar_x() + sidebar_w() - 40, sby_tab - 2,
                                36, sbh_tab + 4)) {
                        sidebar_set_open(0);
                        g_redraw = 1;
                        continue;
                    }
                    if (in_rect(ev.x, ev.y, sidebar_x() + 12, sby_tab,
                                tab_w - 4, sbh_tab)) {
                        g_side_tab = 0;
                        g_side_scroll = 0;
                        g_redraw = 1;
                        continue;
                    }
                    if (in_rect(ev.x, ev.y, sidebar_x() + 12 + tab_w, sby_tab,
                                tab_w - 4, sbh_tab)) {
                        g_side_tab = 1;
                        g_side_scroll = 0;
                        g_redraw = 1;
                        continue;
                    }
                    if (sidebar_scrollbar_hit(ev.x, ev.y)) {
                        sidebar_scroll_to_y(ev.y);
                        printf("[DESK-SHELL] sidebar scroll=%d\n", g_side_scroll);
                        g_redraw = 1;
                        continue;
                    }
                    int tile = sidebar_tile_at(ev.x, ev.y);
                    if (tile >= 0) {
                        printf("[DESK-SHELL] app tile clicked idx=%d\n", tile);
                        launch_tile(tile);
                        sidebar_set_open(0);
                        g_redraw = 1;
                        continue;
                    }
                    continue;
                } else {
                    sidebar_set_open(0);
                    g_redraw = 1;
                }

                /* 顶栏工作区胶囊优先于宽泛的 APPS 启动器热区（x10..210）。 */
                int tws = hit_topbar_ws(ev.x, ev.y);
                if (tws >= 0) {
                    if (tws != g_ws) {
                        printf("[DESK-SHELL] topbar workspace dot clicked slot=%d\n", tws);
                        switch_workspace(tws);
                    }
                    g_redraw = 1;
                    continue;
                }

                /* 顶栏图标（含窄顶栏回退到左区的托盘胶囊）优先于宽泛的
                 * APPS 启动器热区，避免 200% 下点托盘误开启动器。 */
                if (topbar_handle_down(ev.x, ev.y)) {
                    g_redraw = 1;
                    continue;
                }

                if (hit_launcher_button(ev.x, ev.y)) {
                    launcher_toggle();
                    continue;
                }

                /* S3e-3: Dock 在悬停可见时优先于任务栏/窗口；背景点击一并吞掉。 */
                int dk = hit_dock(ev.x, ev.y);
                if (dk != -1) {
                    if (dk >= 0) {
                        printf("[DESK-SHELL] dock icon clicked app_idx=%d app=%s\n",
                               dk, g_app_paths[dk]);
                        launch_app(g_app_paths[dk]);
                    }
                    g_drag_id = 0;
                    g_redraw = 1;
                    continue;
                }

                /* 任务栏：点 chip 恢复最小化并抬升（只列当前工作区窗口）。 */
                int tb = hit_taskbar(ev.x, ev.y);
                if (tb >= 0) {
                    g_wins[tb].minimized = 0;
                    g_wins[tb].sd_hidden = 0;
                    printf("[DESK-SHELL] taskbar restore win=%d ws=%d\n",
                           g_wins[tb].win_id, g_ws);
                    raise_win(tb);
                    g_drag_id = 0;
                    g_redraw = 1;
                    continue;
                }

                /* 底部工作区胶囊：点击切换工作区。 */
                int wd = hit_ws_dot(ev.x, ev.y);
                if (wd >= 0) {
                    printf("[DESK-SHELL] workspace dot clicked slot=%d\n", wd);
                    switch_workspace(wd);
                    g_redraw = 1;
                    continue;
                }
                if (hit_window(ev.x, ev.y) < 0) {
                    int ww = hit_widget_ws(ev.x, ev.y);
                    if (ww >= 0) {
                        printf("[DESK-SHELL] widget workspace clicked slot=%d\n", ww);
                        switch_workspace(ww);
                        g_redraw = 1;
                        continue;
                    }
                }

                if (hit_window(ev.x, ev.y) < 0 && hit_weather_card(ev.x, ev.y)) {
                    g_sidebar_open = 1;
                    g_side_tab = 1;
                    g_redraw = 1;
                    continue;
                }

                /* 边缘缩放优先于标题栏拖拽/应用点击；只对最上层命中窗口
                 * （或桌面空白处最上层可抓边窗口）生效，避免隔空缩放底层窗口。 */
                int idx = hit_window(ev.x, ev.y);
                int ef = 0;
                int ri = -1;
                if (idx >= 0) {
                    ef = win_edge_flags(&g_wins[idx], ev.x, ev.y);
                    if (ef) ri = idx;
                } else {
                    ri = hit_resize_edge(ev.x, ev.y, &ef);
                }
                if (ri >= 0) {
                    int rid = g_wins[ri].win_id;
                    raise_win(ri);
                    int ni = find_win_by_id(rid);
                    if (ni >= 0) {
                        shell_win_t *w = &g_wins[ni];
                        g_resize_id = w->win_id;
                        g_resize_edges = ef;
                        g_resize_sx = ev.x; g_resize_sy = ev.y;
                        g_resize_x = w->x; g_resize_y = w->y;
                        g_resize_w = w->w; g_resize_h = w->h;
                        g_drag_id = 0;
                        printf("[DESK-SHELL] resize start win=%d app=%s edges=%d x=%d y=%d w=%d h=%d min=%dx%d\n",
                               w->win_id, win_app_name(w), ef, w->x, w->y, w->w, w->h,
                               w->min_w, w->min_h);
                    }
                    g_redraw = 1;
                    continue;
                }

                if (idx >= 0) {
                    raise_win(idx);
                    idx = top_visible_win();
                    shell_win_t *w = &g_wins[idx];
                    if (!w->fullscreen) {
                        int rgt = w->x + w->w;
                        /* 标题栏圆形按钮：X 关闭 / 方框最大化 / 横线最小化 */
                        if (ev.y >= w->y + 4 && ev.y < w->y + 24) {
                            if (ev.x >= rgt - 26 && ev.x < rgt - 6) {
                                printf("[DESK-SHELL] title close clicked win=%d\n", w->win_id);
                                send_close_to_win(w);
                                g_redraw = 1;
                                continue;
                            }
                            if (ev.x >= rgt - 50 && ev.x < rgt - 30) {
                                toggle_maximize(w);
                                continue;
                            }
                            if (ev.x >= rgt - 74 && ev.x < rgt - 54) {
                                int mwid = w->win_id;
                                w->minimized = 1;
                                g_drag_id = 0;
                                if (g_ws_layout[g_ws] == LAYOUT_SINGLE ||
                                    g_ws_layout[g_ws] == LAYOUT_TAB)
                                    layout_apply_ws(g_ws);
                                g_redraw = 1;
                                printf("[DESK-SHELL] minimized win=%d\n", mwid);
                                continue;
                            }
                        }
                        if (ev.y < w->y + HDESK_TITLE_H) {
                            int same = (g_last_title_click_win == w->win_id &&
                                        g_loop_ticks - g_last_title_click_tick <= 35);
                            g_last_title_click_win = w->win_id;
                            g_last_title_click_tick = g_loop_ticks;
                            if (same) {
                                printf("[DESK-SHELL] title double-click win=%d\n", w->win_id);
                                g_last_title_click_win = 0;
                                toggle_maximize(w);
                                continue;
                            }
                            begin_drag_window(w, ev.x, ev.y);
                            continue;
                        }
                    }
                }
            }

            int ti = top_visible_win();
            if (ti >= 0) {
                /* 只把内容区点击/移动/释放交给最上层可见窗口；坐标转为窗口局部坐标，
                 * 最大化/贴靠/全屏缩放时映射回应用表面坐标。 */
                shell_win_t *w = &g_wins[ti];
                int lx = ev.x - w->x;
                int ly = ev.y - (w->fullscreen ? 0 : w->y + HDESK_TITLE_H);
                if (w->w != w->surf_w && w->w > 0)
                    lx = lx * w->surf_w / w->w;
                if (w->h != w->surf_h && w->h > 0)
                    ly = ly * w->surf_h / w->h;
                send_event_to_win(w, HDESK_EV_MOUSE, 0, lx, ly, (int)ev.buttons);
            }
            g_redraw = 1;
        }
    }
}

/* -------------------------------------------------------------------------
 * hpdesk-style ring3 desktop appearance
 * ----------------------------------------------------------------------- */
static int isqrt_i(int v)
{
    int r = 0;
    if (v < 0) return 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}

static uint32_t blend_rgb(uint32_t dst, uint32_t src, int alpha)
{
    int ia = 255 - alpha;
    int dr = (int)((dst >> 16) & 0xFF), dg = (int)((dst >> 8) & 0xFF), db = (int)(dst & 0xFF);
    int sr = (int)((src >> 16) & 0xFF), sg = (int)((src >> 8) & 0xFF), sb = (int)(src & 0xFF);
    int r = (dr * ia + sr * alpha) / 255;
    int g = (dg * ia + sg * alpha) / 255;
    int b = (db * ia + sb * alpha) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static int round_rect_inset(int ry, int h, int r)
{
    if (r <= 0) return 0;
    if (r > h / 2) r = h / 2;
    if (ry < r) {
        int d = r - 1 - ry;
        return r - isqrt_i(r * r - d * d);
    }
    int fb = h - 1 - ry;
    if (fb < r) {
        int d = r - 1 - fb;
        return r - isqrt_i(r * r - d * d);
    }
    return 0;
}

/* 1px 圆角描边（只画边缘，不覆盖内部），用于 hpdesk 胶囊顶栏/时钟岛。 */
static void draw_round_outline(hui_surf_t *s, int x, int y, int w, int h,
                               int r, uint32_t color)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    int us = s->ui_scale_pct > 0 ? s->ui_scale_pct : g_ui_scale_pct;
    int px0 = (int)((long long)x * us / 100);
    int px1 = (int)(((long long)(x + w) * us + 99) / 100);
    int py0 = (int)((long long)y * us / 100);
    int py1 = (int)(((long long)(y + h) * us + 99) / 100);
    x = px0; y = py0; w = px1 - px0; h = py1 - py0;
    r = (r * us) / 100;
    int pw = (int)((long long)s->w * us / 100);
    int ph = (int)((long long)s->h * us / 100);
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int ins = round_rect_inset(ry, h, r);
        int x0 = x + ins, x1 = x + w - ins;
        int yy = y + ry;
        if (yy < 0 || yy >= ph) continue;
        if (x0 < 0) x0 = 0;
        if (x1 > pw) x1 = pw;
        if (x0 >= x1) continue;
        if (ry == 0 || ry == h - 1) {
            uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
            for (int xx = x0; xx < x1; xx++) row[xx] = color;
        } else {
            uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
            row[x0] = color;
            row[x1 - 1] = color;
        }
    }
}

/* hpdesk 顶栏与时钟岛是两张独立 alpha=224/255 的合成层。
 * ring3 没有 compositor 层 API，这里用两块静态像素表面按同序合成：
 * hpdesk: 顶栏层 224 over 壁纸，时钟岛层 224 over 顶栏结果。 */
/* S3c-2c: 顶栏/时钟岛层按逻辑尺寸绘制后随 UI 倍率放大，缓冲按最大物理像素预留。
 * P3 灵动岛展开态逻辑尺寸最大 360x120（hpdesk hs_island_rect），200% 下
 * 物理 720x240；768x256 预留余量并让一次合成不越界。 */
static uint32_t g_tb_layer_px[1600 * 128];
static uint32_t g_island_layer_px[768 * 256];

static void composite_layer_a(hui_surf_t *dst, const hui_surf_t *layer,
                              int ox, int oy, int alpha)
{
    if (!dst || !dst->px || !layer || !layer->px) return;
    int sc = dst->ui_scale_pct > 0 ? dst->ui_scale_pct : g_ui_scale_pct;
    int dpw = (int)((long long)dst->w * sc / 100);
    int dph = (int)((long long)dst->h * sc / 100);
    int lw = (int)((long long)layer->w * sc / 100);
    int lh = (int)((long long)layer->h * sc / 100);
    int dx0 = (int)((long long)ox * sc / 100);
    int dy0 = (int)((long long)oy * sc / 100);
    for (int ly = 0; ly < lh; ly++) {
        int dy = dy0 + ly;
        if (dy < 0 || dy >= dph) continue;
        for (int lx = 0; lx < lw; lx++) {
            int dx = dx0 + lx;
            if (dx < 0 || dx >= dpw) continue;
            uint32_t p = layer->px[ly * layer->stride + lx];
            if (!p) continue; /* 圆角外透明 */
            uint32_t *d = &dst->px[dy * dst->stride + dx];
            *d = blend_rgb(*d, p, alpha);
        }
    }
}

/* S3c-2c: 配置一块随全局 UI 倍率重绘的层表面（逻辑 w/h，stride=物理宽）。 */
static void layer_surface(hui_surf_t *s, uint32_t *buf, int w, int h)
{
    int sc = g_ui_scale_pct;
    int pw = (int)((long long)w * sc / 100);
    int ph = (int)((long long)h * sc / 100);
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    memset(s, 0, sizeof(*s));
    s->px = buf;
    s->w = w;
    s->h = h;
    s->stride = pw;
    s->ui_scale_pct = sc;
    memset(buf, 0, (size_t)pw * (size_t)ph * sizeof(uint32_t));
}

static void fill_round_rect_blend(hui_surf_t *s, int x, int y, int w, int h,
                                  int r, uint32_t color, int alpha)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    int us = s->ui_scale_pct > 0 ? s->ui_scale_pct : g_ui_scale_pct;
    int px0 = (int)((long long)x * us / 100);
    int px1 = (int)(((long long)(x + w) * us + 99) / 100);
    int py0 = (int)((long long)y * us / 100);
    int py1 = (int)(((long long)(y + h) * us + 99) / 100);
    x = px0; y = py0; w = px1 - px0; h = py1 - py0;
    int pw = (int)((long long)s->w * us / 100);
    int ph = (int)((long long)s->h * us / 100);
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int inset = 0;
        if (r > 0) {
            if (ry < r) {
                int d = r - 1 - ry;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
            int from_b = h - 1 - ry;
            if (from_b < r) {
                int d = r - 1 - from_b;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
        }
        int x0 = x + inset;
        int x1 = x + w - inset;
        int yy = y + ry;
        if (yy < 0 || yy >= ph) continue;
        if (x0 < 0) x0 = 0;
        if (x1 > pw) x1 = pw;
        if (x0 >= x1) continue;
        uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
        for (int xx = x0; xx < x1; xx++)
            row[xx] = blend_rgb(row[xx], color, alpha);
    }
}

/* 仅顶部两角圆角的半透明圆角矩形（终端黑色半透明标题栏用；一次 blended，
 * 避免圆角矩形+补条在重叠带二次变暗）。 */
static void fill_top_round_rect_blend(hui_surf_t *s, int x, int y, int w, int h,
                                      int r, uint32_t color, int alpha)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    int us = s->ui_scale_pct > 0 ? s->ui_scale_pct : g_ui_scale_pct;
    int px0 = (int)((long long)x * us / 100);
    int px1 = (int)(((long long)(x + w) * us + 99) / 100);
    int py0 = (int)((long long)y * us / 100);
    int py1 = (int)(((long long)(y + h) * us + 99) / 100);
    x = px0; y = py0; w = px1 - px0; h = py1 - py0;
    int pw = (int)((long long)s->w * us / 100);
    int ph = (int)((long long)s->h * us / 100);
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int inset = 0;
        if (r > 0 && ry < r) {
            int d = r - 1 - ry;
            inset = r - isqrt_i(r * r - d * d);
        }
        int x0 = x + inset;
        int x1 = x + w - inset;
        int yy = y + ry;
        if (yy < 0 || yy >= ph) continue;
        if (x0 < 0) x0 = 0;
        if (x1 > pw) x1 = pw;
        if (x0 >= x1) continue;
        uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
        for (int xx = x0; xx < x1; xx++)
            row[xx] = blend_rgb(row[xx], color, alpha);
    }
}

static void fill_round_rect(hui_surf_t *s, int x, int y, int w, int h,
                            int r, uint32_t color)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    for (int ry = 0; ry < h; ry++) {
        int inset = 0;
        if (r > 0) {
            if (ry < r) {
                int d = r - 1 - ry;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
            int from_b = h - 1 - ry;
            if (from_b < r) {
                int d = r - 1 - from_b;
                int ins = r - isqrt_i(r * r - d * d);
                if (ins > inset) inset = ins;
            }
        }
        hui_fill_rect(s, x + inset, y + ry, w - inset * 2, 1, color);
    }
}

static void fill_circle(hui_surf_t *s, int cx, int cy, int r, uint32_t color)
{
    if (!s || !s->px || r <= 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int dx = isqrt_i(r * r - dy * dy);
        hui_fill_rect(s, cx - dx, cy + dy, dx * 2 + 1, 1, color);
    }
}


/* ============================================================================
 * S3b-5: ring3 全局输入法（对齐 hpdesk hs_ime / kernel/shared/ime 基线）
 *   - EN/ZH 双模；中文态下拼音候选、1-9 选候选、0/左右翻页、空格/回车首候选、
 *     Esc 取消；Ctrl+Space 全局切换并写 /data/ime.conf；Settings Input 改同一文件。
 *   - 候选条由合成器画在窗口之上，跟随文本目标上报的光标（本地坐标映射屏幕）；
 *     鼠标点击候选条优先于窗口/顶栏消费，释放事件一并吞掉防穿透。
 *   - 文本目标仅 Editor/Notes/Terminal 上报 HDESK_MSG_TEXT_CARET；登录/OOBE/密码
 *     等没有文本目标的界面天然不进输入法。提交通过 HDESK_EV_TEXT 发给应用。
 * ========================================================================== */
static shell_win_t *ime_target(void)
{
    if (g_locked || oobe_ui_active()) return 0;
    int ti = top_visible_win();
    if (ti < 0) return 0;
    shell_win_t *w = &g_wins[ti];
    if (!w->text_active) return 0;
    return w;
}

static void ime_reset_all(void)
{
    ime_reset();
    g_ime_owner_win = 0;
    g_ime_hit_n = 0;
}

static void ime_sync_target(void)
{
    shell_win_t *w = ime_target();
    int id = w ? w->win_id : 0;
    if (id != g_ime_owner_win) {
        if (ime_pinyin_len() > 0) {
            printf("[IME] cancel: target changed (%d -> %d)\n", g_ime_owner_win, id);
            ime_reset();
        }
        g_ime_owner_win = id;
        g_ime_hit_n = 0;
        g_redraw = 1;
    }
    if (ime_pinyin_len() <= 0 && g_ime_hit_n) {
        g_ime_hit_n = 0;
        g_redraw = 1;
    }
}

static void ime_config_init(void)
{
    hui_ime_cfg_load(&g_ime_mode, &g_ime_cfg_cand, &g_ime_cfg_freq);
    ime_page_size_set(g_ime_cfg_cand);
    ime_freq_set_enabled(g_ime_cfg_freq);
    ime_reset();
    g_ime_owner_win = 0;
    g_ime_hit_n = 0;
    printf("[IME] init mode=%s candidates=%d freq=%s\n",
           g_ime_mode ? "zh" : "en", ime_page_size(),
           ime_freq_enabled() ? "on" : "off");
}

static void ime_config_poll(void)
{
    int m = g_ime_mode, c = g_ime_cfg_cand, f = g_ime_cfg_freq;
    hui_ime_cfg_load(&m, &c, &f);
    if (m == g_ime_mode && c == g_ime_cfg_cand && f == g_ime_cfg_freq) return;
    int oldm = g_ime_mode;
    g_ime_mode = m;
    g_ime_cfg_cand = c;
    g_ime_cfg_freq = f;
    ime_page_size_set(c);
    ime_freq_set_enabled(f);
    if (oldm != m) ime_reset_all();
    printf("[IME] config mode=%s candidates=%d freq=%s\n",
           g_ime_mode ? "zh" : "en", ime_page_size(),
           ime_freq_enabled() ? "on" : "off");
    g_redraw = 1;
}

static void display_cfg_init(void)
{
    hui_display_cfg_load(&g_disp_cfg);
    g_last_activity_sec = time();
    g_saver_active = 0;
    g_saver_swallow_mouse = 0;
    printf("[DESK-SHELL] display cfg shadow=%d cursor=%d screensaver=%d source=startup\n",
           g_disp_cfg.shadow, g_disp_cfg.cursor_theme,
           g_disp_cfg.screensaver_min);
}

static void display_cfg_poll(void)
{
    hui_display_cfg_t nc;
    hui_display_cfg_load(&nc);
    if (hui_display_cfg_equal(&nc, &g_disp_cfg)) return;
    g_disp_cfg = nc;
    g_last_activity_sec = time();
    if (g_saver_active && g_disp_cfg.screensaver_min == 0) {
        g_saver_active = 0;
        g_saver_swallow_mouse = 0;
        printf("[SCREENSAVER] wake config-off\n");
    }
    g_redraw = 1;
    printf("[DESK-SHELL] display cfg shadow=%d cursor=%d screensaver=%d source=settings\n",
           g_disp_cfg.shadow, g_disp_cfg.cursor_theme,
           g_disp_cfg.screensaver_min);
}

static void screensaver_tick(void)
{
    if (g_saver_active) return;
    uint64_t now = time();
    /* 锁屏/OOBE 期间不计入桌面空闲：返回桌面后从零开始计时，
     * 避免解锁瞬间因锁屏时长已超过阈值而立刻黑屏。 */
    if (g_locked || oobe_ui_active()) { g_last_activity_sec = now; return; }
    if (g_disp_cfg.screensaver_min <= 0) return;
    if (now < g_last_activity_sec) g_last_activity_sec = now;
    uint64_t idle = now - g_last_activity_sec;
    uint64_t timeout = (uint64_t)g_disp_cfg.screensaver_min * 60ULL;
    if (idle < timeout) return;
    g_saver_active = 1;
    g_saver_swallow_mouse = 0;
    g_redraw = 1;
    printf("[SCREENSAVER] entered idle=%ds timeout=%dmin\n",
           (int)idle, g_disp_cfg.screensaver_min);
}

static void ime_set_mode(int mode, int announce)
{
    mode = mode ? 1 : 0;
    if (mode == g_ime_mode) return;
    g_ime_mode = mode;
    ime_reset_all();
    (void)hui_ime_cfg_save(g_ime_mode, g_ime_cfg_cand, g_ime_cfg_freq);
    printf("[IME] mode=%s\n", g_ime_mode ? "zh" : "en");
    if (announce) {
        notif_push("Input", g_ime_mode ? "Chinese input (ZH)" : "English input (EN)", 0);
    }
    g_redraw = 1;
}

static void ime_commit_candidate(int idx)
{
    char out[64];
    if (ime_candidate_get(idx, out, (int)sizeof(out)) != 0) return;
    shell_win_t *w = ime_target();
    if (!w) { ime_reset_all(); return; }
    send_text_to_win(w, out);
    ime_bump(out);
    ime_reset();
    g_ime_hit_n = 0;
    printf("[IME] commit: %s\n", out);
    g_redraw = 1;
}

static void ime_commit_first_cand(void)
{
    char out[64];
    int n = ime_commit_first(out, (int)sizeof(out));
    if (n > 0) {
        shell_win_t *w = ime_target();
        if (w) {
            send_text_to_win(w, out);
            ime_bump(out);
            printf("[IME] commit: %s\n", out);
        }
    }
    ime_reset();
    g_ime_hit_n = 0;
    g_redraw = 1;
}

static int ime_handle_key(int code, int mods)
{
    int ctrl = (mods & INPUT_UAPI_MOD_CTRL) != 0;
    if (ctrl && code == 32) {
        ime_set_mode(!g_ime_mode, 1);
        return 1;
    }
    if (g_ime_mode != 1) return 0;
    shell_win_t *w = ime_target();
    if (!w) return 0;
    if (ctrl) return 0;
    if (ime_pinyin_len() == 0) {
        if (code >= 'a' && code <= 'z') {
            ime_reset();
            ime_input(code);
            if (ime_pinyin_len() > 0) {
                g_ime_owner_win = w->win_id;
                printf("[IME] compose: %s\n", ime_pinyin());
                g_ime_hit_n = 0;
                g_redraw = 1;
            }
            return 1;
        }
        return 0;
    }
    if (code == 27) {
        printf("[IME] cancel: %s\n", ime_pinyin());
        ime_reset();
        g_ime_hit_n = 0;
        g_redraw = 1;
        return 1;
    }
    if (code == 8 || code == 127 || code == 0x0E) {
        if (ime_pinyin_len() > 0) {
            ime_input(8);
            if (ime_pinyin_len() > 0) printf("[IME] compose: %s\n", ime_pinyin());
            else printf("[IME] compose: (empty)\n");
        }
        if (ime_pinyin_len() <= 0) {
            ime_reset();
            g_ime_hit_n = 0;
        }
        g_redraw = 1;
        return 1;
    }
    if (code >= 'a' && code <= 'z') {
        ime_input(code);
        printf("[IME] compose: %s\n", ime_pinyin());
        g_ime_hit_n = 0;
        g_redraw = 1;
        return 1;
    }
    if (code >= '1' && code <= '9') {
        int idx = code - '1';
        int gi = ime_page_index() * ime_page_size() + idx;
        if (gi < ime_candidate_count()) ime_commit_candidate(idx);
        else printf("[IME] no candidate key=%c page=%d\n", code, ime_page_index());
        return 1;
    }
    if (code == '0' || code == 0xA7) {
        ime_page_next();
        g_ime_hit_n = 0;
        g_redraw = 1;
        printf("[IME] page=%d/%d\n", ime_page_index() + 1, ime_page_count());
        return 1;
    }
    if (code == 0x92 || code == 0x93 || code == 0xA8 || code == 0xA9) {
        ime_page_prev();
        g_ime_hit_n = 0;
        g_redraw = 1;
        printf("[IME] page=%d/%d\n", ime_page_index() + 1, ime_page_count());
        return 1;
    }
    if (code == 32 || code == '\n' || code == '\r') {
        if (ime_candidate_count() > 0) {
            ime_commit_first_cand();
        } else {
            /* S3b-5: 无候选时把原始字母串作为文本提交（而非吞掉），
             * 中文模式下可直接输入命令/英文单词；仍是显式空格/回车才提交。 */
            const char *raw = ime_pinyin();
            char rawbuf[32];
            int ri = 0;
            while (raw && raw[ri] && ri < (int)sizeof(rawbuf) - 2) {
                rawbuf[ri] = raw[ri];
                ri++;
            }
            /* 空格作为分隔符一并提交：中文模式可直接敲 "echo " 再拼中文。 */
            if (ri > 0 && code == 32) rawbuf[ri++] = ' ';
            rawbuf[ri] = 0;
            if (ri > 0) {
                send_text_to_win(w, rawbuf);
                ime_bump(rawbuf);
                printf("[IME] commit raw: %s\n", rawbuf);
            }
            ime_reset();
            g_ime_hit_n = 0;
            g_redraw = 1;
        }
        return 1;
    }
    printf("[IME] cancel: %s (key=%d)\n", ime_pinyin(), code);
    ime_reset();
    g_ime_hit_n = 0;
    g_redraw = 1;
    return 0;
}

static int ime_mouse_down(int x, int y)
{
    if (!ime_pinyin_len() || g_ime_bar_w <= 0) return 0;
    if (x < g_ime_bar_x || x >= g_ime_bar_x + g_ime_bar_w ||
        y < g_ime_bar_y || y >= g_ime_bar_y + g_ime_bar_h)
        return 0;
    for (int i = 0; i < g_ime_hit_n; i++) {
        rect_t *r = &g_ime_hits[i];
        if (x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) {
            ime_commit_candidate(g_ime_hit_cand[i]);
            break;
        }
    }
    return 1;
}

static void draw_ime_bar(void)
{
    if (g_locked || oobe_ui_active()) return;
    if (ime_pinyin_len() <= 0) return;
    shell_win_t *w = ime_target();
    if (!w) return;
    int fw = (int)g_fw, fh = (int)g_fh;
    int bw = 560;
    if (bw > fw - 16) bw = fw - 16;
    int bh = 62;
    int sw = w->surf_w > 0 ? w->surf_w : 1;
    int sh = w->surf_h > 0 ? w->surf_h : 1;
    int csx = w->x + w->text_cx * w->w / sw;
    int wt = w->fullscreen ? 0 : w->y + HDESK_TITLE_H;
    int csy = wt + w->text_cy * w->h / sh;
    int csh = w->text_ch * w->h / sh;
    if (csh < 12) csh = 12;
    int win_top = w->fullscreen ? 0 : w->y;
    int bx = csx - bw / 2;
    int by = csy - bh - 8;
    if (by < win_top + HDESK_TITLE_H) by = csy + csh + 8;
    if (bx < 8) bx = 8;
    if (bx + bw > fw - 8) bx = fw - 8 - bw;
    if (by < 8) by = 8;
    if (by + bh > fh - 8) by = fh - 8 - bh;
    g_ime_bar_x = bx; g_ime_bar_y = by; g_ime_bar_w = bw; g_ime_bar_h = bh;

    uint32_t bg = 0x0012161Du;
    uint32_t accent = 0x00C9A96Eu;
    uint32_t fg = 0x00F2F5FAu;
    uint32_t muted = 0x009AA7B8u;
    if (g_disp_cfg.shadow)
        fill_round_rect_blend(&g_surf, bx + 4, by + 5, bw, bh, 12, 0x000000, 56);
    fill_round_rect(&g_surf, bx - 1, by - 1, bw + 2, bh + 2, 13, accent);
    fill_round_rect(&g_surf, bx, by, bw, bh, 12, bg);

    fill_round_rect(&g_surf, bx + 12, by + 11, 30, 22, 7, 0x00252B36u);
    hui_draw_text_center_px_raw(&g_surf, bx + 12, by + 14, 30,
                                g_ime_mode ? "中" : "EN", 12, accent);
    char py[64];
    ime_pinyin_display(py, (int)sizeof(py));
    int px0 = bx + 52;
    hui_draw_text_px_raw(&g_surf, px0, by + 13, py, 15, fg);
    hui_fill_rect(&g_surf, px0, by + 38, hui_text_width_raw(py, 15), 1, accent);
    int x = px0 + hui_text_width_raw(py, 15) + 14;
    int ps = ime_page_size();
    int pc = ime_page_count();
    int right = bx + bw - (pc > 1 ? 50 : 10);
    g_ime_hit_n = 0;
    for (int i = 0; i < ps; i++) {
        char cand[64];
        if (ime_candidate_get(i, cand, (int)sizeof(cand)) != 0) break;
        int cw = hui_text_width_raw(cand, 15);
        int iw = 20 + cw + 10;
        if (x + iw > right) break;
        int hot = g_cursor_x >= x && g_cursor_x < x + iw &&
                  g_cursor_y >= by + 6 && g_cursor_y < by + bh - 6;
        if (hot) fill_round_rect(&g_surf, x, by + 8, iw, bh - 16, 7, 0x002B3340u);
        char num[2] = { (char)('1' + i), 0 };
        hui_draw_text_px_raw(&g_surf, x + 7, by + 22, num, 11, muted);
        hui_draw_text_px_raw(&g_surf, x + 18, by + 15, cand, 16, fg);
        if (g_ime_hit_n < 10) {
            g_ime_hits[g_ime_hit_n].x = x;
            g_ime_hits[g_ime_hit_n].y = by + 6;
            g_ime_hits[g_ime_hit_n].w = iw;
            g_ime_hits[g_ime_hit_n].h = bh - 12;
            g_ime_hit_cand[g_ime_hit_n] = i;
            g_ime_hit_n++;
        }
        x += iw + 2;
    }
    if (pc > 1) {
        char pg[16];
        int p = 0;
        int a = ime_page_index() + 1, b = pc;
        char t1[4], t2[4]; int n1 = 0, n2 = 0;
        do { t1[n1++] = (char)('0' + a % 10); a /= 10; } while (a && n1 < 3);
        do { t2[n2++] = (char)('0' + b % 10); b /= 10; } while (b && n2 < 3);
        while (n1 > 0) pg[p++] = t1[--n1];
        pg[p++] = '/';
        while (n2 > 0) pg[p++] = t2[--n2];
        pg[p] = 0;
        hui_draw_text_px_raw(&g_surf, right + 6, by + 23, pg, 11, muted);
    }
}

/* ============================================================================
 * S3e-4: hpdesk 同源面板毛玻璃与软阴影
 *  - 毛玻璃：从纯壁纸缓存 g_bg_cache（不含窗口/组件）采样，分离两趟滑窗模糊
 *    （radius=10 逻辑像素，O(像素)），与面板底色按 tint_alpha 混合后缓存到固定槽位。
 *    壁纸/分辨率/主题/缩放/尺寸变化才重算，每帧 blit 只做圆角内行拷贝。
 *  - 软阴影：移植 hpdesk sh_build 的圆角掩膜 + 3 遍盒式模糊（水平+垂直滑窗 O(像素)），
 *    每窗口固定槽位缓存 alpha 数组；阴影开启时贴环带，关闭时完全不画。
 * ========================================================================== */
#define GLASS_SLOTS 12
#define SHADOW_SLOTS 28   /* 0..15 窗口槽位，16..27 面板槽位 */

typedef struct {
    uint32_t *px;        /* 已模糊并混入底色的物理像素缓存 */
    uint32_t cap_px;
    int px0, py0, mw, mh, mr, sc;
    int tint_a, blur_r, bg_ver, valid;
    uint32_t tint;
} glass_slot_t;

typedef struct {
    uint8_t *mask;       /* 缓存的阴影 alpha（0..255） */
    uint32_t cap_px;
    int mw, mh, ww, hh, prc, br, pad;
} shadow_slot_t;

static glass_slot_t g_glass[GLASS_SLOTS];
static shadow_slot_t g_shadow[SHADOW_SLOTS];
static uint32_t *g_glass_scratch;
static uint32_t g_glass_scratch_cap;
static uint8_t *g_sh_work_a, *g_sh_work_b;
static uint32_t g_sh_work_cap;
static uint32_t *g_sh_colsum;
static uint32_t g_sh_colsum_cap;
static int g_bg_ver = 1;

/* 用 SYS_BRK 扩展进程堆分配（与壁纸缓存同一机制），永不 free，按容量单调增长。 */
static void *heap_scratch_grow(uint32_t *cap_p, uint32_t need_px, uint32_t elem_bytes)
{
    if (*cap_p >= need_px) return (void *)0; /* 调用方用原指针 */
    uint64_t bytes = (uint64_t)need_px * elem_bytes + 64ULL;
    uint64_t cur = (uint64_t)syscall1(SYS_BRK, 0);
    uint64_t base = (cur + 4095ULL) & ~4095ULL;
    uint64_t end = base + ((bytes + 4095ULL) & ~4095ULL);
    uint64_t nb = (uint64_t)syscall1(SYS_BRK, end);
    if ((int64_t)nb < 0 || nb < end) return (void *)-1;
    *cap_p = (uint32_t)(need_px + 16);
    return (void *)(uintptr_t)base;
}

static int sh_pt_in_rounded(int px, int py, int x0, int y0, int x1, int y1, int rc)
{
    if (px < x0 || px > x1 || py < y0 || py > y1) return 0;
    int cx = px, cy = py;
    if (px < x0 + rc) cx = x0 + rc; else if (px > x1 - rc) cx = x1 - rc;
    if (py < y0 + rc) cy = y0 + rc; else if (py > y1 - rc) cy = y1 - rc;
    int dx = px - cx, dy = py - cy;
    return (dx * dx + dy * dy) <= rc * rc;
}

static uint32_t g_sh_recip[128];

/* 盒式模糊除数 n（1..81）用 Q32 倒数精确替换 64 位除法：sum<=255*n 时逐值等价。
 * 同时把垂直滑窗改为按行累加列和，消除按列跨 1024B 步长的缓存不友好访问。 */
static void sh_box_recip_init(void)
{
    if (g_sh_recip[1]) return;
    for (int n = 1; n < 128; n++)
        g_sh_recip[n] = (uint32_t)((((uint64_t)1 << 32) + (uint64_t)n - 1) / (uint64_t)n);
}

static inline uint32_t sh_div_rcp(uint32_t sum, int n)
{
    return (uint32_t)(((uint64_t)sum * g_sh_recip[n]) >> 32);
}

static inline uint32_t sh_div255(uint32_t v)
{
    return (v + 1u + (v >> 8)) >> 8;
}

static void sh_u8_box_h(const uint8_t *src, uint8_t *dst, int w, int h, int r)
{
    for (int y = 0; y < h; y++) {
        const uint8_t *sr = src + (size_t)y * w;
        uint8_t *dr = dst + (size_t)y * w;
        uint32_t sum = 0;
        int n = 0;
        for (int i = 0; i <= r && i < w; i++) { sum += sr[i]; n++; }
        for (int x = 0; x < w; x++) {
            dr[x] = (uint8_t)sh_div_rcp(sum, n);
            int add = x + r + 1, sub = x - r;
            if (add < w) { sum += sr[add]; n++; }
            if (sub >= 0) { sum -= sr[sub]; n--; }
        }
    }
}

static void sh_u8_box_v(const uint8_t *src, uint8_t *dst, int w, int h, int r,
                        uint32_t *colsum)
{
    int top = r < h ? r : h - 1;
    for (int x = 0; x < w; x++) colsum[x] = 0;
    for (int y = 0; y <= top; y++) {
        const uint8_t *sr = src + (size_t)y * w;
        for (int x = 0; x < w; x++) colsum[x] += sr[x];
    }
    for (int y = 0; y < h; y++) {
        int y0 = y - r;
        if (y0 < 0) y0 = 0;
        int y1 = y + r;
        if (y1 >= h) y1 = h - 1;
        int n = y1 - y0 + 1;
        uint32_t inv = g_sh_recip[n];
        uint8_t *dr = dst + (size_t)y * w;
        for (int x = 0; x < w; x++)
            dr[x] = (uint8_t)(((uint64_t)colsum[x] * inv) >> 32);
        int add = y + r + 1, sub = y - r;
        if (add < h) {
            const uint8_t *ar = src + (size_t)add * w;
            for (int x = 0; x < w; x++) colsum[x] += ar[x];
        }
        if (sub >= 0) {
            const uint8_t *sr = src + (size_t)sub * w;
            for (int x = 0; x < w; x++) colsum[x] -= sr[x];
        }
    }
}

/* 在 g_surf 上贴柔和黑色阴影；ox/oy/ow/oh 为物理像素窗口本体（阴影外圈环带混合）。 */
static void soft_shadow_phys(int slot, int ox, int oy, int ow, int oh, int prc, int gain)
{
    if (slot < 0 || slot >= SHADOW_SLOTS || ow <= 4 || oh <= 4 || gain <= 0) return;
    int mn = ow < oh ? ow : oh;
    int br = mn / 18;
    if (br < 10) br = 10;
    if (br > 40) br = 40;
    if (br > mn / 4) br = mn / 4;
    if (br < 2) br = 2;
    int pad = 3 * br + 6;
    if (prc < 4) prc = 4;
    if (prc > mn / 8) prc = mn / 8;
    if (prc < 2) prc = 2;
    int mw = ow + 2 * pad, mh = oh + 2 * pad;
    if (mw <= 0 || mh <= 0 || (uint64_t)mw * (uint64_t)mh > 4194304ULL) return;

    shadow_slot_t *s = &g_shadow[slot];
    int key_change = (s->mw != mw || s->mh != mh || s->prc != prc || s->br != br);
    if (key_change || !s->mask) {
        uint32_t need = (uint32_t)mw * (uint32_t)mh;
        if (s->cap_px < need) {
            uint32_t newcap = 0;
            void *np = heap_scratch_grow(&newcap, need, 1);
            if (!np || np == (void *)-1) {
                return; /* 内存不足时回退为无边框阴影，窗口本体照常绘制 */
            }
            s->mask = (uint8_t *)np;
            s->cap_px = newcap;
        }
        if (g_sh_work_cap < need) {
            uint32_t newcap = 0;
            void *wa = heap_scratch_grow(&newcap, need, 1);
            if (!wa || wa == (void *)-1) return;
            uint32_t newcap_b = 0;
            void *wb = heap_scratch_grow(&newcap_b, need, 1);
            if (!wb || wb == (void *)-1) return;
            g_sh_work_a = (uint8_t *)wa;
            g_sh_work_b = (uint8_t *)wb;
            g_sh_work_cap = newcap;
        }
        if (g_sh_colsum_cap < (uint32_t)mw) {
            uint32_t newcap_c = 0;
            void *cs = heap_scratch_grow(&newcap_c, (uint32_t)mw, 4);
            if (!cs || cs == (void *)-1) return;
            g_sh_colsum = (uint32_t *)cs;
            g_sh_colsum_cap = newcap_c;
        }
        sh_box_recip_init();
        for (int y = 0; y < mh; y++) {
            uint8_t *row = g_sh_work_a + (size_t)y * mw;
            for (int x = 0; x < mw; x++)
                row[x] = sh_pt_in_rounded(x, y, pad, pad, pad + ow - 1, pad + oh - 1, prc) ? 255 : 0;
        }
        for (int pass = 0; pass < 3; pass++) {
            sh_u8_box_h(g_sh_work_a, g_sh_work_b, mw, mh, br);
            sh_u8_box_v(g_sh_work_b, g_sh_work_a, mw, mh, br, g_sh_colsum);
        }
        memcpy(s->mask, g_sh_work_a, (size_t)need);
        s->mw = mw; s->mh = mh; s->ww = ow; s->hh = oh;
        s->prc = prc; s->br = br; s->pad = pad;
        static uint32_t s_shadow_log[SHADOW_SLOTS];
        if (s_shadow_log[slot] != need) {
            s_shadow_log[slot] = (int)need;
            printf("[DESK-SHELL] soft shadow slot=%d mask=%dx%d blur_r=%d passes=3\n",
                   slot, mw, mh, br);
        }
    }

    int mx0 = ox - s->pad, my0 = oy - s->pad;
    int clip_x0 = mx0 < 0 ? 0 : mx0, clip_y0 = my0 < 0 ? 0 : my0;
    int clip_x1 = mx0 + s->mw > g_pw ? g_pw : mx0 + s->mw;
    int clip_y1 = my0 + s->mh > g_ph ? g_ph : my0 + s->mh;
    /* 窗口本体矩形在物理屏上的范围（本体由后续不透明窗口绘制覆盖） */
    int bx0 = ox < 0 ? 0 : ox, bx1 = ox + ow > g_pw ? g_pw : ox + ow;
    int by0 = oy < 0 ? 0 : oy, by1 = oy + oh > g_ph ? g_ph : oy + oh;
    uint32_t stride = (uint32_t)g_surf.stride;
    for (int y = clip_y0; y < clip_y1; y++) {
        int sy = y - my0;
        const uint8_t *mrow = s->mask + (size_t)sy * s->mw;
        uint32_t *drow = g_surf.px + (size_t)y * stride;
        int in_body_row = (y >= by0 && y < by1);
        for (int x = clip_x0; x < clip_x1; x++) {
            if (in_body_row && x >= bx0 && x < bx1) continue;
            int a = (int)(((long)mrow[x - mx0] * gain) >> 8);
            if (a <= 0) continue;
            if (a > 255) a = 255;
            uint32_t c = drow[x];
            uint32_t ia = (uint32_t)(255 - a);
            uint32_t rr = sh_div255(((c >> 16) & 0xFFu) * ia);
            uint32_t gg = sh_div255(((c >> 8) & 0xFFu) * ia);
            uint32_t bb = sh_div255((c & 0xFFu) * ia);
            drow[x] = (rr << 16) | (gg << 8) | bb;
        }
    }
}

/* 外沿 1px 低透明度高光（hpdesk hs_window_outer_highlight 的 blend 版本）。 */
static void stroke_round_blend_phys(int ox, int oy, int ow, int oh, int r,
                                    uint32_t color, int alpha)
{
    if (ow <= 2 || oh <= 2 || alpha <= 0) return;
    if (r > ow / 2) r = ow / 2;
    if (r > oh / 2) r = oh / 2;
    uint32_t stride = (uint32_t)g_surf.stride;
    for (int ry = 0; ry < oh; ry++) {
        int ins = 0;
        if (ry < r) { int d = r - 1 - ry; ins = r - isqrt_i(r * r - d * d); }
        else if (oh - 1 - ry < r) { int d = r - 1 - (oh - 1 - ry); ins = r - isqrt_i(r * r - d * d); }
        int x0 = ox + ins, x1 = ox + ow - 1 - ins, yy = oy + ry;
        if (yy < 0 || yy >= g_ph || x0 >= x1) continue;
        uint32_t *row = g_surf.px + (size_t)yy * stride;
        if (x0 >= 0 && x0 < g_pw) row[x0] = blend_rgb(row[x0], color, alpha);
        if (x1 >= 0 && x1 < g_pw) row[x1] = blend_rgb(row[x1], color, alpha);
        if (ry == 0 || ry == oh - 1) {
            for (int xx = ox + r; xx <= ox + ow - 1 - r; xx++) {
                if (xx >= 0 && xx < g_pw) row[xx] = blend_rgb(row[xx], color, alpha);
            }
        }
    }
}

/* 面板毛玻璃：采样纯壁纸 g_bg_cache 做分离两趟模糊，混 tint 后圆角贴上 + 描边 + 顶部高光。
 * slot 0..11 固定给各面板；shadow 非 0 且阴影开关开时先画柔和阴影。 */
static void glass_panel(int slot, int x, int y, int w, int h, int r,
                        uint32_t tint, int tint_a, uint32_t border, int shadow)
{
    if (w <= 4 || h <= 4) return;
    static int g_glass_ready_logged = 0;
    if (!g_glass_ready_logged) {
        g_glass_ready_logged = 1;
        printf("[DESK-SHELL] glass+soft-shadow enabled glass_radius=10 shadow_passes=3\n");
    }
    if (shadow && g_disp_cfg.shadow) {
        int sc = g_ui_scale_pct;
        int px0 = (int)((long long)x * sc / 100);
        int py0 = (int)((long long)y * sc / 100);
        int pw = (int)(((long long)(x + w) * sc + 99) / 100) - px0;
        int ph = (int)(((long long)(y + h) * sc + 99) / 100) - py0;
        int pr = (r * sc) / 100;
        int gain = 80;
        soft_shadow_phys(16 + (slot % 12), px0, py0, pw, ph, pr, gain);
    }
    int sc = g_ui_scale_pct;
    int px0 = (int)((long long)x * sc / 100);
    int py0 = (int)((long long)y * sc / 100);
    int pw = (int)(((long long)(x + w) * sc + 99) / 100) - px0;
    int ph = (int)(((long long)(y + h) * sc + 99) / 100) - py0;
    int pr = (r * sc) / 100;
    if (pr > pw / 2) pr = pw / 2;
    if (pr > ph / 2) pr = ph / 2;
    if (pr < 0) pr = 0;
    if (pw <= 0 || ph <= 0) return;

    glass_slot_t *gs = (slot >= 0 && slot < GLASS_SLOTS) ? &g_glass[slot] : 0;
    int bg_ok = (g_bg_cache && g_bg_cache_w == g_pw && g_bg_cache_h == g_ph);
    int built = 0;
    if (gs && bg_ok) {
        int br = (10 * sc) / 100;
        if (br < 3) br = 3;
        if (br > 32) br = 32;
        int hit = (gs->valid && gs->mw == pw && gs->mh == ph && gs->px0 == px0 &&
                   gs->py0 == py0 && gs->mr == pr && gs->sc == sc &&
                   gs->tint == tint && gs->tint_a == tint_a &&
                   gs->blur_r == br && gs->bg_ver == g_bg_ver);
        if (!hit) {
            uint32_t need = (uint32_t)pw * (uint32_t)ph;
            int ok = 0;
            if (gs->cap_px < need) {
                uint32_t newcap = 0;
                void *np = heap_scratch_grow(&newcap, need, 4);
                if (np && np != (void *)-1) {
                    gs->px = (uint32_t *)np;
                    gs->cap_px = newcap;
                }
            }
            if (g_glass_scratch_cap < need) {
                uint32_t newcap = 0;
                void *sp = heap_scratch_grow(&newcap, need, 4);
                if (sp && sp != (void *)-1) {
                    g_glass_scratch = (uint32_t *)sp;
                    g_glass_scratch_cap = newcap;
                }
            }
            if (gs->px && gs->cap_px >= need && g_glass_scratch && g_glass_scratch_cap >= need) {
                uint32_t *tmp = g_glass_scratch;
                int n = 2 * br + 1;
                /* Pass H: g_bg_cache -> tmp（直接读壁纸源，避免就地覆盖拖影） */
                for (int ry = 0; ry < ph; ry++) {
                    int sy = py0 + ry;
                    if (sy < 0) sy = 0; else if (sy >= g_ph) sy = g_ph - 1;
                    const uint32_t *srow = g_bg_cache + (size_t)sy * (size_t)g_pw;
                    uint32_t *drow = tmp + (size_t)ry * (size_t)pw;
                    long sr = 0, sg = 0, sb = 0;
                    for (int k = -br; k <= br; k++) {
                        int xx = px0 + k;
                        if (xx < 0) xx = 0; else if (xx >= g_pw) xx = g_pw - 1;
                        uint32_t c = srow[xx];
                        sr += (c >> 16) & 0xFF; sg += (c >> 8) & 0xFF; sb += c & 0xFF;
                    }
                    for (int px = 0; px < pw; px++) {
                        int xabs = px0 + px;
                        drow[px] = (uint32_t)(((sr / n) << 16) | ((sg / n) << 8) | (sb / n));
                        int xo = xabs - br, xi = xabs + br + 1;
                        if (xo < 0) xo = 0; else if (xo >= g_pw) xo = g_pw - 1;
                        if (xi < 0) xi = 0; else if (xi >= g_pw) xi = g_pw - 1;
                        uint32_t co = srow[xo], ci = srow[xi];
                        sr += (long)((ci >> 16) & 0xFF) - (long)((co >> 16) & 0xFF);
                        sg += (long)((ci >> 8) & 0xFF) - (long)((co >> 8) & 0xFF);
                        sb += (long)(ci & 0xFF) - (long)(co & 0xFF);
                    }
                }
                /* Pass V + 底色 tint 混合 -> gs->px（与源 tmp 分离，就地 tint 安全） */
                for (int px = 0; px < pw; px++) {
                    long sr = 0, sg = 0, sb = 0;
                    for (int k = -br; k <= br; k++) {
                        int ry = k < 0 ? 0 : (k >= ph ? ph - 1 : k);
                        uint32_t c = tmp[(size_t)ry * (size_t)pw + px];
                        sr += (c >> 16) & 0xFF; sg += (c >> 8) & 0xFF; sb += c & 0xFF;
                    }
                    for (int py = 0; py < ph; py++) {
                        uint32_t bv = (uint32_t)((uint32_t)(sr / n) << 16 |
                                                (uint32_t)(sg / n) << 8 |
                                                (uint32_t)(sb / n));
                        gs->px[(size_t)py * (size_t)pw + px] = blend_rgb(bv, tint, tint_a);
                        int yo = py - br, yi = py + br + 1;
                        if (yo < 0) yo = 0; else if (yo >= ph) yo = ph - 1;
                        if (yi < 0) yi = 0; else if (yi >= ph) yi = ph - 1;
                        uint32_t co = tmp[(size_t)yo * (size_t)pw + px];
                        uint32_t ci = tmp[(size_t)yi * (size_t)pw + px];
                        sr += (long)((ci >> 16) & 0xFF) - (long)((co >> 16) & 0xFF);
                        sg += (long)((ci >> 8) & 0xFF) - (long)((co >> 8) & 0xFF);
                        sb += (long)(ci & 0xFF) - (long)(co & 0xFF);
                    }
                }
                gs->px0 = px0; gs->py0 = py0; gs->mw = pw; gs->mh = ph;
                gs->mr = pr; gs->sc = sc; gs->tint = tint; gs->tint_a = tint_a;
                gs->blur_r = br; gs->bg_ver = g_bg_ver; gs->valid = 1;
                ok = 1;
                static int s_glass_log_key[GLASS_SLOTS];
                int lkey = (pw * 31 + ph * 7 + sc + g_bg_ver * 131) & 0xFFFF;
                if (s_glass_log_key[slot] != lkey) {
                    s_glass_log_key[slot] = lkey;
                    printf("[DESK-SHELL] glass slot=%d blur=%dx%d r=%d tint_a=%d (wallpaper blur)\n",
                           slot, pw, ph, br, tint_a);
                }
            }
            built = ok;
        } else {
            built = 1;
        }
    }

    if (built) {
        int clip_x0 = px0 < 0 ? 0 : px0, clip_x1 = px0 + pw > g_pw ? g_pw : px0 + pw;
        int clip_y0 = py0 < 0 ? 0 : py0, clip_y1 = py0 + ph > g_ph ? g_ph : py0 + ph;
        uint32_t stride = (uint32_t)g_surf.stride;
        for (int ry = 0; ry < ph; ry++) {
            int yy = py0 + ry;
            if (yy < clip_y0 || yy >= clip_y1) continue;
            int ins = round_rect_inset(ry, ph, pr);
            int x0 = px0 + ins, x1 = px0 + pw - ins;
            if (x0 < clip_x0) x0 = clip_x0;
            if (x1 > clip_x1) x1 = clip_x1;
            if (x0 >= x1) continue;
            const uint32_t *srow = gs->px + (size_t)ry * (size_t)pw + (size_t)(x0 - px0);
            uint32_t *drow = g_surf.px + (size_t)yy * stride + (size_t)x0;
            for (int xx = x0; xx < x1; xx++) drow[xx - x0] = srow[xx - x0];
        }
    } else {
        fill_round_rect(&g_surf, x, y, w, h, r, tint);
    }
    if (border)
        draw_round_outline(&g_surf, x, y, w, h, r, border);
}

/* 毛玻璃卡片（替代 draw_card 的大面板背景）：统一走玻璃模糊 + 描边。 */
static void glass_card(int slot, int x, int y, int w, int h, int r,
                       uint32_t fill, uint32_t border, int shadow)
{
    glass_panel(slot, x, y, w, h, r, fill, 206, border, shadow);
}

static void draw_card(int x, int y, int w, int h, int r,
                      uint32_t fill, uint32_t border, int shadow)
{
    if (shadow && g_disp_cfg.shadow)
        fill_round_rect_blend(&g_surf, x + 4, y + 6, w, h, r, 0x000000, 48);
    fill_round_rect(&g_surf, x - 1, y - 1, w + 2, h + 2, r + 1, border);
    fill_round_rect(&g_surf, x, y, w, h, r, fill);
}

static uint32_t lerp_rgb(uint32_t a, uint32_t b, int t)
{
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
    int r = (ar * (256 - t) + br * t) >> 8;
    int g = (ag * (256 - t) + bg * t) >> 8;
    int bl = (ab * (256 - t) + bb * t) >> 8;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

static void load_pal(int theme)
{
    if (theme == 2) {
        g_pal.topbar = 0x00211F26u; g_pal.topfg = 0x00F0EBE0u;
        g_pal.side = 0x0026232Bu; g_pal.sidefg = 0x00F0EBE0u;
        g_pal.sidemuted = 0x00AFA6B8u; g_pal.sideborder = 0x00423A48u;
        g_pal.accent = 0x00C9A96Eu; g_pal.tile = 0x003B3342u;
        g_pal.tilehot = 0x004C4254u; g_pal.tileglyph = 0x00F0EBE0u;
        g_pal.window = 0x001F1D24u; g_pal.title = 0x002A2530u;
        g_pal.titleunf = 0x00242029u; g_pal.border = 0x00463D4Fu;
        g_pal.text = 0x00F0EBE0u; g_pal.muted = 0x00B0A6B8u;
        g_pal.btn = 0x00332D3Bu; g_pal.btnhot = 0x00473E52u;
        g_pal.err = 0x00D05A4Au; g_pal.ok = 0x0058B070u;
        g_pal.shadow = 0x00000000u;
        g_pal.bg = 0x00161B20u;
    } else if (theme == 3) {
        g_pal.topbar = 0x00F0E0C7u; g_pal.topfg = 0x00402D1Eu;
        g_pal.side = 0x00FBF3E6u; g_pal.sidefg = 0x00402D1Eu;
        g_pal.sidemuted = 0x008E7358u; g_pal.sideborder = 0x00DCC5A3u;
        g_pal.accent = 0x00A56830u; g_pal.tile = 0x00C58B4Eu;
        g_pal.tilehot = 0x00D9A467u; g_pal.tileglyph = 0x00FFF8ECu;
        g_pal.window = 0x00FFF9F0u; g_pal.title = 0x00EAD9C0u;
        g_pal.titleunf = 0x00DEC8AAu; g_pal.border = 0x00D0B38Bu;
        g_pal.text = 0x00402D1Eu; g_pal.muted = 0x008E7358u;
        g_pal.btn = 0x00EAD7BCu; g_pal.btnhot = 0x00D6B88Fu;
        g_pal.err = 0x00B24A3Cu; g_pal.ok = 0x005A8C5Au;
        g_pal.shadow = 0x0020150Cu;
        g_pal.bg = 0x00523A2Au;
    } else {
        /* hpdesk 0.69.3 light warm theme (default) */
        g_pal.topbar = 0x00E8DFD0u; g_pal.topfg = 0x003D3226u;
        g_pal.side = 0x00FAF6EEu; g_pal.sidefg = 0x005C4A32u;
        g_pal.sidemuted = 0x008A7A66u; g_pal.sideborder = 0x00D4C8B0u;
        g_pal.accent = 0x00A87F42u; g_pal.tile = 0x00C9A96Eu;
        g_pal.tilehot = 0x00D8B982u; g_pal.tileglyph = 0x00FAF6EEu;
        g_pal.window = 0x00FAF6EEu; g_pal.title = 0x00E8DFD0u;
        g_pal.titleunf = 0x00D9CCB8u; g_pal.border = 0x00C9B99Cu;
        g_pal.text = 0x003D3226u; g_pal.muted = 0x008A7A66u;
        g_pal.btn = 0x00EFE6D7u; g_pal.btnhot = 0x00DCC9A8u;
        g_pal.err = 0x00B24A3Cu; g_pal.ok = 0x005A8C5Au;
        g_pal.shadow = 0x001B2F35u;
        g_pal.bg = 0x001B3D46u;
    }
    /* S3c-2a: 在主题默认色板之上叠加自定义强调色/背景色板与 AUTO 取色结果。 */
    if (g_color_cfg.accent != HUI_COLOR_ACCENT_THEME)
        g_pal.accent = hui_color_resolve_accent(&g_color_cfg, theme, g_color_auto_rgb);
    if (g_color_cfg.bg != HUI_COLOR_BG_THEME)
        g_pal.bg = hui_color_resolve_bg(&g_color_cfg, theme);
}

static int read_theme(void)
{
    int fd = open("/data/k2_theme", 0);
    if (fd < 0) return 1;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '1' && c <= '3') return c - '0';
    return 1;
}

static int read_digit_file(const char *path, int lo, int hi, int def)
{
    int fd = open(path, 0);
    if (fd < 0) return def;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '0' + lo && c <= '0' + hi) return c - '0';
    return def;
}

/* S3e-3: Dock 宽/高/图标配置（Settings Panels 写单字节选项索引）。 */
static void dock_apply_cfg(void)
{
    g_dock_w = g_dock_w_opts[g_dock_cfg_idx[0]];
    g_dock_h = g_dock_h_opts[g_dock_cfg_idx[1]];
    g_dock_icon = g_dock_i_opts[g_dock_cfg_idx[2]];
}

static int dock_nearest_idx(const int *opts, int n, int v)
{
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < n; i++) {
        int d = opts[i] - v;
        if (d < 0) d = -d;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

static void dock_prefs_load(void)
{
    int w = read_digit_file(g_dock_cfg_paths[0], 0, 4, -1);
    int h = read_digit_file(g_dock_cfg_paths[1], 0, 3, -1);
    int i = read_digit_file(g_dock_cfg_paths[2], 0, 3, -1);
    g_dock_cfg_idx[0] = w >= 0 ? w : dock_nearest_idx(g_dock_w_opts, 5, g_ui_cfg.dock_width);
    g_dock_cfg_idx[1] = h >= 0 ? h : dock_nearest_idx(g_dock_h_opts, 4, g_ui_cfg.dock_height);
    g_dock_cfg_idx[2] = i >= 0 ? i : dock_nearest_idx(g_dock_i_opts, 4, g_ui_cfg.dock_icon_size);
    dock_apply_cfg();
    printf("[DESK-SHELL] dock prefs width=%d height=%d icon=%d idx=%d%d%d (persist=1 source=%s)\n",
           g_dock_w, g_dock_h, g_dock_icon,
           g_dock_cfg_idx[0], g_dock_cfg_idx[1], g_dock_cfg_idx[2],
           (w >= 0 || h >= 0 || i >= 0) ? "settings" : "config");
}

static int dock_prefs_poll(void)
{
    int v[3];
    v[0] = read_digit_file(g_dock_cfg_paths[0], 0, 4,
                           dock_nearest_idx(g_dock_w_opts, 5, g_ui_cfg.dock_width));
    v[1] = read_digit_file(g_dock_cfg_paths[1], 0, 3,
                           dock_nearest_idx(g_dock_h_opts, 4, g_ui_cfg.dock_height));
    v[2] = read_digit_file(g_dock_cfg_paths[2], 0, 3,
                           dock_nearest_idx(g_dock_i_opts, 4, g_ui_cfg.dock_icon_size));
    if (v[0] == g_dock_cfg_idx[0] && v[1] == g_dock_cfg_idx[1] &&
        v[2] == g_dock_cfg_idx[2]) return 0;
    g_dock_cfg_idx[0] = v[0]; g_dock_cfg_idx[1] = v[1]; g_dock_cfg_idx[2] = v[2];
    dock_apply_cfg();
    printf("[DESK-SHELL] dock prefs width=%d height=%d icon=%d idx=%d%d%d source=settings\n",
           g_dock_w, g_dock_h, g_dock_icon, v[0], v[1], v[2]);
    g_redraw = 1;
    return 1;
}

/* hpdesk sidebar_collapsed 同义持久化：/data/k2_sidebar_open 0(收起)/1(展开)。 */
static int read_sidebar_open(void)
{
    return read_digit_file("/data/k2_sidebar_open", 0, 1,
                           g_ui_cfg.sidebar_collapsed ? 0 : 1);
}

static void sidebar_set_open(int v)
{
    v = v ? 1 : 0;
    write_small_file("/data/k2_sidebar_open", v ? "1" : "0");
    if (g_sidebar_open == v) return;
    g_sidebar_open = v;
    if (v) { g_side_tab = 0; }
    printf("[DESK-SHELL] sidebar %s (persist=%d)\n", v ? "open" : "close", v);
    g_redraw = 1;
}

/* S3e-1: Settings -> Panels 开关轮询。首次只建立基线；变化时应用并重绘。
 * 侧栏单独处理：关闭时立即收起但不回写 k2_sidebar_open；重新开启时恢复上次展开状态。 */
static int panel_prefs_same(int v[8])
{
    return v[0] == g_panel_sidebar && v[1] == g_panel_weather &&
           v[2] == g_panel_clock && v[3] == g_panel_widgets &&
           v[4] == g_panel_taskbar && v[5] == g_panel_wsdots &&
           v[6] == g_panel_island && v[7] == g_panel_cc;
}

static void panel_prefs_read_all(int v[8])
{
    for (int i = 0; i < 6; i++) v[i] = read_digit_file(g_panel_paths[i], 0, 1, 1);
    v[6] = read_digit_file(PANEL_ISLAND_PATH, 0, 1, 1);
    v[7] = read_digit_file(PANEL_CC_PATH, 0, 1, 1);
}

static void load_panel_prefs(void)
{
    int v[8];
    panel_prefs_read_all(v);
    g_panel_sidebar = v[0]; g_panel_weather = v[1]; g_panel_clock = v[2];
    g_panel_widgets = v[3]; g_panel_taskbar = v[4]; g_panel_wsdots = v[5];
    g_panel_island  = v[6]; g_panel_cc = v[7];
    if (!g_panel_sidebar) g_sidebar_open = 0;
    if (!g_panel_cc) { g_cc_open = 0; g_cc_vol_drag = 0; }
    printf("[DESK-SHELL] panels sidebar=%d weather=%d clock=%d widgets=%d taskbar=%d wsdots=%d island=%d control_center=%d (persist=1)\n",
           g_panel_sidebar, g_panel_weather, g_panel_clock, g_panel_widgets,
           g_panel_taskbar, g_panel_wsdots, g_panel_island, g_panel_cc);
}

static int panel_prefs_poll(void)
{
    int v[8];
    panel_prefs_read_all(v);
    if (panel_prefs_same(v)) return 0;
    int side_was = g_panel_sidebar;
    g_panel_sidebar = v[0]; g_panel_weather = v[1]; g_panel_clock = v[2];
    g_panel_widgets = v[3]; g_panel_taskbar = v[4]; g_panel_wsdots = v[5];
    g_panel_island = v[6]; g_panel_cc = v[7];
    if (side_was != g_panel_sidebar) {
        if (!g_panel_sidebar) g_sidebar_open = 0;
        else g_sidebar_open = read_sidebar_open();
    }
    if (!g_panel_cc) { g_cc_open = 0; g_cc_vol_drag = 0; }
    printf("[DESK-SHELL] panels sidebar=%d weather=%d clock=%d widgets=%d taskbar=%d wsdots=%d island=%d control_center=%d source=settings\n",
           g_panel_sidebar, g_panel_weather, g_panel_clock, g_panel_widgets,
           g_panel_taskbar, g_panel_wsdots, g_panel_island, g_panel_cc);
    g_redraw = 1;
    return 1;
}

/* -------------------------------------------------------------------------
 * S3e-2: 联网天气（短命 weatherd worker 拉取 -> /data/k2_weather + .state）。
 * desk_shell 只读落盘结果，不阻塞主循环：
 *   - /data/k2_weather       成功数据（temp/desc/shidu/今明高低温/end=1）
 *   - /data/k2_weather.state 最近一次尝试 ok=1|0（失败保留旧数据并标过期）
 * 链路 up 时首启 tick 200 拉起首次；成功后 10 分钟刷新，失败 60 秒重试。
 * 无链路/未拿到数据显示明确离线或更新态，不伪造温度。
 * ----------------------------------------------------------------------- */
#define WEATHER_PATH_DATA  "/data/k2_weather"
#define WEATHER_PATH_STATE "/data/k2_weather.state"
#define WEATHER_FIRST_TICK 200
#define WEATHER_RETRY_TICKS 6000
#define WEATHER_OK_TICKS 60000

typedef struct {
    int valid;
    int state_known;
    int state_ok;
    uint32_t attempt;
    char city[48], temp[20], desc[56], shidu[20];
    char today_lo[12], today_hi[12], today_type[48];
    char tmr_lo[12], tmr_hi[12], tmr_type[48];
    uint32_t fetched;
} weather_info_t;

static weather_info_t g_weather;
static int g_weather_last_launch = -1000000;
static char g_weather_file[1536];

static void weather_copy(char *dst, int cap, const char *src)
{
    int i = 0;
    while (src && src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static int weather_file_read(const char *path)
{
    int fd = open(path, 0);
    if (fd < 0) { g_weather_file[0] = 0; return 0; }
    int total = 0;
    while (total < (int)sizeof(g_weather_file) - 1) {
        int r = read(fd, g_weather_file + total,
                     (size_t)((int)sizeof(g_weather_file) - 1 - total));
        if (r <= 0) break;
        total += r;
    }
    close(fd);
    g_weather_file[total] = 0;
    return total;
}

/* 读 key=value 行（第一处匹配）。返回 1 找到，0 未找到。 */
static int weather_kv(const char *key, char *out, int cap)
{
    int kl = 0; while (key[kl]) kl++;
    const char *b = g_weather_file;
    int i = 0;
    while (b[i]) {
        int ls = i;
        while (b[i] && b[i] != '\n') i++;
        int le = i;
        if (i < (int)sizeof(g_weather_file) && b[i] == '\n') i++;
        int k = 0;
        while (k < kl && ls + k < le && b[ls + k] == key[k]) k++;
        if (k != kl || ls + kl >= le || b[ls + kl] != '=') continue;
        int vs = ls + kl + 1, ve = le;
        if (ve > vs && b[ve - 1] == '\r') ve--;
        int n = ve - vs; if (n > cap - 1) n = cap - 1;
        for (int q = 0; q < n; q++) out[q] = b[vs + q];
        out[n] = 0;
        return 1;
    }
    if (out && cap > 0) out[0] = 0;
    return 0;
}

static uint32_t weather_kv_u32(const char *key, uint32_t def)
{
    char v[16];
    if (!weather_kv(key, v, (int)sizeof(v))) return def;
    uint32_t n = 0; int got = 0;
    for (int i = 0; v[i]; i++) {
        if (v[i] < '0' || v[i] > '9') break;
        n = n * 10 + (uint32_t)(v[i] - '0'); got = 1;
    }
    return got ? n : def;
}

static void weather_parse_data(weather_info_t *w)
{
    char endv[8];
    memset(w, 0, sizeof(*w));
    if (weather_file_read(WEATHER_PATH_DATA) <= 0) return;
    if (!weather_kv("end", endv, (int)sizeof(endv)) || strcmp(endv, "1") != 0) return;
    char okv[8];
    if (!weather_kv("ok", okv, (int)sizeof(okv)) || strcmp(okv, "1") != 0) return;
    char ver[8];
    if (weather_kv("ver", ver, (int)sizeof(ver)) && strcmp(ver, "1") != 0) return;
    if (!weather_kv("city", w->city, (int)sizeof(w->city)) ||
        !weather_kv("temp", w->temp, (int)sizeof(w->temp)) ||
        !weather_kv("desc", w->desc, (int)sizeof(w->desc)) ||
        !weather_kv("shidu", w->shidu, (int)sizeof(w->shidu)) ||
        !weather_kv("today_lo", w->today_lo, (int)sizeof(w->today_lo)) ||
        !weather_kv("today_hi", w->today_hi, (int)sizeof(w->today_hi)) ||
        !weather_kv("today_type", w->today_type, (int)sizeof(w->today_type)) ||
        !weather_kv("tmr_lo", w->tmr_lo, (int)sizeof(w->tmr_lo)) ||
        !weather_kv("tmr_hi", w->tmr_hi, (int)sizeof(w->tmr_hi)) ||
        !weather_kv("tmr_type", w->tmr_type, (int)sizeof(w->tmr_type))) return;
    if (!w->city[0] || !w->temp[0] || !w->desc[0] || !w->today_lo[0] ||
        !w->today_hi[0] || !w->tmr_lo[0] || !w->tmr_hi[0]) return;
    w->fetched = weather_kv_u32("fetched", 0);
    w->valid = 1;
}

static void weather_parse_state(weather_info_t *w)
{
    w->state_known = 0; w->state_ok = 0; w->attempt = 0;
    char endv[8], okv[8];
    if (weather_file_read(WEATHER_PATH_STATE) <= 0) return;
    if (!weather_kv("end", endv, (int)sizeof(endv)) || strcmp(endv, "1") != 0) return;
    if (!weather_kv("ok", okv, (int)sizeof(okv))) return;
    if (strcmp(okv, "1") != 0 && strcmp(okv, "0") != 0) return;
    w->state_known = 1;
    w->state_ok = (okv[0] == '1');
    w->attempt = weather_kv_u32("attempt", 0);
}

static int weather_info_equal(const weather_info_t *a, const weather_info_t *b)
{
    if (a->valid != b->valid || a->state_known != b->state_known ||
        a->state_ok != b->state_ok || a->attempt != b->attempt ||
        a->fetched != b->fetched) return 0;
    if (strcmp(a->city, b->city) || strcmp(a->temp, b->temp) ||
        strcmp(a->desc, b->desc) || strcmp(a->shidu, b->shidu) ||
        strcmp(a->today_lo, b->today_lo) || strcmp(a->today_hi, b->today_hi) ||
        strcmp(a->today_type, b->today_type) || strcmp(a->tmr_lo, b->tmr_lo) ||
        strcmp(a->tmr_hi, b->tmr_hi) || strcmp(a->tmr_type, b->tmr_type)) return 0;
    return 1;
}

static int weather_poll(void)
{
    weather_info_t nw;
    weather_parse_data(&nw);
    weather_parse_state(&nw);
    if (weather_info_equal(&nw, &g_weather)) return 0;
    int old_valid = g_weather.valid;
    int old_ok = g_weather.state_ok;
    g_weather = nw;
    printf("[DESK-SHELL] weather data=%s state=%s temp=%s desc=%s fetched=%u\n",
           g_weather.valid ? "ok" : "none",
           g_weather.state_known ? (g_weather.state_ok ? "ok" : "fail") : "none",
           g_weather.temp[0] ? g_weather.temp : "-",
           g_weather.desc[0] ? g_weather.desc : "-",
           (unsigned)g_weather.fetched);
    if (old_valid != g_weather.valid || old_ok != g_weather.state_ok || g_weather.valid)
        g_redraw = 1;
    return 1;
}

static int weather_online(void)
{
    return g_sys_status_ok && g_sys_status.net_link == 1;
}

static void weather_make_main(char *out, int cap)
{
    int p = 0;
    out[0] = 0;
    append_str(out, &p, cap, g_weather.temp);
    append_str(out, &p, cap, "°C ");
    append_str(out, &p, cap, g_weather.desc);
}

static void weather_make_range(char *out, int cap, const char *lo, const char *hi,
                               const char *type)
{
    int p = 0;
    out[0] = 0;
    append_str(out, &p, cap, lo);
    append_str(out, &p, cap, "~");
    append_str(out, &p, cap, hi);
    append_str(out, &p, cap, "°C ");
    append_str(out, &p, cap, type);
}

static void weather_make_city(char *out, int cap)
{
    int p = 0;
    out[0] = 0;
    append_str(out, &p, cap, g_weather.city);
    append_str(out, &p, cap, " · ");
    append_str(out, &p, cap, g_weather.shidu);
}

static void weather_poll_worker(int ticks)
{
    if (ticks < WEATHER_FIRST_TICK) return;
    if (!weather_online()) return;
    int fresh = g_weather.valid && g_weather.state_known && g_weather.state_ok;
    int interval = fresh ? WEATHER_OK_TICKS : WEATHER_RETRY_TICKS;
    if (g_weather_last_launch >= 0 && ticks - g_weather_last_launch < interval) return;
    g_weather_last_launch = ticks;
    printf("[DESK-SHELL] weather worker requested tick=%d interval=%d\n", ticks, interval);
    launch_app("/bin/weatherd.elf");
}

/* -------------------------------------------------------------------------
 * P3: 联网驱动仓库检查（对齐 hpdesk hs_check_driver_update_once 11581-11603）。
 * 解锁桌面、启动满 1800 tick 且链路 up 后只拉起一次非驻留 drvupd worker；
 * worker 写 /data/k2_drvupd.state（ok/count/reason），这里读盘后发一次通知：
 *   - ok=1 count>0 -> "System Update" / "Found N driver updates"（urgency=1）
 *   - 失败/空索引 -> "Driver store unreachable (network required)"（urgency=0）
 *   - 无 IPv4 lease (no_ip) -> 不误报不可达，600 tick 后重试（对应旧版等待 DHCP）
 * 启动只读旧 state 建基线、不弹旧通知；每次拉起前清掉旧 state，避免串结果。
 * ----------------------------------------------------------------------- */
#define DRVUPD_PATH_STATE "/data/k2_drvupd.state"
#define DRVUPD_FIRST_TICK 1800
#define DRVUPD_RETRY_TICKS 600
#define DRVUPD_TIMEOUT_TICKS 1200

typedef struct {
    int known;
    int ok;
    uint32_t attempt;
    uint32_t count;
    char reason[24];
} drvupd_state_t;

static drvupd_state_t g_drvupd;
static int g_drvupd_started;
static int g_drvupd_pending;
static int g_drvupd_last_launch = -1000000;

static void drvupd_parse_state(drvupd_state_t *s)
{
    memset(s, 0, sizeof(*s));
    char endv[8], okv[8];
    if (weather_file_read(DRVUPD_PATH_STATE) <= 0) return;
    if (!weather_kv("end", endv, (int)sizeof(endv)) || strcmp(endv, "1") != 0) return;
    if (!weather_kv("ok", okv, (int)sizeof(okv))) return;
    if (strcmp(okv, "1") != 0 && strcmp(okv, "0") != 0) return;
    char ver[8];
    if (weather_kv("ver", ver, (int)sizeof(ver)) && strcmp(ver, "1") != 0) return;
    s->known = 1;
    s->ok = (okv[0] == '1');
    s->attempt = weather_kv_u32("attempt", 0);
    s->count = weather_kv_u32("count", 0);
    weather_kv("reason", s->reason, (int)sizeof(s->reason));
}

static int drvupd_state_equal(const drvupd_state_t *a, const drvupd_state_t *b)
{
    if (a->known != b->known || a->ok != b->ok || a->attempt != b->attempt ||
        a->count != b->count) return 0;
    return strcmp(a->reason, b->reason) == 0;
}

static int drvupd_poll(void)
{
    drvupd_state_t ns;
    drvupd_parse_state(&ns);
    if (drvupd_state_equal(&ns, &g_drvupd)) return 0;
    g_drvupd = ns;
    if (!g_drvupd.known) return 1;
    printf("[DESK-SHELL] drvupd state ok=%d count=%u reason=%s attempt=%u\n",
           g_drvupd.ok, (unsigned)g_drvupd.count,
           g_drvupd.reason[0] ? g_drvupd.reason : "-",
           (unsigned)g_drvupd.attempt);
    if (g_drvupd_pending) {
        g_drvupd_pending = 0;
        if (g_drvupd.ok && g_drvupd.count > 0) {
            char nb[64];
            int p = 0;
            nb[0] = 0;
            append_str(nb, &p, (int)sizeof(nb), "Found ");
            append_int(nb, &p, (int)sizeof(nb), (int)g_drvupd.count);
            append_str(nb, &p, (int)sizeof(nb), " driver updates");
            notif_push("System Update", nb, 1);
        } else if (!g_drvupd.ok && strcmp(g_drvupd.reason, "no_ip") == 0) {
            printf("[DESK-SHELL] drvupd waiting for IPv4 lease\n");
            g_drvupd_started = 0;
        } else {
            notif_push("System Update", "Driver store unreachable (network required)", 0);
        }
    }
    return 1;
}

static void drvupd_poll_worker(int ticks)
{
    if (g_locked || oobe_ui_active()) return;
    if (g_drvupd_started) {
        if (g_drvupd_pending && ticks - g_drvupd_last_launch >= DRVUPD_TIMEOUT_TICKS) {
            g_drvupd_pending = 0;
            printf("[DESK-SHELL] drvupd worker timeout tick=%d\n", ticks);
            notif_push("System Update", "Driver store unreachable (network required)", 0);
        }
        return;
    }
    if (ticks < DRVUPD_FIRST_TICK) return;
    if (!weather_online()) return;
    if (g_drvupd_last_launch >= 0 && ticks - g_drvupd_last_launch < DRVUPD_RETRY_TICKS) return;
    g_drvupd_last_launch = ticks;
    g_drvupd_started = 1;
    g_drvupd_pending = 1;
    memset(&g_drvupd, 0, sizeof(g_drvupd));
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)DRVUPD_PATH_STATE);
    printf("[DESK-SHELL] drvupd worker requested tick=%d\n", ticks);
    launch_app("/bin/drvupd.elf");
}

static int read_wallpaper(void)
{
    return read_digit_file("/data/k2_wallpaper", 0, 5, 0);
}

static int read_wallpaper_layout(void)
{
    return read_digit_file("/data/k2_wallpaper_layout", 0, 4, 0);
}

/* S3c-2a: 统一检测高级配色/主题/壁纸/布局文件变化；返回 1 时主循环安排重绘。
 * 首次调用只建立基线，不触发重绘。 */
static int color_reload(void)
{
    hui_color_cfg_t nc;
    hui_color_cfg_load(&nc);
    uint32_t na = hui_color_read_auto();
    int th = read_theme();
    int wp = read_wallpaper();
    int lay = read_wallpaper_layout();
    if (!g_color_inited) {
        g_color_inited = 1;
        g_color_cfg = nc;
        g_color_auto_rgb = na;
        g_color_seen_theme = th;
        g_color_seen_wp = wp;
        g_color_seen_layout = lay;
        return 0;
    }
    int changed = 0;
    if (nc.accent != g_color_cfg.accent || nc.bg != g_color_cfg.bg) {
        if (nc.accent != g_color_cfg.accent) g_auto_logged = 0;
        printf("[DESK-SHELL] colors cfg accent=%d bg=%d source=settings\n",
               nc.accent, nc.bg);
        changed = 1;
    }
    if (na != g_color_auto_rgb) {
        printf("[DESK-SHELL] colors auto=0x%x source=desk\n", (unsigned)na);
        changed = 1;
    }
    if (th != g_color_seen_theme) {
        printf("[DESK-SHELL] theme=%d source=settings\n", th);
        g_auto_logged = 0;
        changed = 1;
    }
    if (wp != g_color_seen_wp || lay != g_color_seen_layout) changed = 1;
    g_color_cfg = nc;
    g_color_auto_rgb = na;
    g_color_seen_theme = th;
    g_color_seen_wp = wp;
    g_color_seen_layout = lay;
    return changed;
}

/* 壁纸编号在 S2b③b 对齐 hpdesk：0..2=PNG、3=DUSK、4=OCEAN、5=SOLID。
 * 旧 S2b 的编号（0=DEFAULT,1=DUSK,2=OCEAN,3=SUNRISE,4=FOREST,5=SOLID）
 * 只在没有 /data/k2_wp_schema 标记时做一次迁移；全新镜像构建时写入标记 2。 */
static void ensure_wallpaper_schema(void)
{
    int fd = open("/data/k2_wp_schema", 0);
    if (fd >= 0) { close(fd); return; }
    fd = open("/data/k2_wallpaper", 0);
    if (fd >= 0) {
        char c = 0;
        int n = read(fd, &c, 1);
        close(fd);
        int old = (n == 1 && c >= '0' && c <= '5') ? c - '0' : 0;
        int nw = old;
        if (old == 1) nw = 3;          /* 旧 DUSK -> 新 DUSK */
        else if (old == 2) nw = 4;     /* 旧 OCEAN -> 新 OCEAN */
        else if (old == 3 || old == 4) nw = 0; /* 临时 SUNRISE/FOREST -> DEFAULT PNG */
        write_digit_file("/data/k2_wallpaper", nw);
        printf("[DESK-SHELL] wallpaper schema 1->2 old=%d new=%d\n", old, nw);
    }
    write_digit_file("/data/k2_wp_schema", 2);
}

static int read_topbar_mode(void)
{
    return read_digit_file("/data/k2_topbar", 0, 2, 0);
}

static int topbar_inset(void)
{
    return read_topbar_mode() == 2 ? 8 : (8 + ui_bar_h() + 4);
}

/* ============================================================================
 * S3a: 实时系统状态、通知队列、控制中心/电源菜单/通知中心基础逻辑
 * ========================================================================== */
static void copy_bounded(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    while (src && src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static int sys_status_fetch(hepu_system_status_t *out)
{
    hepu_system_status_t st;
    memset(&st, 0, sizeof(st));
    int64_t r = syscall2(SYS_SYSTEM_STATUS, HEPU_STATUS_CMD_GET,
                         (uint64_t)(uintptr_t)&st);
    if (r < 0 || st.abi != HEPU_SYSTEM_STATUS_ABI || st.size != sizeof(st)) return 0;
    *out = st;
    return 1;
}

static int sys_status_same(const hepu_system_status_t *a, const hepu_system_status_t *b)
{
    return a->battery_state == b->battery_state &&
           a->battery_percent == b->battery_percent &&
           a->battery_charging == b->battery_charging &&
           a->battery_health == b->battery_health &&
           a->battery_minutes == b->battery_minutes &&
           a->battery_minutes_full == b->battery_minutes_full &&
           a->ac_present == b->ac_present &&
           a->ac_known == b->ac_known &&
           a->ac_online == b->ac_online &&
           a->audio_ready == b->audio_ready &&
           a->audio_volume == b->audio_volume &&
           a->audio_muted == b->audio_muted &&
           a->net_devices == b->net_devices &&
           a->net_link == b->net_link &&
           a->brightness_supported == b->brightness_supported &&
           a->brightness == b->brightness;
}

static int sys_status_poll(int force_redraw)
{
    hepu_system_status_t ns;
    int ok = sys_status_fetch(&ns);
    if (!ok) {
        if (g_sys_status_ok) printf("[DESK-SHELL] status syscall failed\n");
        return 0;
    }
    int changed = !g_sys_status_ok || !sys_status_same(&g_sys_status, &ns);
    g_sys_status = ns;
    g_sys_status_ok = 1;
    if (changed) {
        printf("[DESK-SHELL] status battery=%d pct=%d chg=%d ac=%d audio=%d vol=%d mute=%d netdev=%d link=%d bright=%d\n",
               ns.battery_state, ns.battery_percent, ns.battery_charging,
               ns.ac_online, ns.audio_ready, ns.audio_volume, ns.audio_muted,
               ns.net_devices, ns.net_link, ns.brightness_supported);
    }
    if (changed || force_redraw) g_redraw = 1;
    return changed;
}

static void system_status_control(int cmd, int val)
{
    int64_t r = syscall2(SYS_SYSTEM_STATUS, (uint64_t)cmd, (uint64_t)val);
    if (r < 0) printf("[DESK-SHELL] status ctl cmd=%d val=%d FAIL rc=%d\n", cmd, val, (int)r);
    sys_status_poll(1);
}

static void load_desktop_prefs(void)
{
    g_dnd = read_digit_file("/data/k2_dnd", 0, 1, 0);
    g_notif_pos = read_digit_file("/data/k2_notif_pos", 0, 3, 0);
}

static int notif_active_toasts(int *idx_out, int maxn)
{
    if (g_dnd) return 0;
    int n = 0;
    for (int i = g_notif_count - 1; i >= 0 && n < maxn; i--) {
        if (!g_notifs[i].used) continue;
        if (g_notifs[i].toast && g_notifs[i].toast_until > g_loop_ticks) idx_out[n++] = i;
    }
    return n;
}

static void notif_tick(void)
{
    int changed = 0;
    for (int i = 0; i < g_notif_count; i++) {
        if (!g_notifs[i].used) continue;
        if (g_notifs[i].toast && g_notifs[i].toast_until <= g_loop_ticks) {
            g_notifs[i].toast = 0;
            changed = 1;
        }
    }
    if (changed) g_redraw = 1;
}

static void notif_dismiss(int id)
{
    for (int i = 0; i < g_notif_count; i++) {
        if (g_notifs[i].used && g_notifs[i].id == id) {
            for (int j = i; j < g_notif_count - 1; j++) g_notifs[j] = g_notifs[j + 1];
            g_notif_count--;
            memset(&g_notifs[g_notif_count], 0, sizeof(g_notifs[g_notif_count]));
            if (g_notif_scroll > 0 && g_notif_scroll >= g_notif_count) g_notif_scroll = 0;
            printf("[DESK-SHELL] notify dismiss id=%d remain=%d\n", id, g_notif_count);
            g_redraw = 1;
            return;
        }
    }
}

static void notif_clear_all(void)
{
    int n = g_notif_count;
    memset(g_notifs, 0, sizeof(g_notifs));
    g_notif_count = 0;
    g_notif_scroll = 0;
    printf("[DESK-SHELL] notify clear-all removed=%d\n", n);
    g_redraw = 1;
}

static int notif_push(const char *title, const char *body, int urgency)
{
    if (g_notif_count >= NOTIF_MAX) {
        for (int i = 1; i < NOTIF_MAX; i++) g_notifs[i - 1] = g_notifs[i];
        g_notif_count = NOTIF_MAX - 1;
    }
    desk_notif_t *n = &g_notifs[g_notif_count++];
    memset(n, 0, sizeof(*n));
    n->used = 1;
    n->id = g_next_notif_id++;
    copy_bounded(n->title, sizeof(n->title), title ? title : "SYSTEM");
    copy_bounded(n->body, sizeof(n->body), body ? body : "");
    n->urgency = urgency ? 1 : 0;
    n->toast = g_dnd ? 0 : 1;
    n->toast_until = g_loop_ticks + NOTIF_TTL_TICKS;
    n->born_sec = time();
    n->born_tick = (uint64_t)g_loop_ticks;
    printf("[DESK-SHELL] notify id=%d urgency=%d title=%s body=%s dnd=%d\n",
           n->id, n->urgency, n->title, n->body, g_dnd);
    g_redraw = 1;
    return n->id;
}

static void dnd_set(int v)
{
    g_dnd = v ? 1 : 0;
    write_small_file("/data/k2_dnd", g_dnd ? "1" : "0");
    if (g_dnd) {
        for (int i = 0; i < g_notif_count; i++) g_notifs[i].toast = 0;
    }
    printf("[DESK-SHELL] dnd=%d\n", g_dnd);
    g_redraw = 1;
}

static const char *theme_name(int theme)
{
    if (theme == 2) return "DEEP TEAL";
    if (theme == 3) return "WARM AMBER";
    return "CREAM TEAL";
}

static void control_center_cycle_theme(void)
{
    int cur = read_theme();
    int next = cur >= 3 ? 1 : cur + 1;
    write_digit_file("/data/k2_theme", next);
    printf("[DESK-SHELL] cc theme=%d name=%s\n", next, theme_name(next));
    char body[64];
    int pos = 0;
    append_str(body, &pos, (int)sizeof(body), hui_tr("Theme applied: "));
    append_str(body, &pos, (int)sizeof(body), theme_name(next));
    notif_push("Appearance", body, 0);
    g_redraw = 1;
}

static void control_center_toggle_mute(void)
{
    if (!g_sys_status_ok || !g_sys_status.audio_ready) {
        notif_push("Audio", "No AC97 device is available", 1);
        return;
    }
    int want = g_sys_status.audio_muted ? 0 : 1;
    system_status_control(HEPU_STATUS_CMD_SET_MUTE, want);
    printf("[DESK-SHELL] cc mute=%d\n", want);
    notif_push("Audio", want ? "Output muted" : "Output unmuted", 0);
}

/* 顶栏可点击区域（命中与绘制共用同一套几何）。 */
typedef struct {
    int wifi_x, speaker_x, battery_x, gear_x, power_x;
    int icon_y, icon_size;
    int has_battery;
    int clock_x, clock_w;
} topbar_geom_t;

/* S3c-2c: 高倍率/小分辨率下逻辑顶栏宽度不足以按原间距放左中右三组，
 * 收窄时钟岛并压紧右侧图标间距（绘制与命中仍共用 topbar_geometry）。 */
static int topbar_compact_dense(int fw) { return fw < 480; }
static int topbar_compact_rw(int fw, int has_bat)
{
    if (!topbar_compact_dense(fw)) return has_bat ? 190 : 154;
    return has_bat ? 144 : 130;
}
static int topbar_compact_sp(int fw, int has_bat)
{
    if (!topbar_compact_dense(fw)) return 36;
    return has_bat ? 26 : 30;
}

static void topbar_geometry(topbar_geom_t *g)
{
    int fw = (int)g_fw;
    int mode = read_topbar_mode();
    int margin = 10, bar_top = 8, bar_h = ui_bar_h();
    memset(g, 0, sizeof(*g));
    g->icon_y = bar_top + (bar_h - 24) / 2;
    g->icon_size = 24;
    g->has_battery = (g_sys_status_ok &&
                      g_sys_status.battery_state != HEPU_BATTERY_ABSENT);
    int dense = topbar_compact_dense(fw);
    if (mode == 1) {
        int rw = topbar_compact_rw(fw, g->has_battery);
        int sp = topbar_compact_sp(fw, g->has_battery);
        int off = dense ? 8 : 11;
        int rx = fw - margin - rw;
        if (g->has_battery) {
            g->battery_x = rx + off;
            g->wifi_x = g->battery_x + sp;
            g->speaker_x = g->wifi_x + sp;
            g->gear_x = g->speaker_x + sp;
            g->power_x = g->gear_x + sp;
        } else {
            g->wifi_x = rx + off;
            g->speaker_x = g->wifi_x + sp;
            g->gear_x = g->speaker_x + sp;
            g->power_x = g->gear_x + sp;
        }
        g->clock_w = ui_clamp(g_ui_cfg.island_width, 60, dense ? 108 : 140);
        g->clock_x = (fw - g->clock_w) / 2;
    } else if (mode == 0) {
        if (dense) {
            g->power_x = fw - margin - 24;
            g->gear_x = g->power_x - 30;
            g->speaker_x = g->gear_x - 30;
            g->wifi_x = g->speaker_x - 30;
            g->battery_x = g->wifi_x - 30;
            g->clock_w = ui_clamp(g_ui_cfg.island_width, 60, 108);
        } else {
            int power_x = fw - margin - 14 - 24 - margin;
            g->power_x = power_x;
            g->gear_x = power_x - 34;
            g->speaker_x = power_x - 68;
            g->wifi_x = power_x - 102;
            g->battery_x = power_x - 136;
            g->clock_w = ui_clamp(g_ui_cfg.island_width, 60, 180);
        }
        g->clock_x = (fw - g->clock_w) / 2;
    }
}

/* P3 灵动岛（hpdesk hs_island_rect / hs_ease_out_cubic / hs_island_tick 同源）：
 * 收起 = 顶栏时钟槽；展开 = 居中悬浮 360x120 面板，顶部固定在顶栏上沿向下扩展。
 * 绘制、hover 命中、展开态点击/外部关闭全部共用这一套矩形。 */
static int island_ease_out_cubic(int p)
{
    if (p <= 0) return 0;
    if (p >= 100) return 100;
    int m = 100 - p;
    return 100 - (m * m * m) / 10000;
}

static void island_geometry(int *ox, int *oy, int *ow, int *oh)
{
    topbar_geom_t g;
    topbar_geometry(&g);
    int fw = (int)g_fw, fh = (int)g_fh;
    int bar_top = 8, bar_h = ui_bar_h();
    int sw = g.clock_w;
    int sh = ui_clamp(g_ui_cfg.island_height, 20, bar_h);
    int tw = 360, th = 120;
    if (tw > fw - 16) tw = fw - 16;
    if (tw < sw) tw = sw;
    int max_h = fh - bar_top - 8;
    if (max_h < sh) max_h = sh;
    if (th > max_h) th = max_h;
    int e = island_ease_out_cubic(g_island_t);
    int w = sw + (tw - sw) * e / 100;
    int h = sh + (th - sh) * e / 100;
    int x = (fw - w) / 2;
    int y = bar_top + (bar_h - h) / 2;
    if (y < bar_top) y = bar_top;
    *ox = x; *oy = y; *ow = w; *oh = h;
}

static void island_set_expanded(int on, const char *source)
{
    on = on ? 1 : 0;
    g_island_expanded = on;
    g_island_target = on ? 100 : 0;
    g_redraw = 1;
    printf("[DESK-SHELL] island expanded=%d target=%d source=%s\n",
           g_island_expanded, g_island_target, source ? source : "-");
}

static void island_anim_tick(void)
{
    if (g_island_t == g_island_target) return;
    int step = 8;   /* hpdesk hs_island_tick: 约 120ms @60fps；本循环 10ms/tick */
    if (g_island_t < g_island_target) {
        g_island_t += step;
        if (g_island_t > g_island_target) g_island_t = g_island_target;
    } else {
        g_island_t -= step;
        if (g_island_t < g_island_target) g_island_t = g_island_target;
    }
    printf("[DESK-SHELL] island t=%d target=%d\n", g_island_t, g_island_target);
    g_redraw = 1;
}

/* 灵动岛展开态 CPU%/MEM%：与 tasks_gui 同源 SYS_TASK_SAMPLE 两次采样差分，
 * 不写死 hpdesk 演示里的 35%/60%。首拍只建基线，CPU 显示 -- 直到第二拍。 */
static void island_stats_poll(void)
{
    hepu_task_sample_t s;
    memset(&s, 0, sizeof(s));
    int rc = (int)syscall1(SYS_TASK_SAMPLE, (uint64_t)(uintptr_t)&s);
    if (rc != 0 || s.abi != HEPU_TASK_SAMPLE_ABI ||
        s.size != (uint32_t)sizeof(s)) {
        g_island_stat_prev_ok = 0;
        g_island_cpu_valid = 0;
        g_island_mem_valid = 0;
        return;
    }
    int changed = 0;
    if (s.mem_total_bytes > 0) {
        uint64_t mp = (s.mem_used_bytes * 100ULL) / s.mem_total_bytes;
        if (mp > 100ULL) mp = 100ULL;
        if (!g_island_mem_valid || (int)mp != g_island_mem_pct) changed = 1;
        g_island_mem_pct = (int)mp;
        g_island_mem_valid = 1;
    }
    if (!g_island_stat_prev_ok) {
        g_island_stat_prev = s;
        g_island_stat_prev_ok = 1;
        g_island_cpu_valid = 0;
    } else if (s.uptime_ms > g_island_stat_prev.uptime_ms) {
        uint64_t dt = s.uptime_ms - g_island_stat_prev.uptime_ms;
        if (dt >= 200ULL) {
            uint64_t dbusy = s.busy_ticks > g_island_stat_prev.busy_ticks ?
                             s.busy_ticks - g_island_stat_prev.busy_ticks : 0;
            uint32_t ncpu = s.ncpu ? s.ncpu : 1;
            uint64_t cap = dt * (uint64_t)ncpu;
            uint64_t pct = cap ? (dbusy * 100ULL + cap / 2ULL) / cap : 0;
            if (pct > 100ULL) pct = 100ULL;
            if (!g_island_cpu_valid || (int)pct != g_island_cpu_pct) changed = 1;
            g_island_cpu_pct = (int)pct;
            g_island_cpu_valid = 1;
            g_island_stat_prev = s;
        }
    } else if (s.uptime_ms < g_island_stat_prev.uptime_ms) {
        g_island_stat_prev = s;
        g_island_cpu_valid = 0;
    }
    if (changed && (g_island_expanded || g_island_t > 0)) g_redraw = 1;
}

/* P2-3: 顶栏系统托盘胶囊几何（绘制与命中共用）。位于时钟岛与右侧状态
 * 胶囊之间的空位；512 逻辑宽（200% 密集模式）自动收窄成图标+计数样式。 */
static void tray_pill_geometry(int *ox, int *oy, int *ow, int *oh)
{
    *ox = 0; *oy = 0; *ow = 0; *oh = 0;
    int mode = read_topbar_mode();
    if (mode == 2) return;
    topbar_geom_t g;
    topbar_geometry(&g);
    int fw = (int)g_fw;
    int dense = topbar_compact_dense(fw);
    int min_x = g.power_x;
    if (g.wifi_x < min_x) min_x = g.wifi_x;
    if (g.speaker_x < min_x) min_x = g.speaker_x;
    if (g_panel_cc && g.gear_x < min_x) min_x = g.gear_x;
    if (g.has_battery && g.battery_x < min_x) min_x = g.battery_x;
    int tw = dense ? 58 : (mode == 1 ? 104 : 116);
    int bh = ui_bar_h();
    int th = bh >= 28 ? 24 : bh - 4;
    int ty = 8 + (bh - th) / 2;
    int left_limit = 10;
    if (g_panel_island) left_limit = g.clock_x + g.clock_w + (dense ? 2 : 10);
    int right_limit = min_x - (dense ? 8 : 14);
    int avail = right_limit - left_limit;
    if (avail >= 42) {
        if (tw > avail) tw = avail;
        int tx = right_limit - tw;
        if (tx < left_limit) tx = left_limit;
        *ox = tx; *oy = ty; *ow = tw; *oh = th;
        return;
    }
    /* 512 逻辑宽（200%）等窄顶栏：右侧时钟与状态图标之间放不下，退到
     * 左胶囊/APPS 与时钟岛之间的空位，用 2x2 小方块+计数样式。 */
    int lr = mode == 1 ? (10 + (dense ? 60 : 132)) : (fw >= 400 ? 150 : 76);
    int rr = g_panel_island ? g.clock_x - 6 : right_limit;
    int avail2 = rr - lr - 2;
    if (avail2 < 22) return;
    tw = 44;
    if (tw > avail2) tw = avail2;
    *ox = rr - tw; *oy = ty; *ow = tw; *oh = th;
}

static topbar_icon_t topbar_icon_at(int x, int y)
{
    if (read_topbar_mode() == 2) return TB_ICON_NONE;
    topbar_geom_t g;
    topbar_geometry(&g);
    int bt = 8, bb = 8 + ui_bar_h();
    if (y < bt || y > bb) return TB_ICON_NONE;
    int tx, ty, tw, th;
    tray_pill_geometry(&tx, &ty, &tw, &th);
    if (tw > 0 && x >= tx - 2 && x < tx + tw + 2 && y >= ty - 2 && y < ty + th + 2)
        return TB_ICON_TRAY;
    /* 命中区每个图标 28px 宽（图标 24 + 左右各 2，不重叠）。 */
    struct { int icon; topbar_icon_t name; } slots[5] = {
        { g.power_x, TB_ICON_POWER }, { g.gear_x, TB_ICON_GEAR },
        { g.speaker_x, TB_ICON_SPEAKER }, { g.wifi_x, TB_ICON_WIFI },
        { g.battery_x, TB_ICON_BATTERY },
    };
    for (int i = 0; i < 5; i++) {
        if (slots[i].name == TB_ICON_BATTERY && !g.has_battery) continue;
        if (slots[i].name == TB_ICON_GEAR && !g_panel_cc) continue;
        if (x >= slots[i].icon - 2 && x < slots[i].icon + 26) return slots[i].name;
    }
    if (g_panel_island &&
        x >= g.clock_x && x < g.clock_x + g.clock_w)
        return TB_ICON_CLOCK;
    return TB_ICON_NONE;
}

static void close_all_popovers(void)
{
    g_cc_open = 0; g_cc_vol_drag = 0; g_power_menu_open = 0;
    g_notif_center_open = 0; g_battery_panel_open = 0;
    g_tray_open = 0; g_tray_scroll = 0;
}

/* 面板几何 */
static void cc_geometry(int *x, int *y, int *w, int *h)
{
    int fw = (int)g_fw, fh = (int)g_fh;
    int ww = ui_clamp(g_ui_cfg.cc_width, 280, 640);
    int hh = ui_clamp(g_ui_cfg.cc_height, 300, 700);
    if (ww > fw - 20) ww = fw - 20;
    if (ww < 160) ww = 160;
    int xx = fw - ww - 10;
    int yy = topbar_inset() + 6;
    if (xx < 10) xx = 10;
    if (yy + hh > fh - 10) hh = fh - 10 - yy;
    if (hh < 160) hh = 160;
    if (yy + hh > fh) yy = fh - hh;
    if (yy < 0) yy = 0;
    *x = xx; *y = yy; *w = ww; *h = hh;
}

/* P2-3: 控制中心三页统一几何。左侧 72px 导航栏 + 右侧内容区；底部
 * POWER / NOTIFICATIONS 按钮在所有页面保留。 */
static const char *const g_cc_page_names[3] = {
    "QUICK CONTROLS", "DEVICES", "AUDIO"
};
static int cc_content_x(int x) { return x + 96; }
static int cc_content_w(int w) { return w - 96 - 14; }

static void cc_page_tab_rect(int x, int y, int idx, rect_t *out)
{
    out->x = x + 12;
    out->y = y + 54 + idx * 48;
    out->w = 72;
    out->h = 42;
}

static void cc_tile_rect(int x, int y, int w, int idx, rect_t *out)
{
    int cx = cc_content_x(x), cw = cc_content_w(w);
    int gap = 8;
    int tw = (cw - gap) / 2;
    int th = 54;
    int col = idx % 2, row = idx / 2;
    out->x = cx + col * (tw + gap);
    out->y = y + 52 + row * (th + 8);
    out->w = tw; out->h = th;
}

static void cc_volume_track(int x, int y, int w, int h, rect_t *out)
{
    out->x = cc_content_x(x); out->y = y + (h < 370 ? 252 : 276);
    out->w = cc_content_w(w); out->h = 10;
}

static void cc_audio_slider_rect(int x, int y, int w, rect_t *out)
{
    out->x = cc_content_x(x); out->y = y + 118;
    out->w = cc_content_w(w); out->h = 14;
}

static void cc_audio_mute_rect(int x, int y, rect_t *out)
{
    out->x = cc_content_x(x); out->y = y + 154;
    out->w = 132; out->h = 36;
}

static void cc_audio_card_rect(int x, int y, int w, int h, rect_t *out)
{
    out->x = cc_content_x(x);
    /* 高度不足以放下四行状态卡时（如 200% 下 322 高），上移卡片并用紧凑
     * 两/三行内容，底边停在页脚按钮上方 4px，避免文字盖住页脚。 */
    if (h < 388) {
        out->y = y + 206;
        out->h = h - 206 - 54;
        if (out->h < 50) out->h = 50;
    } else {
        out->y = y + 222;
        out->h = h - 222 - 64;
    }
    out->w = cc_content_w(w);
}

static void cc_device_row_rect(int x, int y, int w, int h, int idx, rect_t *out)
{
    out->x = cc_content_x(x);
    /* 200% 默认配置下 CC 高度被逻辑屏钳到 322：四行设备卡压缩到 40+4，
     * 给下方 OPEN SETTINGS / TASK MANAGER 与页脚按钮留出空间。 */
    if (h < 368) {
        out->y = y + 50 + idx * 44;
        out->h = 40;
    } else {
        out->y = y + 52 + idx * 56;
        out->h = 48;
    }
    out->w = cc_content_w(w);
}

static void cc_device_btn_rect(int x, int y, int w, int h, int which, rect_t *out)
{
    int cx = cc_content_x(x), cw = cc_content_w(w), gap = 8;
    int bw = (cw - gap) / 2;
    out->x = cx + which * (bw + gap);
    out->y = y + (h < 368 ? 228 : (h < 460 ? 276 : 306));
    out->w = bw; out->h = 36;
}

/* 当前页可拖动的音量轨道：QUICK 用小轨道，AUDIO 用大轨道，DEVICES 无。 */
static void cc_active_volume_track(int x, int y, int w, int h, rect_t *out)
{
    (void)h;
    if (g_cc_page == 0) cc_volume_track(x, y, w, h, out);
    else if (g_cc_page == 2) cc_audio_slider_rect(x, y, w, out);
    else { out->x = out->y = out->w = out->h = 0; }
}

static void cc_button_rect(int x, int y, int w, int h, int which, rect_t *out)
{
    /* which 0=POWER... 1=NOTIFICATIONS；窄配置宽(360)按可用宽改比例避免重叠 */
    int pad = 16, by = y + h - 50, bh = 36;
    int inner = w - 2 * pad, gap = 8;
    int pw = 146, nw = 196;
    if (pw + gap + nw > inner) {
        int avail = inner - gap;
        pw = avail * 42 / 100;
        nw = avail - pw;
    }
    if (which == 0) {
        out->x = x + pad; out->w = pw;
    } else {
        out->w = nw; out->x = x + w - pad - out->w;
    }
    out->y = by; out->h = bh;
}

static void power_menu_geometry(int *x, int *y, int *w, int *h)
{
    int fw = (int)g_fw;
    topbar_geom_t g; topbar_geometry(&g);
    int ww = POWER_MENU_W, hh = 8 + 26 + 4 * 38;
    int xx = g.power_x + g.icon_size - ww;
    if (xx < 10) xx = 10;
    if (xx + ww > fw - 10) xx = fw - 10 - ww;
    *x = xx; *y = topbar_inset() + 6; *w = ww; *h = hh;
}

static void notif_center_geometry(int *x, int *y, int *w, int *h)
{
    int fw = (int)g_fw, fh = (int)g_fh;
    int ww = 372, hh = 520;
    int xx = fw - ww - 10;
    int yy = topbar_inset() + 6;
    if (xx < 10) xx = 10;
    if (yy + hh > fh - 10) hh = fh - 10 - yy;
    *x = xx; *y = yy; *w = ww; *h = hh;
}

static void battery_panel_geometry(int *x, int *y, int *w, int *h)
{
    int fw = (int)g_fw;
    topbar_geom_t g; topbar_geometry(&g);
    int ww = 260, hh = 136;
    int xx = g.battery_x + g.icon_size - ww;
    if (xx < 10) xx = 10;
    if (xx + ww > fw - 10) xx = fw - 10 - ww;
    *x = xx; *y = topbar_inset() + 6; *w = ww; *h = hh;
}

static void toast_geometry(int index, int *x, int *y, int *w, int *h)
{
    int fw = (int)g_fw, fh = (int)g_fh;
    int ww = NOTIF_SIDE_W, hh = NOTIF_SIDE_H;
    int gap = 8;
    int top = (g_notif_pos == 0 || g_notif_pos == 1);
    int left = (g_notif_pos == 1 || g_notif_pos == 3);
    int xx = left ? 12 : fw - ww - 12;
    int yy;
    if (top) {
        yy = topbar_inset() + 8 + index * (hh + gap);
    } else {
        yy = fh - 60 - hh - index * (hh + gap);
    }
    *x = xx; *y = yy; *w = ww; *h = hh;
}


static wp_png_image_t g_wp_img;
static wp_jpeg_image_t g_wp_jpeg_img;
static int g_wp_img_style = -1;
static int g_wp_img_ok;
static int g_wp_img_kind;   /* 0 none / 1 PNG / 2 JPEG */

static int ensure_png_source(int style)
{
    if (style < 0 || style > 2) return 0;
    if (g_wp_img_style != style) {
        g_wp_img_style = style;
        g_wp_img_ok = 0;
        g_wp_img_kind = 0;
        int rcj = wp_jpeg_decode_file(g_wp_jpg_paths[style], &g_wp_jpeg_img);
        if (rcj == 0) {
            g_wp_img_ok = 1;
            g_wp_img_kind = 2;
            printf("[DESK-SHELL] wallpaper JPEG style=%s path=%s ok %dx%d\n",
                   g_wp_names[style], g_wp_jpg_paths[style],
                   g_wp_jpeg_img.width, g_wp_jpeg_img.height);
        } else {
            int rc = wp_png_decode_file(g_wp_png_paths[style], &g_wp_img);
            if (rc == 0) {
                g_wp_img_ok = 1;
                g_wp_img_kind = 1;
                printf("[DESK-SHELL] wallpaper PNG style=%s path=%s ok %dx%d ch=%d\n",
                       g_wp_names[style], g_wp_png_paths[style],
                       g_wp_img.width, g_wp_img.height, g_wp_img.channels);
            } else {
                /* 扩展名仍是 .png 但内容实际是 JPEG：按魔数再尝试一次 JPEG。 */
                int rc2 = wp_jpeg_decode_file(g_wp_png_paths[style], &g_wp_jpeg_img);
                if (rc2 == 0) {
                    g_wp_img_ok = 1;
                    g_wp_img_kind = 2;
                    printf("[DESK-SHELL] wallpaper JPEG(magic) style=%s path=%s ok %dx%d\n",
                           g_wp_names[style], g_wp_png_paths[style],
                           g_wp_jpeg_img.width, g_wp_jpeg_img.height);
                } else {
                    printf("[DESK-SHELL] wallpaper load fail style=%s png_rc=%d jpg_rc=%d fallback=gradient\n",
                           g_wp_names[style], rc, rcj);
                }
            }
        }
    }
    return g_wp_img_ok;
}

/* 旧程序化壁纸：作为 PNG 失败回退与 DUSK/OCEAN 预设的同一套源像素接口。 */
static uint32_t wp_gradient_rgb(int theme, int u, int v)
{
    uint32_t c00 = 0x0E3644u, c10 = 0x1C4954u, c01 = 0x14424Cu, c11 = 0x546452u;
    if (theme == 2) { c00 = 0x10161Bu; c10 = 0x1B242Au; c01 = 0x161D22u; c11 = 0x3A3028u; }
    else if (theme == 3) { c00 = 0x3D2B21u; c10 = 0x5A3E2Bu; c01 = 0x4B3325u; c11 = 0x9A744Au; }
    uint32_t top = lerp_rgb(c00, c10, u);
    uint32_t bot = lerp_rgb(c01, c11, u);
    return lerp_rgb(top, bot, v);
}

/* u/v 使用 0..1024 的连续坐标，放大到屏幕时渐变/落日边缘不会出现 8-bit 台阶。 */
static uint32_t wp_proc_rgb(int style, int theme, int u, int v)
{
    int u8 = u >> 2, v8 = v >> 2;
    if (style == 3) {
        /* DUSK: 紫→橙天空 + 落日 */
        int dx = (u - 512) * 16 / 9;
        int dy = v - 768;
        if (dx * dx + dy * dy < 168 * 168) return 0x00FFD680u;
        return lerp_rgb(0x002B1B3Du, 0x00E8834Au, v8);
    }
    if (style == 4) return lerp_rgb(0x000B3B4Fu, 0x00123E7Cu, v8);
    return wp_gradient_rgb(theme, u8, v8);
}

static void wp_source_dims(int style, int *sw, int *sh)
{
    if (style >= 0 && style <= 2 && ensure_png_source(style)) {
        *sw = g_wp_img_kind == 2 ? g_wp_jpeg_img.width : g_wp_img.width;
        *sh = g_wp_img_kind == 2 ? g_wp_jpeg_img.height : g_wp_img.height;
    } else {
        /* 程序化预设与失败回退使用 512x288（16:9）虚拟源图。 */
        *sw = 512;
        *sh = 288;
    }
    if (*sw < 1) *sw = 1;
    if (*sh < 1) *sh = 1;
}

static uint32_t wp_rgb_at_source(int style, int theme, int sx, int sy, int sw, int sh)
{
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (sx >= sw) sx = sw - 1;
    if (sy >= sh) sy = sh - 1;
    if (style >= 0 && style <= 2 && g_wp_img_ok && g_wp_img_style == style) {
        if (g_wp_img_kind == 2) return wp_jpeg_rgb_at(&g_wp_jpeg_img, sx, sy);
        return wp_png_rgb_at(&g_wp_img, sx, sy);
    }
    int u = sw > 1 ? sx * 1023 / (sw - 1) : 0;
    int v = sh > 1 ? sy * 1023 / (sh - 1) : 0;
    return wp_proc_rgb(style, theme, u, v);
}

static void build_bg_cache(int theme, int style, int layout, int w, int h)
{
    if (style == 5) {
        for (int i = 0; i < w * h; i++) g_bg_cache[i] = g_pal.bg;
        g_bg_cache_theme = theme; g_bg_cache_wp = style;
        g_bg_cache_layout = layout; g_bg_cache_w = w; g_bg_cache_h = h;
        g_bg_cache_bg = g_pal.bg;
        return;
    }

    int sw = 512, sh = 288;
    wp_source_dims(style, &sw, &sh);
    int dw = w, dh = h, dx = 0, dy = 0;
    int stretch = 0, tile = 0;
    if (layout == 2) {
        stretch = 1; /* STRETCH: 非等比铺满全屏 */
    } else if (layout == 3) {
        tile = 1;    /* TILE: 源图原始尺寸重复平铺 */
    } else if (layout == 4) {
        dw = sw; dh = sh; dx = (w - dw) / 2; dy = (h - dh) / 2; /* CENTER: 原始尺寸居中 */
    } else if (layout == 0) {
        /* FILL: 等比覆盖全屏，多余部分居中裁剪 */
        if ((long)w * sh >= (long)h * sw) { dw = w; dh = (int)((long)sh * w / sw); }
        else { dh = h; dw = (int)((long)sw * h / sh); }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        dx = (w - dw) / 2; dy = (h - dh) / 2;
    } else {
        /* FIT: 等比完整入屏，四周/上下留主题底色 */
        if ((long)w * sh >= (long)h * sw) { dh = h; dw = (int)((long)sw * h / sh); }
        else { dw = w; dh = (int)((long)sh * w / sw); }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        dx = (w - dw) / 2; dy = (h - dh) / 2;
    }

    int img_ok = (style >= 0 && style <= 2 && ensure_png_source(style));
    if (img_ok) {
        /* PNG/JPEG 图片：逐像素采样源图（最近邻）；缓存只建一次，不逐帧解码。 */
        static int16_t xmap[4096];
        int cw = w <= 4096 ? w : 4096;
        for (int x = 0; x < cw; x++) {
            int sx;
            if (stretch) sx = (int)((long)x * sw / w);
            else if (tile) sx = x % sw;
            else sx = (int)((long)(x - dx) * sw / dw);
            if (sx < 0 || sx >= sw) xmap[x] = -1;
            else xmap[x] = (int16_t)sx;
        }
        for (int y = 0; y < h; y++) {
            uint32_t *row = g_bg_cache + y * w;
            int sy;
            if (stretch) sy = (int)((long)y * sh / h);
            else if (tile) sy = y % sh;
            else sy = (int)((long)(y - dy) * sh / dh);
            int y_ok = sy >= 0 && sy < sh;
            for (int x = 0; x < w; x++) {
                if (x >= cw) { row[x] = g_pal.bg; continue; }
                int sx = xmap[x];
                if (!y_ok || sx < 0) row[x] = g_pal.bg;
                else if (g_wp_img_kind == 2) row[x] = wp_jpeg_rgb_at(&g_wp_jpeg_img, sx, sy);
                else row[x] = wp_png_rgb_at(&g_wp_img, sx, sy);
            }
        }
    } else {
        /* 程序化渐变/落日与 PNG 失败回退：直接按 0..255 归一化坐标算色，
         * 放大到屏幕时不会出现 512x288 虚拟源图的像素台阶。 */
        for (int y = 0; y < h; y++) {
            uint32_t *row = g_bg_cache + y * w;
            int y_ok = 1, v = 0;
            if (stretch) {
                v = h > 1 ? y * 1023 / (h - 1) : 0;
            } else if (tile) {
                v = sh > 1 ? (y % sh) * 1023 / (sh - 1) : 0;
            } else {
                int yy = y - dy;
                if (yy < 0 || yy >= dh) y_ok = 0;
                else v = dh > 1 ? yy * 1023 / (dh - 1) : 0;
            }
            for (int x = 0; x < w; x++) {
                int x_ok = 1, u = 0;
                if (stretch) {
                    u = w > 1 ? x * 1023 / (w - 1) : 0;
                } else if (tile) {
                    u = sw > 1 ? (x % sw) * 1023 / (sw - 1) : 0;
                } else {
                    int xx = x - dx;
                    if (xx < 0 || xx >= dw) x_ok = 0;
                    else u = dw > 1 ? xx * 1023 / (dw - 1) : 0;
                }
                if (!x_ok || !y_ok) row[x] = g_pal.bg;
                else row[x] = wp_proc_rgb(style, theme, u, v);
            }
        }
    }
    g_bg_cache_theme = theme;
    g_bg_cache_wp = style;
    g_bg_cache_layout = layout;
    g_bg_cache_w = w;
    g_bg_cache_h = h;
    g_bg_cache_bg = g_pal.bg;
}

/* S3c-2a: 壁纸淡入只混合壁纸层（随后窗口/顶栏/文字仍按新帧全不透明重画）。
 * 旧壁纸在重建缓存前降采样进 g_wp_fade_buf，16 帧内由旧→新线性淡入。 */
static int wp_fade_active(void)
{
    return g_wp_fade_left > 0 && g_wp_fade_sw > 0 && g_wp_fade_sh > 0;
}

static void wp_fade_capture(int w, int h)
{
    if (g_bg_cache_w != w || g_bg_cache_h != h || g_bg_cache_wp < 0) return;
    for (int y = 0; y < WP_FADE_H; y++) {
        int sy = y * h / WP_FADE_H;
        const uint32_t *srow = g_bg_cache + sy * w;
        uint32_t *drow = g_wp_fade_buf + y * WP_FADE_W;
        for (int x = 0; x < WP_FADE_W; x++) {
            int sx = x * w / WP_FADE_W;
            drow[x] = srow[sx];
        }
    }
    g_wp_fade_sw = w;
    g_wp_fade_sh = h;
    g_wp_fade_left = WP_FADE_FRAMES;
    printf("[DESK-SHELL] wallpaper fade start frames=%d old=%dx%d\n",
           WP_FADE_FRAMES, WP_FADE_W, WP_FADE_H);
}

static void wp_fade_apply(int w, int h)
{
    if (!wp_fade_active()) return;
    if (g_wp_fade_sw != w || g_wp_fade_sh != h) { g_wp_fade_left = 0; return; }
    int left = g_wp_fade_left;
    int a_old = left * 255 / WP_FADE_FRAMES; /* 255 → 15 */
    int a_new = 255 - a_old;
    for (int y = 0; y < h; y++) {
        const uint32_t *orow = g_wp_fade_buf + (y * WP_FADE_H / h) * WP_FADE_W;
        uint32_t *drow = g_surf.px + (uint32_t)y * (uint32_t)g_surf.stride;
        for (int x = 0; x < w; x++) {
            uint32_t old = orow[x * WP_FADE_W / w];
            uint32_t nw = drow[x];
            int r = (((old >> 16) & 0xFF) * a_old + ((nw >> 16) & 0xFF) * a_new) >> 8;
            int g = (((old >> 8) & 0xFF) * a_old + ((nw >> 8) & 0xFF) * a_new) >> 8;
            int b = ((old & 0xFF) * a_old + (nw & 0xFF) * a_new) >> 8;
            drow[x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
    g_wp_fade_left--;
    if (g_wp_fade_left <= 0) {
        g_wp_fade_left = 0;
        printf("[DESK-SHELL] wallpaper fade done frames=%d\n", WP_FADE_FRAMES);
    } else {
        g_redraw = 1; /* 下一轮主循环继续画下一淡入帧 */
    }
}

/* S3c-2a: 壁纸取色 —— 6x4 网格取最高饱和度像素，旋转主题强调色相得 AUTO 强调色，
 * 写入 /data/k2_colors.auto 供内置应用同步；纯色/低饱和时回落主题强调色。 */
static void auto_accent_refresh(int theme)
{
    if (g_color_cfg.accent != HUI_COLOR_ACCENT_AUTO) return;
    if (g_bg_cache_w != g_pw || g_bg_cache_h != g_ph || g_bg_cache_wp < 0)
        return;
    uint32_t sample = hui_color_sample_wallpaper(g_bg_cache, g_bg_cache_w,
                                                  g_bg_cache_h, g_bg_cache_w);
    uint32_t resolved = hui_color_auto_from_sample(theme, sample);
    int changed = (resolved != g_color_auto_rgb);
    if (changed) {
        g_color_auto_rgb = resolved;
        (void)hui_color_write_auto(resolved);
    }
    if (changed || !g_auto_logged) {
        printf("[DESK-SHELL] accent auto sampled=0x%x resolved=0x%x theme=%d%s\n",
               (unsigned)sample, (unsigned)resolved, theme,
               resolved ? "" : " fallback=theme");
        g_auto_logged = 1;
    }
}

static void draw_wallpaper(int theme)
{
    /* 壁纸是物理像素图像层，不随 UI 缩放；始终铺满 g_pw x g_ph。 */
    int w = g_pw, h = g_ph;
    if (w <= 0 || h <= 0) return;
    int style = read_wallpaper();
    int layout = read_wallpaper_layout();
    static int logged_wp = -1, logged_layout = -1;
    if (style != logged_wp || layout != logged_layout) {
        printf("[DESK-SHELL] wallpaper=%s(%d) layout=%s(%d)\n",
               g_wp_names[style], style, g_wp_layout_names[layout], layout);
        logged_wp = style;
        logged_layout = layout;
    }
    if (g_bg_cache && w * h <= g_bg_cache_cap_px) {
        /* g_pal.bg 只在纯色/留边布局可见；PNG 满屏时仅改背景色不重建缓存。 */
        int bg_visible = (style == 5 || layout == 1 || layout == 4);
        int need_rebuild = (g_bg_cache_theme != theme || g_bg_cache_wp != style ||
                            g_bg_cache_layout != layout || g_bg_cache_w != w ||
                            g_bg_cache_h != h ||
                            (bg_visible && g_bg_cache_bg != g_pal.bg));
        if (need_rebuild) {
            wp_fade_capture(w, h);
            g_auto_logged = 0;
            build_bg_cache(theme, style, layout, w, h);
            g_bg_ver++;
        }
        for (int y = 0; y < h; y++) {
            uint32_t *drow = g_fb_surf.px + (uint32_t)y * (uint32_t)g_fb_surf.stride;
            const uint32_t *srow = g_bg_cache + y * w;
            for (int x = 0; x < w; x++) drow[x] = srow[x];
        }
        if (wp_fade_active()) wp_fade_apply(w, h);
    } else {
        uint32_t base = g_pal.bg;
        if (style != 5) {
            int sw = 512, sh = 288;
            wp_source_dims(style, &sw, &sh);
            base = wp_rgb_at_source(style, theme, sw / 2, sh / 2, sw, sh);
        }
        hui_fill_rect(&g_fb_surf, 0, 0, w, h, base);
    }
    auto_accent_refresh(theme);
}

/* ---- civil time (RTC seconds are local wall clock; no timezone shift) ---- */
static void civil_from_days(int64_t z, int *yy, int *mm, int *dd)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)yoe + (int)era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2);
    *yy = y; *mm = (int)m; *dd = (int)d;
}

static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static int clock_snapshot(hepu_sys_clock_t *c)
{
    for (unsigned i = 0; i < sizeof(*c); i++) ((uint8_t *)c)[i] = 0;
    if (syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_CLOCK_SNAPSHOT,
                 (uint64_t)(uintptr_t)c) != 0) return 0;
    if (c->abi != HEPU_SYSTOOLS_ABI) return 0;
    if (c->year < 2000 || c->month < 1 || c->month > 12 ||
        c->day < 1 || c->day > 31) return 0;
    if (c->hour < 0 || c->hour > 23 || c->minute < 0 || c->minute > 59 ||
        c->second < 0 || c->second > 59) return 0;
    return 1;
}

static uint64_t clock_local_sec(const hepu_sys_clock_t *c)
{
    int64_t days = days_from_civil(c->year, c->month, c->day);
    return (uint64_t)days * 86400ULL + (uint64_t)c->hour * 3600ULL +
           (uint64_t)c->minute * 60ULL + (uint64_t)c->second;
}

static void append_pad_int(char *dst, int *pos, int max, int v, int width)
{
    char b[16];
    int n = 0;
    if (v < 0) v = 0;
    do { b[n++] = (char)('0' + (v % 10)); v /= 10; } while (v > 0 && n < (int)sizeof(b));
    while (n < width && n < (int)sizeof(b)) b[n++] = '0';
    while (n > 0 && *pos < max - 1) dst[(*pos)++] = b[--n];
    dst[*pos] = 0;
}

static void append_stamp(char *dst, int cap, uint64_t sec)
{
    int pos = 0;
    if (cap <= 0) return;
    int64_t days = (int64_t)(sec / 86400ULL);
    int sod = (int)(sec % 86400ULL);
    int y, m, d;
    civil_from_days(days, &y, &m, &d);
    append_pad_int(dst, &pos, cap, y, 4);
    append_str(dst, &pos, cap, "-");
    append_pad_int(dst, &pos, cap, m, 2);
    append_str(dst, &pos, cap, "-");
    append_pad_int(dst, &pos, cap, d, 2);
    append_str(dst, &pos, cap, " ");
    append_pad_int(dst, &pos, cap, sod / 3600, 2);
    append_str(dst, &pos, cap, ":");
    append_pad_int(dst, &pos, cap, (sod % 3600) / 60, 2);
    append_str(dst, &pos, cap, ":");
    append_pad_int(dst, &pos, cap, sod % 60, 2);
}

static void lock_log_clock(void)
{
    hepu_sys_clock_t c;
    if (!clock_snapshot(&c)) return;
    uint64_t lsec = clock_local_sec(&c);
    int64_t usec = (int64_t)lsec - (int64_t)c.utc_offset_min * 60;
    if (usec < 0) usec = 0;
    char ub[32], lb[32];
    append_stamp(ub, (int)sizeof(ub), (uint64_t)usec);
    append_stamp(lb, (int)sizeof(lb), lsec);
    int64_t ldays = (int64_t)(lsec / 86400ULL);
    int w = (int)((ldays + 4) % 7);
    if (w < 0) w += 7;
    const char *hint = (g_auth_status_ok && g_auth_status.configured) ?
                       "signin" : "enter-desktop";
    printf("[TZ] lock clock utc=%s local=%s wd=%d offset=%d hint=%s\n",
           ub, lb, w + 1, (int)c.utc_offset_min, hint);
}

static int clock_valid(void) { return g_now_sec >= 946684800ULL; }

static void clock_hhmm(char *out)
{
    if (!clock_valid()) {
        out[0] = '-'; out[1] = '-'; out[2] = ':'; out[3] = '-'; out[4] = '-'; out[5] = 0;
        return;
    }
    int sec = (int)(g_now_sec % 86400ULL);
    int hh = sec / 3600, mi = (sec % 3600) / 60;
    out[0] = (char)('0' + hh / 10); out[1] = (char)('0' + hh % 10);
    out[2] = ':';
    out[3] = (char)('0' + mi / 10); out[4] = (char)('0' + mi % 10);
    out[5] = 0;
}

static void clock_date(char *out, int cap)
{
    int pos = 0;
    if (!clock_valid()) {
        append_str(out, &pos, cap, "HEPUOS DESKTOP");
        return;
    }
    static const char *const wd[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday",
        "Thursday", "Friday", "Saturday"
    };
    static const char *const mo[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    int64_t days = (int64_t)(g_now_sec / 86400ULL);
    int y, m, d;
    civil_from_days(days, &y, &m, &d);
    int w = (int)((days + 4) % 7);
    if (w < 0) w += 7;
    if (hui_lang_is_zh()) {
        /* S3b-4: hpdesk 中文日期 "12月27日 星期日"，与旧桌面一致。 */
        static const char *const wd_zh[7] = {
            "日", "一", "二", "三", "四", "五", "六"
        };
        append_int(out, &pos, cap, m);
        append_str(out, &pos, cap, "月");
        append_int(out, &pos, cap, d);
        append_str(out, &pos, cap, "日 星期");
        append_str(out, &pos, cap, wd_zh[w]);
        return;
    }
    /* hpdesk hs_date_label 英文顺序: "December 19, Saturday" */
    append_str(out, &pos, cap, mo[(m - 1) % 12]);
    append_str(out, &pos, cap, " ");
    append_int(out, &pos, cap, d);
    append_str(out, &pos, cap, ", ");
    append_str(out, &pos, cap, wd[w]);
}

static int update_clock(void)
{
    uint64_t now = time();
    hepu_sys_clock_t c;
    if (clock_snapshot(&c)) now = clock_local_sec(&c);
    g_now_sec = now;
    int minute = clock_valid() ? (int)((now % 86400ULL) / 60ULL) : -1;
    if (minute != g_clock_minute) {
        g_clock_minute = minute;
        return 1;
    }
    return 0;
}

/* ---- icons: hpdesk 同源 64x64 状态位图 + 32x32 应用图标 ---- */
static uint32_t hp_accent(void)
{
    /* S3c-2a: 手动/AUTO 强调色模式下顶栏、侧栏与控制中心一起跟随 g_pal.accent；
     * 默认模式仍保持 hpdesk 0.69.3 浅暖/暖琥珀金（theme2 金色强调）。 */
    if (g_color_cfg.accent != HUI_COLOR_ACCENT_THEME) return g_pal.accent;
    return read_theme() == 2 ? 0x00C9A96Eu : g_pal.tile;
}

static void draw_text_fit(hui_surf_t *s, int x, int y, int maxw,
                          const char *text, int px, uint32_t color)
{
    char buf[160];
    copy_bounded(buf, sizeof(buf), text);
    int len = 0;
    while (buf[len]) len++;
    int cut = 0;
    while (len > 0 && hui_text_width(buf, px) > maxw) {
        buf[--len] = 0;
        cut = 1;
    }
    if (cut && len > 2) {
        buf[len - 1] = '.'; buf[len - 2] = '.';
    }
    if (len > 0) hui_draw_text_px(s, x, y, buf, px, color);
}

static void draw_text_right(hui_surf_t *s, int xright, int y, const char *text,
                            int px, uint32_t color)
{
    int tw = hui_text_width(text, px);
    int x = xright - tw;
    if (x < 0) x = 0;
    hui_draw_text_px(s, x, y, text, px, color);
}

/* 配置驱动缩放字号后面板可能比旧硬编码更窄：文字放不下时逐级缩字号直到 minpx，
 * 而不是直接截断关键状态（天气/控制中心砖块/设备行）。 */
static void draw_text_shrink(hui_surf_t *s, int x, int y, int maxw,
                             const char *text, int px, int minpx, uint32_t color)
{
    const char *t = hui_tr(text);
    if (px < minpx) px = minpx;
    while (px > minpx && hui_text_width_raw(t, px) > maxw) px--;
    if (px > 0) hui_draw_text_px_raw(s, x, y, t, px, color);
}

static void draw_text_right_shrink(hui_surf_t *s, int xright, int y, int maxw,
                                   const char *text, int px, int minpx, uint32_t color)
{
    const char *t = hui_tr(text);
    if (px < minpx) px = minpx;
    while (px > minpx && hui_text_width_raw(t, px) > maxw) px--;
    int tw = hui_text_width_raw(t, px);
    int x = xright - tw;
    if (x < xright - maxw) x = xright - maxw;
    if (x < 0) x = 0;
    if (px > 0) hui_draw_text_px_raw(s, x, y, t, px, color);
}

static void fmt_percent(char *out, int cap, const char *prefix, int v, const char *suffix)
{
    int pos = 0;
    if (prefix) append_str(out, &pos, cap, prefix);
    append_int(out, &pos, cap, v);
    if (suffix) append_str(out, &pos, cap, suffix);
}

static void draw_battery_glyph(hui_surf_t *s, int x, int y, int size,
                               uint32_t fg, uint32_t bg, int state)
{
    if (state == HEPU_BATTERY_ABSENT) return;
    hui_icon_bmp64(s, x, y, size, fg, bg, hs_bat64_outline);
    int ix = x + (HS_BAT64_INNER_X * size) / 64;
    int iy = y + (HS_BAT64_INNER_Y * size) / 64;
    int iw = (HS_BAT64_INNER_W * size) / 64;
    int ih = (HS_BAT64_INNER_H * size) / 64;
    if (iw < 2) iw = 2;
    if (ih < 2) ih = 2;
    if (state == HEPU_BATTERY_VALID) {
        int pct = g_sys_status.battery_percent;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        int fill = (iw * pct + 50) / 100;
        if (fill < 1 && pct > 0) fill = 1;
        if (fill > iw) fill = iw;
        uint32_t col = pct <= 20 ? g_pal.err : fg;
        if (g_sys_status.battery_charging) col = g_pal.ok;
        if (fill > 0) hui_fill_rect(s, ix, iy, fill, ih, col);
    } else {
        int dh = ih >= 4 ? 2 : 1;
        int dw = iw / 4;
        if (dw < 2) dw = 2;
        int gap = dw;
        int sx = ix + (iw - (2 * dw + gap)) / 2;
        if (sx < ix) sx = ix;
        int sy = iy + (ih - dh) / 2;
        hui_fill_rect(s, sx, sy, dw, dh, fg);
        hui_fill_rect(s, sx + dw + gap, sy, dw, dh, fg);
    }
}

static const char *network_state_text(void)
{
    if (!g_sys_status_ok) return "STATUS UNAVAILABLE";
    if (g_sys_status.net_devices <= 0) return "NO DRIVER";
    if (g_sys_status.net_link == 1) return "LINK UP";
    if (g_sys_status.net_link == 0) return "LINK DOWN";
    return "DRIVER READY";
}

static const char *battery_state_text(void)
{
    if (!g_sys_status_ok) return "UNKNOWN";
    switch (g_sys_status.battery_state) {
    case HEPU_BATTERY_VALID: return "OK";
    case HEPU_BATTERY_DECLARED: return "NO READING";
    case HEPU_BATTERY_ABSENT: return "NO BATTERY";
    default: return "UNKNOWN";
    }
}

static const char *power_state_long(void)
{
    if (!g_sys_status_ok) return "STATUS UNAVAILABLE";
    if (g_sys_status.battery_state == HEPU_BATTERY_VALID) {
        if (g_sys_status.battery_charging) return "BATTERY CHARGING";
        return "BATTERY DISCHARGING";
    }
    if (g_sys_status.battery_state == HEPU_BATTERY_ABSENT) {
        if (g_sys_status.ac_known && g_sys_status.ac_online) return "NO BATTERY  AC ONLINE";
        if (g_sys_status.ac_known && !g_sys_status.ac_online) return "NO BATTERY  ON BATTERY?";
        return "NO BATTERY  AC UNKNOWN";
    }
    if (g_sys_status.battery_state == HEPU_BATTERY_DECLARED)
        return "BATTERY DECLARED  NO READING";
    if (g_sys_status.battery_state == HEPU_BATTERY_UNKNOWN)
        return "ACPI BATTERY UNKNOWN";
    return "POWER UNKNOWN";
}

static void cc_tile_content(int idx, char *title, int tcap, char *val, int vcap,
                            char *hint, int hcap, int *interactive, int *on)
{
    *interactive = 0; *on = 0;
    char tmp[32];
    switch (idx) {
    case 0:
        copy_bounded(title, tcap, "THEME");
        copy_bounded(val, vcap, theme_name(read_theme()));
        copy_bounded(hint, hcap, "CLICK TO SWITCH");
        *interactive = 1;
        break;
    case 1:
        copy_bounded(title, tcap, "NETWORK");
        copy_bounded(val, vcap, network_state_text());
        if (!g_sys_status_ok) copy_bounded(hint, hcap, "UNAVAILABLE");
        else if (g_sys_status.net_devices > 0) copy_bounded(hint, hcap, "1 ADAPTER");
        else copy_bounded(hint, hcap, "NO ADAPTER");
        *on = (g_sys_status_ok && g_sys_status.net_devices > 0 && g_sys_status.net_link == 1);
        break;
    case 2:
        copy_bounded(title, tcap, "AUDIO");
        if (!g_sys_status_ok || !g_sys_status.audio_ready) {
            copy_bounded(val, vcap, "NO AC97");
            copy_bounded(hint, hcap, "UNAVAILABLE");
        } else if (g_sys_status.audio_muted) {
            copy_bounded(val, vcap, "MUTED");
            copy_bounded(hint, hcap, "CLICK TO UNMUTE");
            *interactive = 1;
        } else {
            fmt_percent(tmp, sizeof(tmp), "", g_sys_status.audio_volume, "% VOLUME");
            copy_bounded(val, vcap, tmp);
            copy_bounded(hint, hcap, "CLICK TO MUTE");
            *interactive = 1;
            *on = 1;
        }
        break;
    case 3:
        copy_bounded(title, tcap, "BRIGHTNESS");
        if (g_sys_status_ok && g_sys_status.brightness_supported)
            fmt_percent(val, vcap, "", g_sys_status.brightness, "%");
        else
            copy_bounded(val, vcap, "NO BACKLIGHT");
        copy_bounded(hint, hcap, "UNAVAILABLE");
        break;
    case 4:
        copy_bounded(title, tcap, "BATTERY");
        if (g_sys_status_ok && g_sys_status.battery_state == HEPU_BATTERY_VALID) {
            fmt_percent(val, vcap, "", g_sys_status.battery_percent,
                        g_sys_status.battery_charging ? "% CHG" : "%");
            copy_bounded(hint, hcap, g_sys_status.battery_charging ? "CHARGING" : "DISCHARGING");
            *on = 1;
        } else {
            copy_bounded(val, vcap, battery_state_text());
            copy_bounded(hint, hcap, "ACPI STATUS");
        }
        break;
    case 5:
        copy_bounded(title, tcap, "DO NOT DISTURB");
        copy_bounded(val, vcap, g_dnd ? "ON" : "OFF");
        copy_bounded(hint, hcap, g_dnd ? "TOASTS SUPPRESSED" : "CLICK TO SILENCE");
        *interactive = 1;
        *on = g_dnd;
        break;
    }
}

static void cc_draw_volume_slider(rect_t vt, int audio_ready, uint32_t accent)
{
    fill_round_rect(&g_surf, vt.x, vt.y, vt.w, vt.h, vt.h / 2, g_pal.btn);
    if (!audio_ready) return;
    int pct = g_sys_status.audio_volume;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int fw = vt.w * pct / 100;
    uint32_t fcol = g_sys_status.audio_muted ? g_pal.muted : accent;
    if (fw > 0) fill_round_rect(&g_surf, vt.x, vt.y, fw, vt.h, vt.h / 2, fcol);
    int tx = vt.x + fw;
    fill_circle(&g_surf, tx, vt.y + vt.h / 2, 8, g_pal.window);
    fill_circle(&g_surf, tx, vt.y + vt.h / 2, 6, fcol);
}

static void cc_draw_device_row(int x, int y, int w, int h, int idx, const char *label,
                               const char *value, const char *detail,
                               uint32_t value_col)
{
    rect_t r;
    cc_device_row_rect(x, y, w, h, idx, &r);
    int compact_row = (h < 368);
    fill_round_rect(&g_surf, r.x, r.y, r.w, r.h, 10, g_pal.btn);
    draw_round_outline(&g_surf, r.x, r.y, r.w, r.h, 10, g_pal.border);
    hui_draw_text_px(&g_surf, r.x + 12, r.y + (compact_row ? 5 : 7), label, 10, g_pal.muted);
    draw_text_shrink(&g_surf, r.x + 12, r.y + (compact_row ? 22 : 26), r.w - 24,
                     detail, 10, 8, g_pal.text);
    /* 值右对齐到行右侧；窄面板下若与左侧标签相撞则先缩字号，避免叠字。 */
    int lw = hui_text_width(label, 10);
    int vmax = r.w - 24 - lw - 8;
    if (vmax < 40) vmax = 40;
    draw_text_right_shrink(&g_surf, r.x + r.w - 12, r.y + (compact_row ? 5 : 7), vmax,
                           value, 10, 8, value_col);
}

static void draw_control_center(void)
{
    if (!g_cc_open) return;
    int x, y, w, h;
    cc_geometry(&x, &y, &w, &h);
    glass_card(9, x, y, w, h, ui_radius(), g_pal.window, g_pal.border, 1);
    uint32_t accent = hp_accent();
    int cxm = cc_content_x(x), cwm = cc_content_w(w);
    int fsmall = ui_font_small(), fnormal = ui_font_normal();
    int short_h = h < 370, mid_h = h < 460;
    if (g_cc_page < 0 || g_cc_page > 2) g_cc_page = 0;

    draw_text_fit(&g_surf, x + 16, y + 14, w - 120, hui_tr("CONTROL CENTER"), fnormal, g_pal.text);
    char pg[48]; int pp = 0;
    append_str(pg, &pp, sizeof(pg), "PAGE ");
    append_int(pg, &pp, sizeof(pg), g_cc_page + 1);
    append_str(pg, &pp, sizeof(pg), "/3  ");
    append_str(pg, &pp, sizeof(pg), g_cc_page_names[g_cc_page]);
    draw_text_right(&g_surf, x + w - 16, y + 17, pg, fsmall > 12 ? fsmall - 2 : 10, accent);
    hui_fill_rect(&g_surf, x + 16, y + 40, w - 32, 1, g_pal.border);

    /* 左侧三页导航 */
    fill_round_rect(&g_surf, x + 12, y + 52, 72, 156, 12, g_pal.btn);
    draw_round_outline(&g_surf, x + 12, y + 52, 72, 156, 12, g_pal.border);
    static const char *const short_names[3] = {"QUICK", "DEVICES", "AUDIO"};
    for (int i = 0; i < 3; i++) {
        rect_t tr; cc_page_tab_rect(x, y, i, &tr);
        int on = (g_cc_page == i);
        int hot = g_cursor_x >= tr.x && g_cursor_x < tr.x + tr.w &&
                  g_cursor_y >= tr.y && g_cursor_y < tr.y + tr.h;
        uint32_t fill = on ? accent : (hot ? g_pal.btnhot : g_pal.btn);
        if (on || hot) fill_round_rect(&g_surf, tr.x, tr.y, tr.w, tr.h, 9, fill);
        if (on) draw_round_outline(&g_surf, tr.x, tr.y, tr.w, tr.h, 9, accent);
        char num[4];
        num[0] = (char)('1' + i); num[1] = 0;
        uint32_t ncol = on ? hui_color_on_accent(accent) : g_pal.muted;
        uint32_t tcol = on ? hui_color_on_accent(accent) : g_pal.text;
        hui_draw_text_px(&g_surf, tr.x + 10, tr.y + 6, num, 9, ncol);
        draw_text_fit(&g_surf, tr.x + 8, tr.y + 21, tr.w - 12, short_names[i],
                      fsmall > 12 ? fsmall - 2 : 10, tcol);
    }

    int audio_ready = g_sys_status_ok && g_sys_status.audio_ready;

    if (g_cc_page == 0) {
        /* ---- PAGE 1: QUICK CONTROLS（主题/网络/音量/DND/电池/勿扰 6 砖） ---- */
        for (int i = 0; i < 6; i++) {
            rect_t r; cc_tile_rect(x, y, w, i, &r);
            char title[24], val[28], hint[28];
            int interactive = 0, on = 0;
            cc_tile_content(i, title, sizeof(title), val, sizeof(val),
                            hint, sizeof(hint), &interactive, &on);
            int hot = interactive && g_cursor_x >= r.x && g_cursor_x < r.x + r.w &&
                      g_cursor_y >= r.y && g_cursor_y < r.y + r.h;
            uint32_t fill = hot ? g_pal.btnhot : g_pal.btn;
            uint32_t border = (on || hot) ? accent : g_pal.border;
            fill_round_rect(&g_surf, r.x, r.y, r.w, r.h, 10, fill);
            draw_round_outline(&g_surf, r.x, r.y, r.w, r.h, 10, border);
            draw_text_shrink(&g_surf, r.x + 11, r.y + 6, r.w - 22, title, 10, 8, g_pal.muted);
            uint32_t vcol = (interactive || on) ? g_pal.text : g_pal.muted;
            draw_text_shrink(&g_surf, r.x + 11, r.y + 21, r.w - 22, val,
                             fnormal > 16 ? 13 : fnormal, 8, vcol);
            uint32_t hcol = interactive ? accent : g_pal.muted;
            draw_text_shrink(&g_surf, r.x + 11, r.y + 39, r.w - 22, hint, 9, 7, hcol);
            if (on) fill_circle(&g_surf, r.x + r.w - 13, r.y + 12, 3, accent);
        }
        if (!short_h)
            hui_fill_rect(&g_surf, cxm, y + 242, cwm, 1, g_pal.border);

        hui_draw_text_px(&g_surf, cxm, y + (short_h ? 236 : 254), "VOLUME", 11, g_pal.muted);
        char vbuf[32];
        if (audio_ready) {
            if (g_sys_status.audio_muted)
                fmt_percent(vbuf, sizeof(vbuf), "", g_sys_status.audio_volume, "%  MUTED");
            else
                fmt_percent(vbuf, sizeof(vbuf), "", g_sys_status.audio_volume, "%");
        } else copy_bounded(vbuf, sizeof(vbuf), "NO AC97 DEVICE");
        draw_text_right(&g_surf, x + w - 16, y + (short_h ? 236 : 254), vbuf, 11,
                        audio_ready ? g_pal.text : g_pal.muted);
        rect_t vt; cc_volume_track(x, y, w, h, &vt);
        cc_draw_volume_slider(vt, audio_ready, accent);

        if (!short_h) {
            hui_draw_text_px(&g_surf, cxm, y + 304, "BRIGHTNESS", 11, g_pal.muted);
            draw_text_right_shrink(&g_surf, x + w - 16, y + 304, cwm - 92,
                                   "NO BACKLIGHT DRIVER", 10, 8, g_pal.muted);
            fill_round_rect(&g_surf, cxm, y + 324, cwm, 10, 5, g_pal.btn);
        }
        if (!mid_h) {
            hui_fill_rect(&g_surf, cxm, y + 350, cwm, 1, g_pal.border);
            hui_draw_text_px(&g_surf, cxm, y + 364, "3 PAGES: QUICK CONTROLS / DEVICES / AUDIO.", 10, g_pal.text);
            hui_draw_text_px(&g_surf, cxm, y + 382, "CLICK THE LEFT RAIL TO SWITCH PAGES.", 9, g_pal.muted);
            hui_draw_text_px(&g_surf, cxm, y + 398, "LIVE VOLUME, DND AND THEME ARE INTERACTIVE.", 9, g_pal.muted);
        }
    } else if (g_cc_page == 1) {
        /* ---- PAGE 2: DEVICES（真实状态汇总，只读 + 打开设置/任务管理） ---- */
        char val[64], detail[96];
        if (!g_sys_status_ok) {
            cc_draw_device_row(x, y, w, h, 0, "NETWORK", "UNAVAILABLE", "SYS_SYSTEM_STATUS UNAVAILABLE", g_pal.muted);
        } else if (g_sys_status.net_devices <= 0) {
            cc_draw_device_row(x, y, w, h, 0, "NETWORK", "NO ADAPTER", "NO NETWORK ADAPTER REPORTED", g_pal.muted);
        } else {
            int dp = 0;
            append_str(detail, &dp, sizeof(detail), network_state_text());
            append_str(detail, &dp, sizeof(detail), "  -  ");
            append_int(detail, &dp, sizeof(detail), g_sys_status.net_devices);
            append_str(detail, &dp, sizeof(detail), " ADAPTER");
            cc_draw_device_row(x, y, w, h, 0, "NETWORK", network_state_text(), detail,
                               g_sys_status.net_link == 1 ? accent : g_pal.text);
        }
        if (!g_sys_status_ok) {
            cc_draw_device_row(x, y, w, h, 1, "AUDIO", "UNAVAILABLE", "SYS_SYSTEM_STATUS UNAVAILABLE", g_pal.muted);
        } else if (!g_sys_status.audio_ready) {
            cc_draw_device_row(x, y, w, h, 1, "AUDIO", "NO AC97 DEVICE", "NO AUDIO OUTPUT DEVICE DETECTED", g_pal.muted);
        } else {
            int dp = 0;
            detail[0] = 0;
            append_str(detail, &dp, sizeof(detail), g_sys_status.audio_muted ? "MUTED - " : "OUTPUT READY - VOL ");
            append_int(detail, &dp, sizeof(detail), g_sys_status.audio_volume);
            append_str(detail, &dp, sizeof(detail), "%");
            cc_draw_device_row(x, y, w, h, 1, "AUDIO", "AC97 READY", detail, accent);
        }
        if (!g_sys_status_ok) {
            cc_draw_device_row(x, y, w, h, 2, "POWER", "UNAVAILABLE", "SYS_SYSTEM_STATUS UNAVAILABLE", g_pal.muted);
        } else {
            int bp = 0;
            detail[0] = 0;
            if (g_sys_status.battery_state == HEPU_BATTERY_VALID) {
                append_str(detail, &bp, sizeof(detail), "BATTERY ");
                append_int(detail, &bp, sizeof(detail), g_sys_status.battery_percent);
                append_str(detail, &bp, sizeof(detail), "% - ");
                append_str(detail, &bp, sizeof(detail), g_sys_status.ac_present ? "AC PRESENT" : "BATTERY ONLY");
            } else {
                append_str(detail, &bp, sizeof(detail), g_sys_status.ac_present ? "AC ADAPTER PRESENT" : "NO BATTERY / AC ADAPTER");
                append_str(detail, &bp, sizeof(detail), " - ");
                append_str(detail, &bp, sizeof(detail), battery_state_text());
            }
            cc_draw_device_row(x, y, w, h, 2, "POWER", power_state_long(), detail, g_pal.text);
        }
        int dpx = 0;
        detail[0] = 0;
        append_int(detail, &dpx, sizeof(detail), (int)g_fw);
        append_str(detail, &dpx, sizeof(detail), " X ");
        append_int(detail, &dpx, sizeof(detail), (int)g_fh);
        append_str(detail, &dpx, sizeof(detail), " LOGICAL - UI ");
        append_int(detail, &dpx, sizeof(detail), g_ui_scale_pct);
        append_str(detail, &dpx, sizeof(detail), "%");
        val[0] = 0;
        int vp = 0;
        append_int(val, &vp, sizeof(val), (int)g_pw);
        append_str(val, &vp, sizeof(val), " X ");
        append_int(val, &vp, sizeof(val), (int)g_ph);
        cc_draw_device_row(x, y, w, h, 3, "DISPLAY", val, detail, g_pal.text);

        for (int k = 0; k < 2; k++) {
            rect_t br; cc_device_btn_rect(x, y, w, h, k, &br);
            int hot = g_cursor_x >= br.x && g_cursor_x < br.x + br.w &&
                      g_cursor_y >= br.y && g_cursor_y < br.y + br.h;
            fill_round_rect(&g_surf, br.x, br.y, br.w, br.h, 9, hot ? g_pal.btnhot : g_pal.btn);
            draw_round_outline(&g_surf, br.x, br.y, br.w, br.h, 9, hot ? accent : g_pal.border);
            draw_text_fit(&g_surf, br.x + 6, br.y + 12, br.w - 12,
                          k == 0 ? "OPEN SETTINGS" : "TASK MANAGER", 10, g_pal.text);
        }
        if (!mid_h) {
            hui_draw_text_px(&g_surf, cxm, y + 360, "LIVE FROM SYS_SYSTEM_STATUS + DISPLAY STATE.", 9, g_pal.muted);
            hui_draw_text_px(&g_surf, cxm, y + 376, "READ-ONLY SUMMARY - NO FAKE DEVICES LISTED.", 9, g_pal.muted);
        }
    } else {
        /* ---- PAGE 3: AUDIO（大音量条 + 静音 + 真实 AC97 状态卡） ---- */
        char vbuf[32];
        if (audio_ready) {
            if (g_sys_status.audio_muted)
                fmt_percent(vbuf, sizeof(vbuf), "", g_sys_status.audio_volume, "%  MUTED");
            else
                fmt_percent(vbuf, sizeof(vbuf), "", g_sys_status.audio_volume, "%");
        } else copy_bounded(vbuf, sizeof(vbuf), "NO AC97 DEVICE");
        hui_draw_text_px(&g_surf, cxm, y + 58, "OUTPUT VOLUME", 11, g_pal.muted);
        draw_text_right(&g_surf, x + w - 16, y + 80, vbuf, 20,
                        audio_ready ? g_pal.text : g_pal.muted);
        rect_t st; cc_audio_slider_rect(x, y, w, &st);
        cc_draw_volume_slider(st, audio_ready, accent);

        rect_t mb; cc_audio_mute_rect(x, y, &mb);
        int mhot = g_cursor_x >= mb.x && g_cursor_x < mb.x + mb.w &&
                   g_cursor_y >= mb.y && g_cursor_y < mb.y + mb.h;
        int muted = audio_ready && g_sys_status.audio_muted;
        uint32_t mfill = !audio_ready ? g_pal.btn : (muted ? accent : (mhot ? g_pal.btnhot : g_pal.btn));
        fill_round_rect(&g_surf, mb.x, mb.y, mb.w, mb.h, 9, mfill);
        draw_round_outline(&g_surf, mb.x, mb.y, mb.w, mb.h, 9,
                           (mhot || muted) ? accent : g_pal.border);
        uint32_t mtcol = !audio_ready ? g_pal.muted
                        : (muted ? hui_color_on_accent(accent) : g_pal.text);
        hui_draw_text_center_px(&g_surf, mb.x, mb.y + 12, mb.w,
                                muted ? "UNMUTE" : "MUTE", 11, mtcol);

        rect_t card; cc_audio_card_rect(x, y, w, h, &card);
        fill_round_rect(&g_surf, card.x, card.y, card.w, card.h, 12, g_pal.btn);
        draw_round_outline(&g_surf, card.x, card.y, card.w, card.h, 12, g_pal.border);
        if (h < 388) {
            int tx = card.x + 12, tw = card.w - 24;
            draw_text_shrink(&g_surf, tx, card.y + 8, tw, "OUTPUT DEVICE", 9, 8, g_pal.muted);
            if (audio_ready) {
                draw_text_shrink(&g_surf, tx, card.y + 21, tw, "AC97 AUDIO", 12, 10, g_pal.text);
                char line[64]; int lp = 0;
                append_str(line, &lp, sizeof(line), g_sys_status.audio_muted ? "STATE MUTED - VOLUME " : "STATE READY - VOLUME ");
                append_int(line, &lp, sizeof(line), g_sys_status.audio_volume);
                append_str(line, &lp, sizeof(line), "%");
                draw_text_shrink(&g_surf, tx, card.y + 39, tw, line, 9, 7,
                                 g_sys_status.audio_muted ? g_pal.muted : g_pal.text);
            } else {
                draw_text_shrink(&g_surf, tx, card.y + 21, tw, "NO AUDIO OUTPUT", 12, 10, g_pal.text);
                draw_text_shrink(&g_surf, tx, card.y + 39, tw,
                                 g_sys_status_ok ? "NO AC97 - VOLUME/MUTE DISABLED" : "STATUS BACKEND UNAVAILABLE",
                                 9, 7, g_pal.muted);
            }
            goto cc_footer;
        }
        hui_draw_text_px(&g_surf, card.x + 14, card.y + 14, "OUTPUT DEVICE", 10, g_pal.muted);
        if (audio_ready) {
            hui_draw_text_px(&g_surf, card.x + 14, card.y + 34, "AC97 AUDIO", 14, g_pal.text);
            hui_draw_text_px(&g_surf, card.x + 14, card.y + 66,
                             g_sys_status.audio_muted ? "STATE  MUTED" : "STATE  READY", 11,
                             g_sys_status.audio_muted ? g_pal.muted : accent);
            char line[64]; int lp = 0;
            append_str(line, &lp, sizeof(line), "VOLUME  ");
            append_int(line, &lp, sizeof(line), g_sys_status.audio_volume);
            append_str(line, &lp, sizeof(line), "%");
            hui_draw_text_px(&g_surf, card.x + 14, card.y + 88, line, 11, g_pal.text);
            if (card.h >= 120) {
                hui_draw_text_px(&g_surf, card.x + 14, card.y + 118,
                                 "CONTROL PATH: SYS_SYSTEM_STATUS", 9, g_pal.muted);
                hui_draw_text_px(&g_surf, card.x + 14, card.y + 134,
                                 "DRAG SLIDER OR CLICK MUTE.", 9, g_pal.muted);
            }
        } else {
            draw_text_shrink(&g_surf, card.x + 14, card.y + 34, card.w - 28,
                             "NO AUDIO OUTPUT", 14, 11, g_pal.text);
            draw_text_shrink(&g_surf, card.x + 14, card.y + 66, card.w - 28,
                             g_sys_status_ok ? "SYS_SYSTEM_STATUS REPORTS NO AC97." : "STATUS BACKEND UNAVAILABLE.",
                             10, 8, g_pal.muted);
            draw_text_shrink(&g_surf, card.x + 14, card.y + 88, card.w - 28,
                             "VOLUME AND MUTE ARE DISABLED.", 10, 8, g_pal.muted);
        }
    }

cc_footer:
    /* Footer buttons（三页共用） */
    rect_t pb, nb;
    cc_button_rect(x, y, w, h, 0, &pb);
    cc_button_rect(x, y, w, h, 1, &nb);
    int hpb = g_cursor_x >= pb.x && g_cursor_x < pb.x + pb.w &&
              g_cursor_y >= pb.y && g_cursor_y < pb.y + pb.h;
    int hnb = g_cursor_x >= nb.x && g_cursor_x < nb.x + nb.w &&
              g_cursor_y >= nb.y && g_cursor_y < nb.y + nb.h;
    fill_round_rect(&g_surf, pb.x, pb.y, pb.w, pb.h, 9, hpb ? g_pal.btnhot : g_pal.btn);
    draw_round_outline(&g_surf, pb.x, pb.y, pb.w, pb.h, 9, hpb ? accent : g_pal.border);
    int fbf = fsmall;
    hui_draw_text_center_px(&g_surf, pb.x, pb.y + (pb.h - fbf) / 2, pb.w, hui_tr("POWER..."), fbf, g_pal.text);
    fill_round_rect(&g_surf, nb.x, nb.y, nb.w, nb.h, 9, hnb ? g_pal.btnhot : g_pal.btn);
    draw_round_outline(&g_surf, nb.x, nb.y, nb.w, nb.h, 9, hnb ? accent : g_pal.border);
    char nlabel[40]; int nl = 0;
    append_str(nlabel, &nl, sizeof(nlabel), "NOTIFICATIONS (");
    append_int(nlabel, &nl, sizeof(nlabel), g_notif_count);
    append_str(nlabel, &nl, sizeof(nlabel), ")");
    draw_text_fit(&g_surf, nb.x + 6, nb.y + (nb.h - fbf) / 2, nb.w - 12, nlabel, fbf, g_pal.text);
}

static void power_menu_item_rect(int x, int y, int idx, rect_t *out)
{
    out->x = x + 8; out->y = y + 36 + idx * 38; out->w = POWER_MENU_W - 16; out->h = 34;
}

static void draw_power_menu(void)
{
    if (!g_power_menu_open) return;
    int x, y, w, h; power_menu_geometry(&x, &y, &w, &h);
    draw_card(x, y, w, h, 14, g_pal.window, g_pal.border, 1);
    hui_draw_text_px(&g_surf, x + 14, y + 12, "POWER", 10, g_pal.muted);
    hui_fill_rect(&g_surf, x + 14, y + 30, w - 28, 1, g_pal.border);
    static const char *const labels[4] = {"LOCK SCREEN", "EXIT DESKTOP", "REBOOT", "SHUT DOWN"};
    static const char *const hints[4] = {"HOLD SNAPSHOT AND SIGN IN", "RETURN TO TEXT SHELL", "RESTART HEPUOS", "POWER OFF MACHINE"};
    uint32_t accent = hp_accent();
    for (int i = 0; i < 4; i++) {
        rect_t r; power_menu_item_rect(x, y, i, &r);
        int hot = g_cursor_x >= r.x && g_cursor_x < r.x + r.w &&
                  g_cursor_y >= r.y && g_cursor_y < r.y + r.h;
        int danger = (i == 3);
        uint32_t fill = hot ? (danger ? g_pal.err : g_pal.btnhot) : g_pal.btn;
        fill_round_rect(&g_surf, r.x, r.y, r.w, r.h, 8, fill);
        uint32_t tcol = hot ? (danger ? 0x00FFFFFFu : g_pal.text)
                            : (danger ? g_pal.err : g_pal.text);
        uint32_t hcol = hot ? (danger ? 0x00FFFFFFu : g_pal.muted) : g_pal.muted;
        hui_draw_text_px(&g_surf, r.x + 12, r.y + 5, labels[i], 11, tcol);
        hui_draw_text_px(&g_surf, r.x + 12, r.y + 20, hints[i], 8, hcol);
        if (hot && !danger) fill_round_rect(&g_surf, r.x + r.w - 6, r.y + 8, 3, r.h - 16, 1, accent);
    }
}

static void notif_timestamp(uint64_t sec, char out[8])
{
    if (sec < 946684800ULL) { out[0]='-';out[1]='-';out[2]=':';out[3]='-';out[4]='-';out[5]=0; return; }
    int s = (int)(sec % 86400ULL);
    int hh = s / 3600, mm = (s % 3600) / 60;
    out[0] = (char)('0' + hh / 10); out[1] = (char)('0' + hh % 10);
    out[2] = ':';
    out[3] = (char)('0' + mm / 10); out[4] = (char)('0' + mm % 10);
    out[5] = 0;
}

static void notif_center_geom_extras(int x, int y, int w, int h,
                                     int *list_y, int *item_h, int *rows,
                                     int *footer_y)
{
    (void)x; (void)w;
    *list_y = y + 52;
    *item_h = 64;
    *footer_y = y + h - 48;
    int avail = *footer_y - 10 - *list_y;
    *rows = avail / (*item_h + 6);
    if (*rows < 1) *rows = 1;
    if (*rows > 8) *rows = 8;
}

static void notif_item_close_rect(int ix, int iy, int iw, rect_t *out)
{
    out->x = ix + iw - 28; out->y = iy + 8; out->w = 20; out->h = 20;
}

static void notif_footer_rects(int x, int y, int w, int h,
                               rect_t *prev, rect_t *next,
                               rect_t *clear, rect_t *closeb)
{
    int by = y + h - 44, bh = 32;
    prev->x = x + 12; prev->y = by; prev->w = 28; prev->h = bh;
    next->x = x + 44; next->y = by; next->w = 28; next->h = bh;
    closeb->w = 76; closeb->h = bh; closeb->x = x + w - 12 - closeb->w; closeb->y = by;
    clear->w = 96; clear->h = bh; clear->x = closeb->x - 8 - clear->w; clear->y = by;
}

static void draw_notif_center(void)
{
    if (!g_notif_center_open) return;
    int x, y, w, h; notif_center_geometry(&x, &y, &w, &h);
    draw_card(x, y, w, h, 18, g_pal.window, g_pal.border, 1);
    uint32_t accent = hp_accent();

    hui_draw_text_px(&g_surf, x + 14, y + 14, "NOTIFICATIONS", 14, g_pal.text);
    char cnt[24]; int cp = 0;
    append_int(cnt, &cp, sizeof(cnt), g_notif_count);
    append_str(cnt, &cp, sizeof(cnt), " ITEMS");
    draw_text_right(&g_surf, x + w - 44, y + 17, cnt, 10, g_pal.muted);
    rect_t hx; hx.x = x + w - 36; hx.y = y + 10; hx.w = 24; hx.h = 24;
    int hhx = g_cursor_x >= hx.x && g_cursor_x < hx.x + hx.w &&
              g_cursor_y >= hx.y && g_cursor_y < hx.y + hx.h;
    if (hhx) fill_round_rect(&g_surf, hx.x, hx.y, hx.w, hx.h, 7, g_pal.err);
    hui_draw_text_center_px(&g_surf, hx.x, hx.y + 5, hx.w, "X", 11,
                            hhx ? 0x00FFFFFFu : g_pal.text);
    hui_fill_rect(&g_surf, x + 14, y + 40, w - 28, 1, g_pal.border);

    int list_y, item_h, rows, footer_y;
    notif_center_geom_extras(x, y, w, h, &list_y, &item_h, &rows, &footer_y);
    if (g_notif_count == 0) {
        hui_draw_text_center_px(&g_surf, x, y + 170, w, "NO NOTIFICATIONS", 14, g_pal.muted);
        hui_draw_text_center_px(&g_surf, x, y + 194, w, "SYSTEM ALERTS APPEAR HERE", 10, g_pal.muted);
    } else {
        int max_scroll = g_notif_count - rows;
        if (max_scroll < 0) max_scroll = 0;
        if (g_notif_scroll > max_scroll) g_notif_scroll = max_scroll;
        if (g_notif_scroll < 0) g_notif_scroll = 0;
        for (int k = 0; k < rows; k++) {
            int idx = g_notif_count - 1 - (g_notif_scroll + k);
            if (idx < 0) break;
            desk_notif_t *n = &g_notifs[idx];
            int ix = x + 12, iy = list_y + k * (item_h + 6), iw = w - 24;
            fill_round_rect(&g_surf, ix, iy, iw, item_h, 10, g_pal.btn);
            draw_round_outline(&g_surf, ix, iy, iw, item_h, 10, g_pal.border);
            fill_round_rect(&g_surf, ix + 1, iy + 8, 4, item_h - 16, 2,
                            n->urgency ? g_pal.err : accent);
            draw_text_fit(&g_surf, ix + 14, iy + 7, iw - 84, n->title, 12, g_pal.text);
            char ts[8]; notif_timestamp(n->born_sec, ts);
            draw_text_right(&g_surf, ix + iw - 34, iy + 9, ts, 9, g_pal.muted);
            draw_text_fit(&g_surf, ix + 14, iy + 27, iw - 26, n->body, 10, g_pal.muted);
            draw_text_fit(&g_surf, ix + 14, iy + 45, iw - 26,
                          n->urgency ? "WARNING" : "SYSTEM", 8, g_pal.muted);
            rect_t cr; notif_item_close_rect(ix, iy, iw, &cr);
            int hcr = g_cursor_x >= cr.x && g_cursor_x < cr.x + cr.w &&
                      g_cursor_y >= cr.y && g_cursor_y < cr.y + cr.h;
            if (hcr) fill_round_rect(&g_surf, cr.x, cr.y, cr.w, cr.h, 6, g_pal.err);
            hui_draw_text_center_px(&g_surf, cr.x, cr.y + 4, cr.w, "X", 10,
                                    hcr ? 0x00FFFFFFu : g_pal.muted);
        }
    }

    rect_t prev, next, clear, closeb;
    notif_footer_rects(x, y, w, h, &prev, &next, &clear, &closeb);
    int max_scroll2 = g_notif_count - rows; if (max_scroll2 < 0) max_scroll2 = 0;
    int can_prev = g_notif_scroll > 0, can_next = g_notif_scroll < max_scroll2;
    int hp = g_cursor_x >= prev.x && g_cursor_x < prev.x + prev.w &&
             g_cursor_y >= prev.y && g_cursor_y < prev.y + prev.h;
    int hn = g_cursor_x >= next.x && g_cursor_x < next.x + next.w &&
             g_cursor_y >= next.y && g_cursor_y < next.y + next.h;
    fill_round_rect(&g_surf, prev.x, prev.y, prev.w, prev.h, 8, (hp && can_prev) ? g_pal.btnhot : g_pal.btn);
    fill_round_rect(&g_surf, next.x, next.y, next.w, next.h, 8, (hn && can_next) ? g_pal.btnhot : g_pal.btn);
    hui_draw_text_center_px(&g_surf, prev.x, prev.y + 8, prev.w, "<", 14, can_prev ? g_pal.text : g_pal.muted);
    hui_draw_text_center_px(&g_surf, next.x, next.y + 8, next.w, ">", 14, can_next ? g_pal.text : g_pal.muted);
    char page[40]; int pp = 0;
    if (g_notif_count == 0) append_str(page, &pp, sizeof(page), "EMPTY");
    else {
        int first = g_notif_scroll + 1;
        int last = g_notif_scroll + rows;
        if (last > g_notif_count) last = g_notif_count;
        append_int(page, &pp, sizeof(page), first);
        append_str(page, &pp, sizeof(page), "-");
        append_int(page, &pp, sizeof(page), last);
        append_str(page, &pp, sizeof(page), " / ");
        append_int(page, &pp, sizeof(page), g_notif_count);
    }
    hui_draw_text_px(&g_surf, x + 80, y + h - 34, page, 9, g_pal.muted);

    int hc = g_cursor_x >= clear.x && g_cursor_x < clear.x + clear.w &&
             g_cursor_y >= clear.y && g_cursor_y < clear.y + clear.h;
    int hcl = g_cursor_x >= closeb.x && g_cursor_x < closeb.x + closeb.w &&
              g_cursor_y >= closeb.y && g_cursor_y < closeb.y + closeb.h;
    fill_round_rect(&g_surf, clear.x, clear.y, clear.w, clear.h, 8,
                    g_notif_count == 0 ? g_pal.btn : (hc ? g_pal.err : g_pal.btn));
    draw_round_outline(&g_surf, clear.x, clear.y, clear.w, clear.h, 8,
                       g_notif_count == 0 ? g_pal.border : g_pal.err);
    hui_draw_text_center_px(&g_surf, clear.x, clear.y + 9, clear.w, "CLEAR ALL", 10,
                            g_notif_count == 0 ? g_pal.muted : (hc ? 0x00FFFFFFu : g_pal.err));
    fill_round_rect(&g_surf, closeb.x, closeb.y, closeb.w, closeb.h, 8,
                    hcl ? g_pal.btnhot : g_pal.btn);
    draw_round_outline(&g_surf, closeb.x, closeb.y, closeb.w, closeb.h, 8,
                       hcl ? accent : g_pal.border);
    hui_draw_text_center_px(&g_surf, closeb.x, closeb.y + 9, closeb.w, "CLOSE", 10, g_pal.text);
}

static void draw_battery_panel(void)
{
    if (!g_battery_panel_open || !g_sys_status_ok ||
        g_sys_status.battery_state == HEPU_BATTERY_ABSENT) return;
    int x, y, w, h; battery_panel_geometry(&x, &y, &w, &h);
    draw_card(x, y, w, h, 14, g_pal.window, g_pal.border, 1);
    uint32_t accent = hp_accent();
    hui_draw_text_px(&g_surf, x + 14, y + 12, "BATTERY", 10, g_pal.muted);
    draw_text_right(&g_surf, x + w - 14, y + 12, battery_state_text(), 9,
                    g_sys_status.battery_state == HEPU_BATTERY_VALID ? g_pal.ok : g_pal.muted);
    if (g_sys_status.battery_state == HEPU_BATTERY_VALID) {
        char big[16]; fmt_percent(big, sizeof(big), "", g_sys_status.battery_percent, "%");
        hui_draw_text_px(&g_surf, x + 14, y + 30, big, 24,
                         g_sys_status.battery_percent <= 20 ? g_pal.err : g_pal.text);
        hui_draw_text_px(&g_surf, x + 96, y + 38,
                         g_sys_status.battery_charging ? "CHARGING" : "DISCHARGING", 10, accent);
        char line[64]; int p = 0;
        if (g_sys_status.ac_online == 1) append_str(line, &p, sizeof(line), "AC ONLINE");
        else if (g_sys_status.ac_online == 0) append_str(line, &p, sizeof(line), "ON BATTERY");
        else append_str(line, &p, sizeof(line), "AC UNKNOWN");
        if (g_sys_status.battery_health >= 0) {
            append_str(line, &p, sizeof(line), "  HEALTH ");
            append_int(line, &p, sizeof(line), g_sys_status.battery_health);
            append_str(line, &p, sizeof(line), "%");
        }
        hui_draw_text_px(&g_surf, x + 14, y + 70, line, 10, g_pal.muted);
        int mins = g_sys_status.battery_charging ? g_sys_status.battery_minutes_full
                                                  : g_sys_status.battery_minutes;
        if (mins >= 0) {
            char tl[32]; int q = 0;
            append_str(tl, &q, sizeof(tl), g_sys_status.battery_charging ? "TO FULL  " : "REMAINING  ");
            if (mins >= 60) { append_int(tl, &q, sizeof(tl), mins / 60); append_str(tl, &q, sizeof(tl), "H "); }
            append_int(tl, &q, sizeof(tl), mins % 60);
            append_str(tl, &q, sizeof(tl), "M");
            hui_draw_text_px(&g_surf, x + 14, y + 88, tl, 10, g_pal.text);
        } else {
            hui_draw_text_px(&g_surf, x + 14, y + 88, "REMAINING --", 10, g_pal.muted);
        }
    } else {
        hui_draw_text_px(&g_surf, x + 14, y + 36, "NO CREDIBLE READING", 15, g_pal.text);
        hui_draw_text_px(&g_surf, x + 14, y + 60, "ACPI DECLARED A BATTERY", 10, g_pal.muted);
        hui_draw_text_px(&g_surf, x + 14, y + 76, "BUT _BIF/_BST DID NOT RETURN", 9, g_pal.muted);
        hui_draw_text_px(&g_surf, x + 14, y + 90, "A TRUSTED CAPACITY.", 9, g_pal.muted);
    }
    rect_t sb; sb.x = x + w - 14 - 110; sb.y = y + h - 12 - 28; sb.w = 110; sb.h = 28;
    int hov = g_cursor_x >= sb.x && g_cursor_x < sb.x + sb.w &&
              g_cursor_y >= sb.y && g_cursor_y < sb.y + sb.h;
    fill_round_rect(&g_surf, sb.x, sb.y, sb.w, sb.h, 8, hov ? g_pal.btnhot : g_pal.btn);
    draw_round_outline(&g_surf, sb.x, sb.y, sb.w, sb.h, 8, hov ? accent : g_pal.border);
    hui_draw_text_center_px(&g_surf, sb.x, sb.y + 7, sb.w, "SETTINGS", 10, g_pal.text);
}

static void toast_close_rect(int x, int y, int w, int h, rect_t *out)
{
    (void)h;
    out->x = x + w - 30; out->y = y + 8; out->w = 18; out->h = 18;
}

static void draw_toasts(void)
{
    /* 锁屏背景冻结的是“干净桌面”：通知 toast 不该被拍进锁屏快照。 */
    if (g_locked || g_cc_open || g_power_menu_open || g_notif_center_open || g_battery_panel_open) return;
    int ids[4];
    int n = notif_active_toasts(ids, 4);
    if (n <= 0) return;
    uint32_t accent = hp_accent();
    for (int k = 0; k < n; k++) {
        desk_notif_t *notif = &g_notifs[ids[k]];
        int x, y, w, h; toast_geometry(k, &x, &y, &w, &h);
        if (y < 0 || y + h > (int)g_fh) continue;
        draw_card(x, y, w, h, 12, g_pal.window, g_pal.border, 1);
        uint32_t stripe = notif->urgency ? g_pal.err : accent;
        fill_round_rect(&g_surf, x + 1, y + 8, 4, h - 16, 2, stripe);
        draw_text_fit(&g_surf, x + 14, y + 9, w - 50, notif->title, 12, g_pal.text);
        draw_text_fit(&g_surf, x + 14, y + 29, w - 26, notif->body, 10, g_pal.muted);
        rect_t cr; toast_close_rect(x, y, w, h, &cr);
        int hcr = g_cursor_x >= cr.x && g_cursor_x < cr.x + cr.w &&
                  g_cursor_y >= cr.y && g_cursor_y < cr.y + cr.h;
        if (hcr) fill_round_rect(&g_surf, cr.x, cr.y, cr.w, cr.h, 5, g_pal.err);
        hui_draw_text_center_px(&g_surf, cr.x, cr.y + 3, cr.w, "X", 10,
                                hcr ? 0x00FFFFFFu : g_pal.muted);
        int remain = notif->toast_until - g_loop_ticks;
        if (remain < 0) remain = 0;
        if (remain > NOTIF_TTL_TICKS) remain = NOTIF_TTL_TICKS;
        int bw = (w - 12) * remain / NOTIF_TTL_TICKS;
        if (bw > 0) fill_round_rect(&g_surf, x + 6, y + h - 4, bw, 2, 1, accent);
    }
}

static int pt_in_rect(int x, int y, rect_t r)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void power_menu_exec(int item)
{
    if (item == 0) {
        close_all_popovers();
        lock_enter();
        g_redraw = 1;
        return;
    }
    if (item == 1) {
        close_all_popovers();
        printf("[DESK-SHELL] power action=exit-desktop\n");
        g_quit = 1;
        return;
    }
    close_all_popovers();
    if (item == 2) {
        printf("[DESK-SHELL] power action=reboot\n");
        int64_t r = syscall1(SYS_POWER_ACTION, HEPU_POWER_ACTION_REBOOT);
        if (r < 0) {
            printf("[DESK-SHELL] power reboot FAIL rc=%d\n", (int)r);
            notif_push("Power", "Reboot request was refused", 1);
        }
        return;
    }
    if (item == 3) {
        printf("[DESK-SHELL] power action=shutdown\n");
        int64_t r = syscall1(SYS_POWER_ACTION, HEPU_POWER_ACTION_SHUTDOWN);
        if (r < 0) {
            printf("[DESK-SHELL] power shutdown FAIL rc=%d\n", (int)r);
            notif_push("Power", "Firmware refused shutdown", 1);
        }
    }
}

/* P2-3: 系统托盘 = 当前 g_wins 窗口表推导出的“挂着的软件”视图。
 * 不另造假后台进程：每个窗口即一个运行软件，面板列出标题、工作区、PID 与状态，
 * 点击行恢复最小化/隐藏、切到所在工作区并抬升聚焦。 */
static int tray_collect_ids(int *out, int cap)
{
    int n = 0;
    for (int i = g_nwin - 1; i >= 0 && n < cap; i--) {
        if (g_wins[i].used && g_wins[i].win_id > 0)
            out[n++] = g_wins[i].win_id;
    }
    return n;
}

static void tray_panel_geometry(int *ox, int *oy, int *ow, int *oh)
{
    *ox = 0; *oy = 0; *ow = 0; *oh = 0;
    int px, py, pw, ph;
    tray_pill_geometry(&px, &py, &pw, &ph);
    if (pw <= 0) return;
    int fw = (int)g_fw, fh = (int)g_fh;
    int ww = fw < 600 ? fw - 20 : 360;
    if (ww > 380) ww = 380;
    if (ww < 180) ww = 180;
    int ids[MAX_WINS];
    int n = tray_collect_ids(ids, MAX_WINS);
    int maxrows = (fh - 16 - (topbar_inset() + 6 + 48) - 14) / 42;
    if (maxrows < 1) maxrows = 1;
    if (maxrows > 12) maxrows = 12;
    int show = n < 1 ? 1 : (n < maxrows ? n : maxrows);
    int hh = 48 + show * 42 + 14;
    int xx = px + pw - ww;
    if (xx < 10) xx = 10;
    if (xx + ww > fw - 10) xx = fw - 10 - ww;
    if (xx < 10) xx = 10;
    int yy = topbar_inset() + 6;
    if (yy + hh > fh - 8) hh = fh - 8 - yy;
    *ox = xx; *oy = yy; *ow = ww; *oh = hh;
}

static int tray_visible_rows(int y, int h)
{
    (void)y;
    int rows = (h - 48 - 14) / 42;
    if (rows < 1) rows = 1;
    return rows;
}

static void tray_scroll_clamp(void)
{
    int x, y, w, h;
    tray_panel_geometry(&x, &y, &w, &h);
    if (w <= 0) { g_tray_scroll = 0; return; }
    int ids[MAX_WINS];
    int n = tray_collect_ids(ids, MAX_WINS);
    int vis = tray_visible_rows(y, h);
    int maxs = n - vis;
    if (maxs < 0) maxs = 0;
    if (g_tray_scroll < 0) g_tray_scroll = 0;
    if (g_tray_scroll > maxs) g_tray_scroll = maxs;
}

static void tray_row_rect(int x, int y, int w, int k, rect_t *out)
{
    out->x = x + 10;
    out->y = y + 48 + k * 42;
    out->w = w - 20;
    out->h = 36;
}

static uint32_t tray_chip_color(int i, uint32_t accent)
{
    if (i % 3 == 0) return accent;
    if (i % 3 == 1) return g_pal.ok;
    return g_pal.err;
}

static char tray_initial(const char *title)
{
    for (int i = 0; title && title[i]; i++) {
        char c = title[i];
        if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    }
    return '?';
}

static const char *tray_win_state(const shell_win_t *w)
{
    if (w->ws != g_ws) return "OTHER WORKSPACE";
    if (w->fullscreen) return "FULLSCREEN";
    if (w->minimized) return "MINIMIZED";
    if (w->sd_hidden) return "DESKTOP HIDDEN";
    if (w->layout_hidden) return "TAB HIDDEN";
    if (g_focus_id[g_ws] == w->win_id && !win_hidden(w)) return "ACTIVE";
    return "BACKGROUND";
}

static void tray_focus_win(int wid)
{
    int idx = find_win_by_id(wid);
    if (idx < 0) { g_tray_open = 0; g_redraw = 1; return; }
    int ws = g_wins[idx].ws;
    char title[48];
    copy_bounded(title, sizeof(title), g_wins[idx].title);
    if (ws < 0 || ws >= NUM_WS) ws = g_ws;
    if (ws != g_ws) switch_workspace(ws);
    idx = find_win_by_id(wid);
    if (idx >= 0) {
        g_wins[idx].minimized = 0;
        g_wins[idx].sd_hidden = 0;
        g_focus_id[ws] = wid;
        raise_win(idx);
        if (g_ws_layout[ws] != LAYOUT_FLOATING) layout_apply_ws(ws);
    }
    g_tray_open = 0;
    g_tray_scroll = 0;
    g_redraw = 1;
    printf("[DESK-SHELL] tray focus win=%d title=%s ws=%d layout=%s\n",
           wid, title, ws, layout_mode_name(g_ws_layout[ws]));
}

static void draw_tray_pill(void)
{
    int x, y, w, h;
    tray_pill_geometry(&x, &y, &w, &h);
    if (w <= 0) return;
    int fw = (int)g_fw;
    int dense = topbar_compact_dense(fw);
    uint32_t accent = hp_accent();
    int hot = g_cursor_x >= x && g_cursor_x < x + w &&
              g_cursor_y >= y && g_cursor_y < y + h;
    glass_panel(8, x, y, w, h, 12, g_pal.topbar, 218,
                (g_tray_open || hot) ? accent : g_pal.sideborder, 0);
    int ids[MAX_WINS];
    int n = tray_collect_ids(ids, MAX_WINS);
    if (dense || w < 78) {
        /* 512 逻辑密集模式：2x2 小方块图标 + 数字 */
        int gx = x + 8, gy = y + 6;
        for (int k = 0; k < 4; k++) {
            int cx = gx + (k % 2) * 6, cy = gy + (k / 2) * 6;
            uint32_t col = k < n ? tray_chip_color(k, accent) : g_pal.sideborder;
            fill_round_rect(&g_surf, cx, cy, 4, 4, 1, col);
        }
        char cnt[8]; int cp = 0;
        append_int(cnt, &cp, sizeof(cnt), n);
        hui_draw_text_px(&g_surf, x + 26, y + 6, cnt, 10,
                         n > 0 ? g_pal.topfg : g_pal.muted);
        return;
    }
    /* 宽模式：最多 3 个应用首字母 chip + 其余数量 */
    int show = n > 3 ? 3 : n;
    if (show == 0) {
        hui_draw_text_px(&g_surf, x + 10, y + 6, "TRAY 0", 10, g_pal.muted);
        return;
    }
    int cx = x + 8;
    for (int k = 0; k < show; k++) {
        int wi = find_win_by_id(ids[k]);
        char ch = wi >= 0 ? tray_initial(g_wins[wi].title) : '?';
        char txt[2]; txt[0] = ch; txt[1] = 0;
        uint32_t col = tray_chip_color(k, accent);
        fill_round_rect(&g_surf, cx, y + 4, 16, 16, 5, col);
        uint32_t tc = (k % 3 == 0) ? hui_color_on_accent(accent) : 0x00FFFFFFu;
        hui_draw_text_center_px(&g_surf, cx, y + 7, 16, txt, 9, tc);
        cx += 18;
    }
    char rest[16]; int rp = 0;
    if (n > show) {
        append_str(rest, &rp, sizeof(rest), "+");
        append_int(rest, &rp, sizeof(rest), n - show);
    } else {
        rest[0] = 0;
    }
    if (rest[0]) {
        hui_draw_text_px(&g_surf, cx + 2, y + 6, rest, 10, g_pal.topfg);
    } else if (x + w - 26 > cx) {
        hui_draw_text_px(&g_surf, x + w - 27, y + 6, "APPS", 8, g_pal.muted);
    }
}

static void draw_tray_panel(void)
{
    if (!g_tray_open) return;
    int x, y, w, h;
    tray_panel_geometry(&x, &y, &w, &h);
    if (w <= 0 || h <= 0) return;
    glass_card(10, x, y, w, h, 16, g_pal.window, g_pal.border, 1);
    uint32_t accent = hp_accent();
    int ids[MAX_WINS];
    int n = tray_collect_ids(ids, MAX_WINS);
    int vis = tray_visible_rows(y, h);
    tray_scroll_clamp();

    hui_draw_text_px(&g_surf, x + 14, y + 12, "SYSTEM TRAY", 12, g_pal.text);
    char cnt[32]; int cp = 0;
    append_int(cnt, &cp, sizeof(cnt), n);
    append_str(cnt, &cp, sizeof(cnt), n == 1 ? " RUNNING APP" : " RUNNING APPS");
    draw_text_right(&g_surf, x + w - 14, y + 14, cnt, 10, accent);
    hui_fill_rect(&g_surf, x + 12, y + 36, w - 24, 1, g_pal.border);
    if (n == 0) {
        hui_draw_text_px(&g_surf, x + 14, y + 60, "NO RUNNING APPLICATIONS", 10, g_pal.muted);
        hui_draw_text_px(&g_surf, x + 14, y + 78, "LAUNCH AN APP TO SEE IT HERE.", 9, g_pal.muted);
        return;
    }
    int last = g_tray_scroll + vis;
    if (last > n) last = n;
    for (int k = g_tray_scroll; k < last; k++) {
        int wi = find_win_by_id(ids[k]);
        if (wi < 0) continue;
        shell_win_t *win = &g_wins[wi];
        rect_t r; tray_row_rect(x, y, w, k - g_tray_scroll, &r);
        int hot = g_cursor_x >= r.x && g_cursor_x < r.x + r.w &&
                  g_cursor_y >= r.y && g_cursor_y < r.y + r.h;
        fill_round_rect(&g_surf, r.x, r.y, r.w, r.h, 9,
                        hot ? g_pal.btnhot : g_pal.btn);
        draw_round_outline(&g_surf, r.x, r.y, r.w, r.h, 9,
                           hot ? accent : g_pal.border);
        uint32_t col = tray_chip_color(k, accent);
        fill_round_rect(&g_surf, r.x + 8, r.y + 7, 22, 22, 6, col);
        char ch[2]; ch[0] = tray_initial(win->title); ch[1] = 0;
        uint32_t tc = (k % 3 == 0) ? hui_color_on_accent(accent) : 0x00FFFFFFu;
        hui_draw_text_center_px(&g_surf, r.x + 8, r.y + 12, 22, ch, 11, tc);
        draw_text_fit(&g_surf, r.x + 38, r.y + 5, r.w - 50, win->title, 11, g_pal.text);
        char sub[64]; int sp = 0;
        append_str(sub, &sp, sizeof(sub), "WS ");
        append_int(sub, &sp, sizeof(sub), win->ws + 1);
        append_str(sub, &sp, sizeof(sub), "  PID ");
        append_int(sub, &sp, sizeof(sub), win->app_pid);
        append_str(sub, &sp, sizeof(sub), "  ");
        append_str(sub, &sp, sizeof(sub), tray_win_state(win));
        draw_text_fit(&g_surf, r.x + 38, r.y + 20, r.w - 50, sub, 9,
                      g_tray_open && hot ? accent : g_pal.muted);
    }
    if (n > vis) {
        char foot[64]; int fp = 0;
        append_int(foot, &fp, sizeof(foot), g_tray_scroll + 1);
        append_str(foot, &fp, sizeof(foot), "-");
        append_int(foot, &fp, sizeof(foot), last);
        append_str(foot, &fp, sizeof(foot), " OF ");
        append_int(foot, &fp, sizeof(foot), n);
        append_str(foot, &fp, sizeof(foot), "  WHEEL / UP DOWN");
        hui_draw_text_px(&g_surf, x + 14, y + h - 14, foot, 8, g_pal.muted);
    }
}

static int topbar_handle_down(int x, int y)
{
    topbar_icon_t ic = topbar_icon_at(x, y);
    if (ic == TB_ICON_NONE) return 0;
    if (ic == TB_ICON_POWER) {
        int was = g_power_menu_open;
        close_all_popovers();
        g_power_menu_open = was ? 0 : 1;
        printf("[DESK-SHELL] topbar click=power menu=%d\n", g_power_menu_open);
    } else if (ic == TB_ICON_GEAR || ic == TB_ICON_WIFI) {
        if (!g_panel_cc) {
            printf("[DESK-SHELL] topbar click=%s control_center=disabled\n",
                   ic == TB_ICON_GEAR ? "gear" : "wifi");
            g_redraw = 1;
            return 1;
        }
        int was = g_cc_open;
        close_all_popovers();
        g_cc_open = was ? 0 : 1;
        if (g_cc_open) { g_cc_page = 0; g_cc_vol_drag = 0; }
        printf("[DESK-SHELL] topbar click=%s control_center=%d page=%d\n",
               ic == TB_ICON_GEAR ? "gear" : "wifi", g_cc_open, g_cc_page);
    } else if (ic == TB_ICON_SPEAKER) {
        if (g_sys_status_ok && g_sys_status.audio_ready) {
            printf("[DESK-SHELL] topbar click=speaker mute-toggle\n");
            control_center_toggle_mute();
        } else if (g_panel_cc) {
            close_all_popovers();
            g_cc_open = 1;
            g_cc_page = 0;
            printf("[DESK-SHELL] topbar click=speaker control_center=1 reason=no-ac97\n");
        } else {
            printf("[DESK-SHELL] topbar click=speaker control_center=disabled\n");
        }
    } else if (ic == TB_ICON_TRAY) {
        int was = g_tray_open;
        close_all_popovers();
        if (!was) {
            g_tray_open = 1;
            g_tray_scroll = 0;
            int ids[MAX_WINS];
            int n = tray_collect_ids(ids, MAX_WINS);
            printf("[DESK-SHELL] topbar click=tray open=1 running=%d\n", n);
        } else {
            printf("[DESK-SHELL] topbar click=tray open=0\n");
        }
    } else if (ic == TB_ICON_BATTERY) {
        int was = g_battery_panel_open;
        close_all_popovers();
        if (!was) g_battery_panel_open = 1;
        printf("[DESK-SHELL] topbar click=battery panel=%d\n", g_battery_panel_open);
    } else if (ic == TB_ICON_CLOCK) {
        /* P3: 点击灵动岛 = 打开 hpdesk 风格展开态（不再直接打开通知中心）。
         * 通知中心仍走控制中心 Notifications 按钮与桌面 toast。 */
        int was = g_island_expanded;
        close_all_popovers();
        island_set_expanded(!was, "topbar-clock");
        printf("[DESK-SHELL] topbar click=clock island=%d target=%d\n",
               g_island_expanded, g_island_target);
    }
    g_redraw = 1;
    return 1;
}

static int overlays_handle_key(int code)
{
    int island_on = g_island_expanded || g_island_target || g_island_t > 0;
    if (!(g_cc_open || g_power_menu_open || g_notif_center_open ||
          g_battery_panel_open || g_tray_open || island_on))
        return 0;
    if (code == 27) {
        close_all_popovers();
        if (island_on) island_set_expanded(0, "esc");
        printf("[DESK-SHELL] overlay close key=ESC\n");
        g_redraw = 1;
        return 1;
    }
    if (g_tray_open && (code == 0x90 || code == 0x91 || code == 0x48 || code == 0x50)) {
        int up = (code == 0x90 || code == 0x48);
        g_tray_scroll += up ? -1 : 1;
        tray_scroll_clamp();
        printf("[DESK-SHELL] tray key scroll=%d\n", g_tray_scroll);
        g_redraw = 1;
        return 1;
    }
    if (g_cc_open && g_cc_page != 1 &&
        (code == 0x90 || code == 0x91 || code == 0x48 || code == 0x50)) {
        int up = (code == 0x90 || code == 0x48);
        int cur = (g_sys_status_ok && g_sys_status.audio_ready) ? g_sys_status.audio_volume : -1;
        if (cur >= 0) {
            int nv = cur + (up ? 5 : -5);
            if (nv < 0) nv = 0;
            if (nv > 100) nv = 100;
            if (nv != cur || g_sys_status.audio_muted) {
                system_status_control(HEPU_STATUS_CMD_SET_VOLUME, nv);
                printf("[DESK-SHELL] cc key volume=%d\n", nv);
            }
        }
        g_redraw = 1;
        return 1;
    }
    if (g_notif_center_open &&
        (code == 0x90 || code == 0x91 || code == 0x48 || code == 0x50)) {
        int x, y, w, h, ly, ih, rows, fy;
        notif_center_geometry(&x, &y, &w, &h);
        notif_center_geom_extras(x, y, w, h, &ly, &ih, &rows, &fy);
        int maxs = g_notif_count - rows; if (maxs < 0) maxs = 0;
        int up = (code == 0x90 || code == 0x48);
        if (up && g_notif_scroll > 0) g_notif_scroll--;
        if (!up && g_notif_scroll < maxs) g_notif_scroll++;
        printf("[DESK-SHELL] notif center key scroll=%d\n", g_notif_scroll);
        g_redraw = 1;
    }
    return 1; /* 面板打开时独占键盘，避免误发给下面窗口 */
}

static int toast_handle_down(int x, int y)
{
    int ids[4];
    int n = notif_active_toasts(ids, 4);
    for (int k = 0; k < n; k++) {
        int tx, ty, tw, th; toast_geometry(k, &tx, &ty, &tw, &th);
        if (ty < 0 || ty + th > (int)g_fh) continue;
        rect_t cr; toast_close_rect(tx, ty, tw, th, &cr);
        if (pt_in_rect(x, y, cr)) {
            printf("[DESK-SHELL] toast close id=%d\n", g_notifs[ids[k]].id);
            notif_dismiss(g_notifs[ids[k]].id);
            return 1;
        }
        rect_t tr = { tx, ty, tw, th };
        if (pt_in_rect(x, y, tr)) {
            close_all_popovers();
            g_notif_center_open = 1;
            g_notif_scroll = 0;
            printf("[DESK-SHELL] notif center open=1 source=toast\n");
            g_redraw = 1;
            return 1;
        }
    }
    return 0;
}

static int overlays_handle_mouse(int x, int y, int lbtn, int down, int up, int right_down, int wheel)
{
    /* P3 灵动岛展开态：点岛收起，点外部/右键先收起并吞掉这次点击（弹层模态），
     * 避免穿透到下方窗口或顶栏其它图标。收起动画进行中不拦截输入。 */
    if (g_island_expanded) {
        if (down) {
            int ix, iy, iw, ih;
            island_geometry(&ix, &iy, &iw, &ih);
            int inside = pt_in_rect(x, y, (rect_t){ ix, iy, iw, ih });
            island_set_expanded(0, inside ? "island-click" : "outside-click");
            g_redraw = 1;
        } else if (right_down) {
            island_set_expanded(0, "outside-right");
            g_redraw = 1;
        } else if (up) {
            g_redraw = 1;
        }
        return 1;
    }
    if (g_power_menu_open) {
        if (down) {
            int mx, my, mw, mh; power_menu_geometry(&mx, &my, &mw, &mh);
            int hit = -1;
            for (int i = 0; i < 4; i++) {
                rect_t r; power_menu_item_rect(mx, my, i, &r);
                if (pt_in_rect(x, y, r)) { hit = i; break; }
            }
            if (hit >= 0) power_menu_exec(hit);
            else {
                g_power_menu_open = 0;
                printf("[DESK-SHELL] power menu outside-close\n");
            }
            g_redraw = 1;
        } else if (right_down) {
            g_power_menu_open = 0;
            g_redraw = 1;
        } else if (up) {
            g_redraw = 1;
        }
        return 1;
    }
    if (g_battery_panel_open) {
        if (down) {
            int bx, by, bw, bh; battery_panel_geometry(&bx, &by, &bw, &bh);
            rect_t sb = { bx + bw - 14 - 110, by + bh - 12 - 28, 110, 28 };
            if (pt_in_rect(x, y, sb)) {
                close_all_popovers();
                printf("[DESK-SHELL] battery panel settings\n");
                launch_app("/bin/settings_gui.elf");
            } else {
                g_battery_panel_open = 0;
                printf("[DESK-SHELL] battery panel outside-close\n");
            }
            g_redraw = 1;
        } else if (right_down) {
            g_battery_panel_open = 0; g_redraw = 1;
        } else if (up) g_redraw = 1;
        return 1;
    }
    if (g_notif_center_open) {
        int cx, cy, cw, ch; notif_center_geometry(&cx, &cy, &cw, &ch);
        int ly, ih, rows, fy;
        notif_center_geom_extras(cx, cy, cw, ch, &ly, &ih, &rows, &fy);
        if (down) {
            if (!pt_in_rect(x, y, (rect_t){ cx, cy, cw, ch })) {
                g_notif_center_open = 0;
                printf("[DESK-SHELL] notif center outside-close\n");
                g_redraw = 1;
                return 1;
            }
            rect_t hx = { cx + cw - 36, cy + 10, 24, 24 };
            if (pt_in_rect(x, y, hx)) {
                g_notif_center_open = 0;
                printf("[DESK-SHELL] notif center close-button\n");
                g_redraw = 1;
                return 1;
            }
            rect_t prev, next, clear, closeb;
            notif_footer_rects(cx, cy, cw, ch, &prev, &next, &clear, &closeb);
            int maxs = g_notif_count - rows; if (maxs < 0) maxs = 0;
            if (pt_in_rect(x, y, prev)) {
                if (g_notif_scroll > 0) g_notif_scroll--;
                if (g_notif_scroll > maxs) g_notif_scroll = maxs;
                printf("[DESK-SHELL] notif center page scroll=%d\n", g_notif_scroll);
                g_redraw = 1; return 1;
            }
            if (pt_in_rect(x, y, next)) {
                if (g_notif_scroll < maxs) g_notif_scroll++;
                printf("[DESK-SHELL] notif center page scroll=%d\n", g_notif_scroll);
                g_redraw = 1; return 1;
            }
            if (pt_in_rect(x, y, clear)) {
                if (g_notif_count > 0) notif_clear_all();
                g_redraw = 1; return 1;
            }
            if (pt_in_rect(x, y, closeb)) {
                g_notif_center_open = 0;
                printf("[DESK-SHELL] notif center close-button\n");
                g_redraw = 1; return 1;
            }
            for (int k = 0; k < rows; k++) {
                int idx = g_notif_count - 1 - (g_notif_scroll + k);
                if (idx < 0) break;
                int ix = cx + 12, iy = ly + k * (ih + 6), iw = cw - 24;
                rect_t cr; notif_item_close_rect(ix, iy, iw, &cr);
                if (pt_in_rect(x, y, cr)) {
                    printf("[DESK-SHELL] notif center dismiss-click id=%d\n", g_notifs[idx].id);
                    notif_dismiss(g_notifs[idx].id);
                    g_redraw = 1; return 1;
                }
            }
            g_redraw = 1;
            return 1;
        }
        if (right_down) {
            g_notif_center_open = 0;
            g_redraw = 1;
            return 1;
        }
        if (up) g_redraw = 1;
        return 1;
    }
    if (g_tray_open) {
        int tx, ty, tw, th;
        tray_panel_geometry(&tx, &ty, &tw, &th);
        if (tw <= 0) { g_tray_open = 0; g_redraw = 1; return 1; }
        if (wheel != 0) {
            tray_scroll_clamp();
            g_tray_scroll += wheel > 0 ? -1 : 1;
            tray_scroll_clamp();
            printf("[DESK-SHELL] tray wheel delta=%d scroll=%d\n", wheel, g_tray_scroll);
            g_redraw = 1;
            return 1;
        }
        if (right_down) {
            g_tray_open = 0;
            g_tray_scroll = 0;
            printf("[DESK-SHELL] tray outside-close\n");
            g_redraw = 1;
            return 1;
        }
        if (down) {
            if (!pt_in_rect(x, y, (rect_t){ tx, ty, tw, th })) {
                g_tray_open = 0;
                g_tray_scroll = 0;
                printf("[DESK-SHELL] tray outside-close\n");
                g_redraw = 1;
                return 1;
            }
            int ids[MAX_WINS];
            int n = tray_collect_ids(ids, MAX_WINS);
            int vis = tray_visible_rows(ty, th);
            for (int k = 0; k < vis; k++) {
                int ii = g_tray_scroll + k;
                if (ii >= n) break;
                rect_t r; tray_row_rect(tx, ty, tw, k, &r);
                if (pt_in_rect(x, y, r)) {
                    tray_focus_win(ids[ii]);
                    return 1;
                }
            }
            g_redraw = 1;
            return 1;
        }
        if (up) g_redraw = 1;
        return 1;
    }
    if (g_cc_open) {
        int cx, cy, cw, ch; cc_geometry(&cx, &cy, &cw, &ch);
        int audio_ready = g_sys_status_ok && g_sys_status.audio_ready;
        if (wheel != 0 && g_cc_page != 1) {
            if (audio_ready) {
                int cur = g_sys_status.audio_volume;
                int nv = cur + (wheel > 0 ? 5 : -5);
                if (nv < 0) nv = 0;
                if (nv > 100) nv = 100;
                if (nv != cur || g_sys_status.audio_muted) {
                    system_status_control(HEPU_STATUS_CMD_SET_VOLUME, nv);
                    printf("[DESK-SHELL] cc wheel volume=%d\n", nv);
                }
            }
            g_redraw = 1;
            return 1;
        }
        if (right_down) {
            close_all_popovers();
            printf("[DESK-SHELL] control center outside-close\n");
            g_redraw = 1;
            return 1;
        }
        if (down) {
            if (!pt_in_rect(x, y, (rect_t){ cx, cy, cw, ch })) {
                close_all_popovers();
                printf("[DESK-SHELL] control center outside-close\n");
                g_redraw = 1;
                return 1;
            }
            /* 左侧三页导航优先 */
            for (int i = 0; i < 3; i++) {
                rect_t tr; cc_page_tab_rect(cx, cy, i, &tr);
                if (pt_in_rect(x, y, tr)) {
                    if (g_cc_page != i) {
                        g_cc_page = i;
                        g_cc_vol_drag = 0;
                    }
                    printf("[DESK-SHELL] cc page=%d name=%s\n", g_cc_page, g_cc_page_names[g_cc_page]);
                    g_redraw = 1;
                    return 1;
                }
            }
            if (g_cc_page == 0) {
                for (int i = 0; i < 6; i++) {
                    rect_t r; cc_tile_rect(cx, cy, cw, i, &r);
                    if (!pt_in_rect(x, y, r)) continue;
                    if (i == 0) control_center_cycle_theme();
                    else if (i == 2) control_center_toggle_mute();
                    else if (i == 5) {
                        dnd_set(!g_dnd);
                        notif_push("Notifications", g_dnd ? "Do not disturb ON - toasts silenced" : "Do not disturb OFF", 0);
                    } else {
                        printf("[DESK-SHELL] cc tile=%d status-only\n", i);
                    }
                    g_redraw = 1;
                    return 1;
                }
                rect_t vt; cc_volume_track(cx, cy, cw, ch, &vt);
                rect_t vhit = { vt.x - 8, vt.y - 12, vt.w + 16, vt.h + 24 };
                if (pt_in_rect(x, y, vhit)) {
                    if (!audio_ready) {
                        printf("[DESK-SHELL] cc volume unavailable\n");
                    } else {
                        g_cc_vol_drag = 1;
                        int pct = (x - vt.x) * 100 / vt.w;
                        if (pct < 0) pct = 0;
                        if (pct > 100) pct = 100;
                        if (!g_sys_status_ok || pct != g_sys_status.audio_volume || g_sys_status.audio_muted) {
                            system_status_control(HEPU_STATUS_CMD_SET_VOLUME, pct);
                            printf("[DESK-SHELL] cc volume=%d\n", pct);
                        }
                    }
                    g_redraw = 1;
                    return 1;
                }
            } else if (g_cc_page == 1) {
                for (int k = 0; k < 2; k++) {
                    rect_t br; cc_device_btn_rect(cx, cy, cw, ch, k, &br);
                    if (!pt_in_rect(x, y, br)) continue;
                    close_all_popovers();
                    const char *path = k == 0 ? "/bin/settings_gui.elf" : "/bin/tasks_gui.elf";
                    printf("[DESK-SHELL] cc devices action=%s\n", k == 0 ? "settings" : "tasks");
                    launch_app(path);
                    g_redraw = 1;
                    return 1;
                }
            } else if (g_cc_page == 2) {
                rect_t mb; cc_audio_mute_rect(cx, cy, &mb);
                if (pt_in_rect(x, y, mb)) {
                    if (!audio_ready) printf("[DESK-SHELL] cc audio mute unavailable\n");
                    else {
                        control_center_toggle_mute();
                        printf("[DESK-SHELL] cc audio mute=%d\n", g_sys_status.audio_muted ? 0 : 1);
                    }
                    g_redraw = 1;
                    return 1;
                }
                rect_t st; cc_audio_slider_rect(cx, cy, cw, &st);
                rect_t vhit = { st.x - 8, st.y - 12, st.w + 16, st.h + 24 };
                if (pt_in_rect(x, y, vhit)) {
                    if (!audio_ready) {
                        printf("[DESK-SHELL] cc audio volume unavailable\n");
                    } else {
                        g_cc_vol_drag = 1;
                        int pct = (x - st.x) * 100 / st.w;
                        if (pct < 0) pct = 0;
                        if (pct > 100) pct = 100;
                        if (!g_sys_status_ok || pct != g_sys_status.audio_volume || g_sys_status.audio_muted) {
                            system_status_control(HEPU_STATUS_CMD_SET_VOLUME, pct);
                            printf("[DESK-SHELL] cc audio volume=%d\n", pct);
                        }
                    }
                    g_redraw = 1;
                    return 1;
                }
            }
            rect_t pb, nb;
            cc_button_rect(cx, cy, cw, ch, 0, &pb);
            cc_button_rect(cx, cy, cw, ch, 1, &nb);
            if (pt_in_rect(x, y, pb)) {
                close_all_popovers();
                g_power_menu_open = 1;
                printf("[DESK-SHELL] cc button=power menu=1\n");
                g_redraw = 1; return 1;
            }
            if (pt_in_rect(x, y, nb)) {
                close_all_popovers();
                g_notif_center_open = 1;
                g_notif_scroll = 0;
                printf("[DESK-SHELL] cc button=notifications center=1\n");
                g_redraw = 1; return 1;
            }
            g_redraw = 1;
            return 1;
        }
        if (g_cc_vol_drag && lbtn && g_cc_page != 1) {
            rect_t vt; cc_active_volume_track(cx, cy, cw, ch, &vt);
            if (!audio_ready || vt.w <= 0) {
                g_cc_vol_drag = 0;
            } else {
                int pct = (x - vt.x) * 100 / vt.w;
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                if (!g_sys_status_ok || pct != g_sys_status.audio_volume || g_sys_status.audio_muted) {
                    system_status_control(HEPU_STATUS_CMD_SET_VOLUME, pct);
                    printf("[DESK-SHELL] cc volume=%d\n", pct);
                }
                g_redraw = 1;
                return 1;
            }
        }
        if (up) {
            if (g_cc_vol_drag) printf("[DESK-SHELL] cc volume drag-end=%d\n", g_sys_status.audio_volume);
            g_cc_vol_drag = 0;
            g_redraw = 1;
            return 1;
        }
        return 1;
    }
    if (down) {
        if (toast_handle_down(x, y)) return 1;
    }
    return 0;
}

static void draw_status_icon_layer(hui_surf_t *s, const topbar_geom_t *g,
                                   int origin_x, int origin_y,
                                   int sx, uint32_t fg, uint32_t bg,
                                   uint32_t hotbg, int hot, int active,
                                   const uint64_t *bits)
{
    int lx = sx - origin_x;
    int ly = g->icon_y - origin_y;
    int sz = g->icon_size;
    uint32_t ic = active ? hp_accent() : fg;
    uint32_t ibg = (hot || active) ? hotbg : bg;
    if (hot || active)
        fill_circle(s, lx + sz / 2, ly + sz / 2, 12, hotbg);
    hui_icon_bmp64(s, lx, ly, sz, ic, ibg, bits);
}

/* P3 中央时钟岛 / 展开态灵动岛的统一绘制（顶栏 compact/full 共用）。
 * 收起：原顶栏时钟槽样式（右上有通知数圆点）；展开：hpdesk 同源
 * 大号时间 + 日期 + 实时天气 + CPU/MEM/WiFi 状态条，岛内上下居中。 */
static void draw_clock_island(void)
{
    if (!g_panel_island) return;
    int mode = read_topbar_mode();
    char tb[8];
    clock_hhmm(tb);
    int ix, iy, iw, ih;
    island_geometry(&ix, &iy, &iw, &ih);
    if (iw <= 4 || ih <= 4) return;
    uint32_t accent = hp_accent();
    int hot = g_cursor_x >= ix && g_cursor_x < ix + iw &&
              g_cursor_y >= iy && g_cursor_y < iy + ih;
    int active = g_island_expanded || g_island_target || g_island_t > 0;
    int rad = mode == 1 ? 16 : 15;
    glass_panel(1, ix, iy, iw, ih, rad, g_pal.topbar, mode == 1 ? 214 : 216,
                (active || hot) ? accent : g_pal.sideborder, 0);
    hui_surf_t isl;
    layer_surface(&isl, g_island_layer_px, iw, ih);
    if (g_island_t < 50) {
        /* 收起/展开前半程：居中时间，保留通知数提示点（hpdesk g_island_t<50）。 */
        int ifs = ui_clamp(g_ui_cfg.island_font_size, 10, 30);
        hui_draw_text_center_px(&isl, 0, (ih - ifs) / 2, iw, tb, ifs, g_pal.topfg);
        if (g_notif_count > 0)
            fill_circle(&isl, iw - (mode == 1 ? 11 : 9), ih > 24 ? 7 : 4, 3, accent);
    } else {
        /* 展开态：时间 28 / 日期+天气 14 / 状态 12，块高 66，岛内垂直居中。 */
        int f_time = 28, f_date = 14, f_stat = 12;
        int gap1 = 6, gap2 = 6;
        int blk = f_time + gap1 + f_date + gap2 + f_stat;
        int pad_y = 12;
        int top = (ih - blk) / 2;
        if (top < pad_y) top = pad_y;
        if (top + blk > ih - pad_y) top = ih - pad_y - blk;
        if (top < 4) top = 4;
        int cy = top;
        hui_draw_text_px(&isl, 20, cy, tb, f_time, g_pal.topfg);
        cy += f_time + gap1;
        char dlab[64];
        clock_date(dlab, (int)sizeof(dlab));
        int avail = iw - 40;
        if (avail < 40) avail = 40;
        int date_w = avail * 55 / 100;
        if (date_w < 60) date_w = 60;
        draw_text_fit(&isl, 20, cy, date_w, dlab, f_date, g_pal.muted);
        char wtext[96];
        if (g_weather.valid) {
            weather_make_main(wtext, (int)sizeof(wtext));
        } else if (!weather_online()) {
            copy_bounded(wtext, sizeof(wtext), "No network");
        } else {
            copy_bounded(wtext, sizeof(wtext), "Weather N/A");
        }
        int wmax = avail - date_w - 10;
        if (wmax < 50) wmax = 50;
        draw_text_right_shrink(&isl, iw - 20, cy, wmax, wtext, f_date, 10, g_pal.muted);
        cy += f_date + gap2;
        char sbuf[96];
        int sp = 0;
        append_str(sbuf, &sp, (int)sizeof(sbuf), "CPU ");
        if (g_island_cpu_valid) append_int(sbuf, &sp, (int)sizeof(sbuf), g_island_cpu_pct);
        else append_str(sbuf, &sp, (int)sizeof(sbuf), "-");
        append_str(sbuf, &sp, (int)sizeof(sbuf), "%  MEM ");
        if (g_island_mem_valid) append_int(sbuf, &sp, (int)sizeof(sbuf), g_island_mem_pct);
        else append_str(sbuf, &sp, (int)sizeof(sbuf), "-");
        append_str(sbuf, &sp, (int)sizeof(sbuf), "%  ");
        const char *wifi = "WiFi N/A";
        if (g_sys_status_ok) {
            if (g_sys_status.net_link == 1) wifi = "WiFi On";
            else if (g_sys_status.net_devices > 0) wifi = "WiFi Off";
        }
        append_str(sbuf, &sp, (int)sizeof(sbuf), wifi);
        draw_text_shrink(&isl, 20, cy, iw - 40, sbuf, f_stat, 9, g_pal.muted);
    }
    composite_layer_a(&g_surf, &isl, ix, iy, 255);
}

static void draw_topbar_compact(void)
{
    int fw = (int)g_fw;
    int margin = 10, bar_top = 8, bar_h = ui_bar_h();
    topbar_geom_t g; topbar_geometry(&g);
    uint32_t accent = hp_accent();
    int dense = topbar_compact_dense(fw);

    /* 左胶囊：三圆点 + HEPU（S1/S2b 三胶囊风格，主题同步）。
     * 密集模式只保留三圆点，给时钟岛与右侧图标让出宽度。 */
    int lw = dense ? 60 : 132;
    glass_panel(0, margin, bar_top, lw, bar_h, 16, g_pal.topbar, 210, g_pal.sideborder, 1);
    hui_surf_t left;
    layer_surface(&left, g_tb_layer_px, lw, bar_h);
    if (dense) {
        fill_circle(&left, 15, bar_h / 2, 4, accent);
        fill_circle(&left, 30, bar_h / 2, 4, g_pal.sideborder);
        fill_circle(&left, 45, bar_h / 2, 4, g_pal.sideborder);
    } else {
        fill_circle(&left, 17, bar_h / 2, 4, accent);
        fill_circle(&left, 34, bar_h / 2, 4, g_pal.sideborder);
        fill_circle(&left, 51, bar_h / 2, 4, g_pal.sideborder);
        hui_draw_text_center_px(&left, 64, (bar_h - 12) / 2, 58, "HEPU", 12,
                                g_pal.topfg);
    }
    composite_layer_a(&g_surf, &left, margin, bar_top, 255);

    /* 右胶囊：wifi / speaker / battery(可选) / gear / power，24px hpdesk 位图。 */
    int rw = topbar_compact_rw(fw, g.has_battery);
    int rx = fw - margin - rw;
    glass_panel(2, rx, bar_top, rw, bar_h, 16, g_pal.topbar, 210, g_pal.sideborder, 1);
    hui_surf_t right;
    layer_surface(&right, g_tb_layer_px, rw, bar_h);

    int hot_power = g_cursor_x >= g.power_x - 2 && g_cursor_x < g.power_x + 26 &&
                    g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_gear = g_cursor_x >= g.gear_x - 2 && g_cursor_x < g.gear_x + 26 &&
                   g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_sp = g_cursor_x >= g.speaker_x - 2 && g_cursor_x < g.speaker_x + 26 &&
                 g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_wifi = g_cursor_x >= g.wifi_x - 2 && g_cursor_x < g.wifi_x + 26 &&
                   g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_bat = g.has_battery &&
                  g_cursor_x >= g.battery_x - 2 && g_cursor_x < g.battery_x + 26 &&
                  g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;

    uint32_t topbg = g_pal.topbar, hotbg = g_pal.btnhot;
    uint32_t wifi_col = g_pal.topfg;
    if (g_sys_status_ok && g_sys_status.net_devices <= 0) wifi_col = g_pal.muted;
    else if (g_sys_status_ok && g_sys_status.net_link == 0) wifi_col = g_pal.muted;
    draw_status_icon_layer(&right, &g, rx, bar_top, g.wifi_x, wifi_col, topbg,
                           hotbg, hot_wifi, 0, hs_ico64_wifi64);
    if (g_sys_status_ok && g_sys_status.net_devices > 0) {
        int lx = g.wifi_x - rx + 20, ly = g.icon_y - bar_top + 20;
        uint32_t dot = g_sys_status.net_link == 1 ? g_pal.ok :
                       (g_sys_status.net_link == 0 ? g_pal.err : hp_accent());
        fill_circle(&right, lx, ly, 4, hot_wifi ? hotbg : topbg);
        fill_circle(&right, lx, ly, 2, dot);
    }
    uint32_t sp_col = (g_sys_status_ok && !g_sys_status.audio_ready) ? g_pal.muted : g_pal.topfg;
    draw_status_icon_layer(&right, &g, rx, bar_top, g.speaker_x, sp_col, topbg,
                           hotbg, hot_sp, 0, hs_ico64_speaker64);
    if (g_sys_status_ok && g_sys_status.audio_ready && g_sys_status.audio_muted) {
        int lx = g.speaker_x - rx + 20, ly = g.icon_y - bar_top + 20;
        fill_circle(&right, lx, ly, 4, hot_sp ? hotbg : topbg);
        fill_circle(&right, lx, ly, 2, g_pal.err);
    }
    if (g.has_battery) {
        int lx = g.battery_x - rx, ly = g.icon_y - bar_top;
        if (hot_bat || g_battery_panel_open)
            fill_circle(&right, lx + 12, ly + 12, 12, hotbg);
        uint32_t bfg = g_battery_panel_open ? hp_accent() : g_pal.topfg;
        draw_battery_glyph(&right, lx, ly, g.icon_size, bfg,
                           (hot_bat || g_battery_panel_open) ? hotbg : topbg,
                           g_sys_status.battery_state);
    }
    if (g_panel_cc)
        draw_status_icon_layer(&right, &g, rx, bar_top, g.gear_x,
                               g_cc_open ? hp_accent() : g_pal.topfg, topbg, hotbg,
                               hot_gear, g_cc_open, hs_ico64_gear64);
    draw_status_icon_layer(&right, &g, rx, bar_top, g.power_x,
                           g_power_menu_open ? hp_accent() : g_pal.topfg, topbg, hotbg,
                           hot_power, g_power_menu_open, hs_ico64_power64);
    composite_layer_a(&g_surf, &right, rx, bar_top, 255);
    draw_tray_pill();
    draw_clock_island();
}

static void draw_topbar(void)
{
    int top_mode = read_topbar_mode();
    static int logged_topbar = -1;
    if (top_mode != logged_topbar) {
        printf("[DESK-SHELL] topbar=%s(%d)\n", g_topbar_names[top_mode], top_mode);
        logged_topbar = top_mode;
    }
    if (top_mode == 2) return;
    if (top_mode == 1) { draw_topbar_compact(); return; }
    int fw = (int)g_fw;
    topbar_geom_t g; topbar_geometry(&g);
    uint32_t accent = hp_accent();

    /* hpdesk 0.69.3: 顶栏为整条 1004x32 悬浮圆角胶囊 (x10,y8,r18)，
     * 以 224/255 不透明度合成到壁纸上；内容（工作区指示/状态图标）
     * 也画在同一层里再合成，所以金色强调会像 hpdesk 一样被压暗。 */
    int margin = 10, bar_top = 8, bar_w = fw - 2 * margin, bar_h = ui_bar_h();
    glass_panel(0, margin, bar_top, bar_w, bar_h, 18, g_pal.topbar, 210, 0, 1);
    hui_surf_t layer;
    layer_surface(&layer, g_tb_layer_px, bar_w, bar_h);
    draw_round_outline(&layer, 0, 0, bar_w, bar_h, 18, g_pal.sideborder);

    int ws_x = 14;
    for (int i = 0; i < NUM_WS; i++) {
        int dw = (i == g_ws) ? 14 : 5;
        int dh = 8;
        int dy = (bar_h - dh) / 2;
        fill_round_rect(&layer, ws_x, dy, dw, dh, 4,
                        i == g_ws ? accent : g_pal.sideborder);
        ws_x += dw + 5;
    }
    /* S2c 启动器入口提示：FULL 顶栏左区可点开程序启动器（hpdesk 空格入口同源）。 */
    if (fw >= 400) {
        int hotl = hit_launcher_button(g_cursor_x, g_cursor_y);
        uint32_t lc = hotl ? accent : g_pal.topfg;
        hui_draw_text_px(&layer, 116, (bar_h - 11) / 2, "APPS", 11, lc);
    }

    int hot_power = g_cursor_x >= g.power_x - 2 && g_cursor_x < g.power_x + 26 &&
                    g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_gear = g_cursor_x >= g.gear_x - 2 && g_cursor_x < g.gear_x + 26 &&
                   g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_sp = g_cursor_x >= g.speaker_x - 2 && g_cursor_x < g.speaker_x + 26 &&
                 g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_wifi = g_cursor_x >= g.wifi_x - 2 && g_cursor_x < g.wifi_x + 26 &&
                   g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;
    int hot_bat = g.has_battery &&
                  g_cursor_x >= g.battery_x - 2 && g_cursor_x < g.battery_x + 26 &&
                  g_cursor_y >= bar_top && g_cursor_y <= bar_top + bar_h;

    uint32_t topbg = g_pal.topbar, hotbg = g_pal.btnhot;
    uint32_t wifi_col = g_pal.topfg;
    if (g_sys_status_ok && g_sys_status.net_devices <= 0) wifi_col = g_pal.muted;
    else if (g_sys_status_ok && g_sys_status.net_link == 0) wifi_col = g_pal.muted;
    draw_status_icon_layer(&layer, &g, margin, bar_top, g.wifi_x, wifi_col, topbg,
                           hotbg, hot_wifi, 0, hs_ico64_wifi64);
    if (g_sys_status_ok && g_sys_status.net_devices > 0) {
        int lx = g.wifi_x - margin + 20, ly = g.icon_y - bar_top + 20;
        uint32_t dot = g_sys_status.net_link == 1 ? g_pal.ok :
                       (g_sys_status.net_link == 0 ? g_pal.err : accent);
        fill_circle(&layer, lx, ly, 4, hot_wifi ? hotbg : topbg);
        fill_circle(&layer, lx, ly, 2, dot);
    }
    uint32_t sp_col = (g_sys_status_ok && !g_sys_status.audio_ready) ? g_pal.muted : g_pal.topfg;
    draw_status_icon_layer(&layer, &g, margin, bar_top, g.speaker_x, sp_col, topbg,
                           hotbg, hot_sp, 0, hs_ico64_speaker64);
    if (g_sys_status_ok && g_sys_status.audio_ready && g_sys_status.audio_muted) {
        int lx = g.speaker_x - margin + 20, ly = g.icon_y - bar_top + 20;
        fill_circle(&layer, lx, ly, 4, hot_sp ? hotbg : topbg);
        fill_circle(&layer, lx, ly, 2, g_pal.err);
    }
    if (g.has_battery) {
        int lx = g.battery_x - margin, ly = g.icon_y - bar_top;
        if (hot_bat || g_battery_panel_open)
            fill_circle(&layer, lx + 12, ly + 12, 12, hotbg);
        uint32_t bfg = g_battery_panel_open ? accent : g_pal.topfg;
        draw_battery_glyph(&layer, lx, ly, g.icon_size, bfg,
                           (hot_bat || g_battery_panel_open) ? hotbg : topbg,
                           g_sys_status.battery_state);
    }
    if (g_panel_cc)
        draw_status_icon_layer(&layer, &g, margin, bar_top, g.gear_x,
                               g_cc_open ? accent : g_pal.topfg, topbg, hotbg,
                               hot_gear, g_cc_open, hs_ico64_gear64);
    draw_status_icon_layer(&layer, &g, margin, bar_top, g.power_x,
                           g_power_menu_open ? accent : g_pal.topfg, topbg, hotbg,
                           hot_power, g_power_menu_open, hs_ico64_power64);
    composite_layer_a(&g_surf, &layer, margin, bar_top, 255);

    /* 中央时钟岛/展开态灵动岛统一绘制；P1-1: F3（hpdesk dynamic_island
     * 面板开关）可隐藏此岛。展开态在右侧胶囊之后绘制，保证浮层压在上方。 */
    draw_tray_pill();
    draw_clock_island();
}

static void draw_desktop_clock(void)
{
    if (!g_panel_clock) return;
    char tb[8], date[64];
    clock_hhmm(tb);
    clock_date(date, sizeof(date));
    int theme = read_theme();
    /* hpdesk config: clock_x/y, clock_font_size, date_font_size。
     * 仍钳在屏宽 1/8 以内（避免与居中窗口抢位），高倍率下 y 按逻辑高比例收缩。 */
    int cx = g_ui_cfg.clock_x;
    if (cx > (int)g_fw / 8) cx = (int)g_fw / 8;
    if (cx < 20) cx = 20;
    int cy = g_ui_cfg.clock_y;
    if (g_ui_scale_pct > 100)
        cy = (int)((long long)cy * g_fh / 768);
    if (cy < 8) cy = 8;
    int cfs = ui_clamp(g_ui_cfg.clock_font_size, 24, 96);
    int dfs = ui_clamp(g_ui_cfg.date_font_size, 10, 48);
    uint32_t clock_col = (theme == 2) ? 0x00C9A96Eu : hp_accent();
    uint32_t date_col = (theme == 2) ? 0x00F1E5CFu : 0x005C4A32u;
    hui_draw_text_px(&g_surf, cx, cy, tb, cfs, clock_col);
    int maxw = (int)g_fw - (cx + 10) - 12;
    if (maxw > 360) maxw = 360;
    if (maxw < 40) maxw = 40;
    draw_text_fit(&g_surf, cx + 10, cy + cfs + 38, maxw, date, dfs, date_col);
}

static const uint32_t *app_icon_bits(int idx)
{
    if (idx >= 0 && idx < N_BUILTIN_APPS) return g_app_icons[idx];
    return hs_ico_grid_all; /* 外部 HUG3 / store 应用，对应 hpdesk Game/Store 图标 */
}

static void draw_sidebar_label(int x, int y, int w, const char *name, int hot)
{
    char l1[20], l2[20];
    int n1 = 0, n2 = 0, len = 0, sp = -1;
    while (name[len] && len < 48) {
        if (name[len] == ' ' && sp < 0) sp = len;
        len++;
    }
    if (sp > 0 && len > 10) {
        for (int i = 0; i < sp && n1 < 19; i++) l1[n1++] = name[i];
        for (int i = sp + 1; name[i] && n2 < 19; i++) l2[n2++] = name[i];
    } else {
        for (int i = 0; i < len && n1 < 19; i++) l1[n1++] = name[i];
    }
    l1[n1] = 0; l2[n2] = 0;
    uint32_t col = hot ? g_pal.accent : g_pal.sidefg;
    int fs = sidebar_compact() ? (ui_font_small() > 10 ? 10 : ui_font_small())
                               : ui_font_small();
    int l2y = fs + (sidebar_compact() ? 4 : 5);
    hui_draw_text_center_px(&g_surf, x, y, w, l1, fs, col);
    if (l2[0]) hui_draw_text_center_px(&g_surf, x, y + l2y, w, l2, fs, col);
}

static void draw_sidebar(void)
{
    int hx = sidebar_x(), hy = sidebar_y();
    if (!g_sidebar_open) {
        int hot = in_rect(g_cursor_x, g_cursor_y, hx - 2, hy - 2, 36, 78);
        draw_card(hx, hy, 30, 72, 12, hot ? g_pal.tilehot : g_pal.side,
                  g_pal.sideborder, 1);
        hui_draw_text_center_px(&g_surf, hx, hy + 26, 30, ">", 16, g_pal.sidefg);
        return;
    }

    int compact = sidebar_compact();
    int sh = sidebar_h();
    glass_card(3, hx, hy, sidebar_w(), sh, ui_radius(), g_pal.side, g_pal.sideborder, 1);

    /* hpdesk tab 几何: x=sx+12 + i*tab_w; 紧凑模式压缩高度与字号。 */
    int tab_y = hy + (compact ? 8 : 12);
    int tab_w = (sidebar_w() - 24 - 28) / 2;
    int tab_h = compact ? 24 : 28;
    uint32_t accent = hp_accent();
    for (int i = 0; i < 2; i++) {
        int tx = hx + 12 + i * tab_w;
        int tw = tab_w - 4;
        int on = (g_side_tab == i);
        uint32_t bg = on ? accent : g_pal.topbar;
        uint32_t fg = on ? hui_color_on_accent(accent) : g_pal.sidefg;
        fill_round_rect(&g_surf, tx, tab_y, tw, tab_h, 8, bg);
        hui_draw_text_center_px(&g_surf, tx,
                                tab_y + (compact ? (tab_h - 12) / 2 : 7), tw,
                                i == 0 ? hui_tr("Apps") : hui_tr("Weather"),
                                compact ? ui_clamp(ui_font_small(), 10, 12) : ui_font_normal(), fg);
    }

    /* hpdesk 收起按钮: 20x20, radius 6, "<" 13px。 */
    int cbx = hx + sidebar_w() - 26, cby = tab_y + (compact ? 2 : 4);
    int hotc = in_rect(g_cursor_x, g_cursor_y, cbx, cby, 20, 20);
    fill_round_rect(&g_surf, cbx, cby, 20, 20, 6,
                    hotc ? g_pal.btnhot : g_pal.topbar);
    hui_draw_text_center_px(&g_surf, cbx, cby + (compact ? 3 : 3), 20, "<",
                            compact ? 11 : ui_font_small(), g_pal.sidefg);

    if (g_side_tab == 0) {
        if (compact)
            draw_text_fit(&g_surf, hx + 16, hy + 34, sidebar_w() - 32, hui_tr("Applications"),
                          ui_font_small(), g_pal.sidefg);
        else
            draw_text_fit(&g_surf, hx + 20, hy + 52, sidebar_w() - 40, hui_tr("Applications"),
                          ui_font_large(), g_pal.sidefg);
        sidebar_clamp_scroll();
        int n = tile_count();
        int vis_rows = sidebar_vis_rows();
        int slots = APP_COLS * vis_rows;
        int isz = sidebar_icon_sz();
        for (int slot = 0; slot < slots; slot++) {
            int pos = g_side_scroll * APP_COLS + slot;
            if (pos >= n) break;
            int i = app_ordinal_at(pos);
            int cx, cy, cw, ch;
            sidebar_slot_rect(slot, &cx, &cy, &cw, &ch);
            const char *name = (i < N_BUILTIN_APPS) ? g_app_labels[i]
                                                     : g_ext[i - N_BUILTIN_APPS].name;
            int hot = in_rect(g_cursor_x, g_cursor_y, cx, cy, isz, isz + 22);
            if (hot) {
                if (compact)
                    fill_round_rect_blend(&g_surf, cx - 4, cy - 4, isz + 8,
                                          isz + 8, 12, accent, 26);
                else
                    fill_round_rect_blend(&g_surf, cx - 6, cy - 6, 60, 60, 14,
                                          accent, 26);
            }
            uint32_t tile = hot ? g_pal.tilehot : g_pal.tile;
            fill_round_rect(&g_surf, cx, cy, isz, isz, compact ? 8 : 10, tile);
            int bsz = compact ? (isz - 10) : 32;
            int boff = (isz - bsz) / 2;
            hui_icon_bmp(&g_surf, cx + boff, cy + boff, bsz, g_pal.tileglyph,
                         app_icon_bits(i));
            draw_sidebar_label(cx, cy + isz + (compact ? 4 : 6), isz, name, hot);
        }
        int maxs = sidebar_max_scroll();
        if (maxs > 0) {
            int rows = sidebar_rows();
            int sbx = sidebar_sb_x(), sby = sidebar_sb_y();
            int sbw = 6, sbh = sidebar_sb_h();
            int thumb_h = sbh * vis_rows / rows;
            if (thumb_h < 28) thumb_h = 28;
            int thumb_y = sby + (sbh - thumb_h) * g_side_scroll / maxs;
            fill_round_rect(&g_surf, sbx, sby, sbw, sbh, 3, g_pal.btn);
            fill_round_rect(&g_surf, sbx, thumb_y, sbw, thumb_h, 3, accent);
        }
    } else if (compact) {
        draw_text_fit(&g_surf, hx + 16, hy + 34, sidebar_w() - 32, hui_tr("Weather"),
                      ui_font_small(), accent);
        fill_circle(&g_surf, hx + 94, hy + 88, 16, g_pal.tile);
        fill_circle(&g_surf, hx + 120, hy + 80, 20, g_pal.tile);
        fill_circle(&g_surf, hx + 148, hy + 90, 14, g_pal.tile);
        fill_round_rect(&g_surf, hx + 84, hy + 88, 66, 18, 9, g_pal.tile);
        int wlink = weather_online();
        int wfresh = wlink && g_weather.valid &&
                     (!g_weather.state_known || g_weather.state_ok);
        char wmain[96], wsub[96];
        const char *main_s = "Weather N/A", *sub_s = "Updating...";
        if (!wlink) {
            main_s = "No network"; sub_s = "Connect to update";
        } else if (g_weather.valid) {
            weather_make_main(wmain, (int)sizeof(wmain));
            if (wfresh) weather_make_city(wsub, (int)sizeof(wsub));
            else { weather_copy(wsub, (int)sizeof(wsub), hui_tr("Stale data - retrying")); }
            main_s = wmain; sub_s = wsub;
        } else if (g_weather.state_known && !g_weather.state_ok) {
            main_s = "Weather N/A"; sub_s = "Service unreachable";
        }
        hui_draw_text_px(&g_surf, hx + 16, hy + 118, hui_tr(main_s), 12, g_pal.sidefg);
        hui_draw_text_px(&g_surf, hx + 16, hy + 136, hui_tr(sub_s), 9,
                         g_pal.sidemuted);
        hui_fill_rect(&g_surf, hx + 16, hy + 152, sidebar_w() - 32, 1, g_pal.sideborder);
        if (wlink && g_weather.valid) {
            char trange[96];
            weather_make_range(trange, (int)sizeof(trange), g_weather.today_lo,
                               g_weather.today_hi, g_weather.today_type);
            hui_draw_text_px(&g_surf, hx + 16, hy + 160, hui_tr("Today"), 10, g_pal.sidefg);
            int rw = hui_text_width_raw(trange, 10);
            hui_draw_text_px_raw(&g_surf, hx + sidebar_w() - 16 - rw, hy + 160, trange, 10, g_pal.sidefg);
            weather_make_range(trange, (int)sizeof(trange), g_weather.tmr_lo,
                               g_weather.tmr_hi, g_weather.tmr_type);
            hui_draw_text_px(&g_surf, hx + 16, hy + 178, hui_tr("Tomorrow"), 10, g_pal.sidefg);
            rw = hui_text_width_raw(trange, 10);
            hui_draw_text_px_raw(&g_surf, hx + sidebar_w() - 16 - rw, hy + 178, trange, 10, g_pal.sidefg);
        } else {
            hui_draw_text_px(&g_surf, hx + 16, hy + 160, "Today      -- C", 10,
                             g_pal.sidefg);
            hui_draw_text_px(&g_surf, hx + 16, hy + 178, "Tomorrow   -- C", 10,
                             g_pal.sidefg);
        }
        if (wlink && g_weather.valid && wfresh)
            hui_draw_text_px(&g_surf, hx + 16, hy + 195, hui_tr("Live forecast"), 9,
                             g_pal.sidemuted);
        int bw = 92, bx = hx + 16, by = hy + 216;
        fill_round_rect(&g_surf, bx, by, bw, 24, 12, g_pal.tile);
        hui_draw_text_center_px(&g_surf, bx, by + 5, bw, "Change", 10,
                                g_pal.tileglyph);
    } else {
        draw_text_fit(&g_surf, hx + 20, hy + 52, sidebar_w() - 40, hui_tr("Weather"),
                      ui_font_large(), accent);
        /* cloud glyph */
        fill_circle(&g_surf, hx + 112, hy + 138, 28, g_pal.tile);
        fill_circle(&g_surf, hx + 150, hy + 128, 34, g_pal.tile);
        fill_circle(&g_surf, hx + 190, hy + 140, 24, g_pal.tile);
        fill_round_rect(&g_surf, hx + 92, hy + 138, 112, 30, 15, g_pal.tile);
        int wlink = weather_online();
        int wfresh = wlink && g_weather.valid &&
                     (!g_weather.state_known || g_weather.state_ok);
        char wmain[96], wsub[96];
        const char *main_s = "Weather N/A", *sub_s = "Updating...";
        if (!wlink) {
            main_s = "No network"; sub_s = "Connect to update forecast";
        } else if (g_weather.valid) {
            weather_make_main(wmain, (int)sizeof(wmain));
            if (wfresh) weather_make_city(wsub, (int)sizeof(wsub));
            else { weather_copy(wsub, (int)sizeof(wsub), hui_tr("Stale data - retrying")); }
            main_s = wmain; sub_s = wsub;
        } else if (g_weather.state_known && !g_weather.state_ok) {
            main_s = "Weather N/A"; sub_s = "Service unreachable";
        }
        hui_draw_text_px(&g_surf, hx + 24, hy + 200, hui_tr(main_s), 16, g_pal.sidefg);
        hui_draw_text_px(&g_surf, hx + 24, hy + 228, hui_tr(sub_s), 12,
                         g_pal.sidemuted);
        hui_fill_rect(&g_surf, hx + 24, hy + 256, sidebar_w() - 48, 1, g_pal.sideborder);
        if (wlink && g_weather.valid) {
            char trange[96];
            weather_make_range(trange, (int)sizeof(trange), g_weather.today_lo,
                               g_weather.today_hi, g_weather.today_type);
            hui_draw_text_px(&g_surf, hx + 24, hy + 272, hui_tr("Today"), 16, g_pal.sidefg);
            int rw = hui_text_width_raw(trange, 16);
            hui_draw_text_px_raw(&g_surf, hx + sidebar_w() - 24 - rw, hy + 272, trange, 16, g_pal.sidefg);
            weather_make_range(trange, (int)sizeof(trange), g_weather.tmr_lo,
                               g_weather.tmr_hi, g_weather.tmr_type);
            hui_draw_text_px(&g_surf, hx + 24, hy + 302, hui_tr("Tomorrow"), 16, g_pal.sidefg);
            rw = hui_text_width_raw(trange, 16);
            hui_draw_text_px_raw(&g_surf, hx + sidebar_w() - 24 - rw, hy + 302, trange, 16, g_pal.sidefg);
        } else {
            hui_draw_text_px(&g_surf, hx + 24, hy + 272, "Today      -- C", 16, g_pal.sidefg);
            hui_draw_text_px(&g_surf, hx + 24, hy + 302, "Tomorrow   -- C", 16, g_pal.sidefg);
        }
        const char *foot = "Hourly data unavailable offline";
        if (wlink) {
            if (g_weather.valid && wfresh) foot = "Live forecast";
            else if (g_weather.valid) foot = "Service unreachable";
            else if (g_weather.state_known && !g_weather.state_ok) foot = "Service unreachable";
            else foot = "Updating...";
        }
        draw_text_shrink(&g_surf, hx + 24, hy + 332, sidebar_w() - 48,
                         foot, 12, 9, g_pal.sidemuted);
        int bw = 132, bx = hx + 24, by = hy + 366;
        fill_round_rect(&g_surf, bx, by, bw, 30, 15, g_pal.tile);
        hui_draw_text_center_px(&g_surf, bx, by + 8, bw, "Change", 12, g_pal.tileglyph);
        /* 面板高度由 config.hsqml UI.sidebar_height 驱动：默认 500 时页脚在
         * 424/442；若配置更矮，页脚上移贴底并在放不下时隐藏，避免溢出面板。 */
        const char *svc = "Weather service updating";
        if (!wlink) svc = "Weather service offline";
        else if (g_weather.valid && wfresh) svc = "Weather service connected";
        else if (g_weather.state_known && !g_weather.state_ok) svc = "Weather service offline";
        if (sh >= 436) {
            int f1 = sh >= 500 ? 424 : sh - 34;
            int f2 = sh >= 500 ? 442 : sh - 16;
            draw_text_shrink(&g_surf, hx + 24, hy + f1, sidebar_w() - 48,
                             "Desktop weather widget", 12, 9, g_pal.sidemuted);
            draw_text_shrink(&g_surf, hx + 24, hy + f2, sidebar_w() - 48,
                             svc, 12, 9, g_pal.sidemuted);
        }
    }
}

/* S2c：hpdesk hs_launcher_render 同源外观（500x350、搜索框、6 列 x 3 行）。 */
static void draw_launcher_label(int cx, int cy, int w, const char *name, uint32_t col)
{
    char b[32];
    int n = 0;
    while (name && name[n] && n < 31) { b[n] = name[n]; n++; }
    b[n] = 0;
    while (n > 1 && hui_text_width(b, 11) > w - 6) b[--n] = 0;
    hui_draw_text_center_px(&g_surf, cx, cy, w, b, 11, col);
}

static void draw_app_launcher(void)
{
    if (!g_launcher_open) return;
    launcher_geom_t L;
    launcher_geom(&L);
    int x = L.x, y = L.y, w = L.w, h = L.h, list_y = L.list_y, pad = L.pad;
    int cols = L.cols, vis_rows = L.rows, cw = L.cw, ch = L.ch;
    glass_card(8, x, y, w, h, 16, g_pal.window, g_pal.border, 1);

    int hx = L.search_x, hy = L.search_y, hw = L.search_w, hh = L.search_h;
    draw_card(hx, hy, hw, hh, 8, g_pal.side, g_pal.accent, 0);
    fill_circle(&g_surf, x + (L.compact ? 26 : 31), hy + 17, L.compact ? 6 : 7,
                g_pal.accent);
    fill_circle(&g_surf, x + (L.compact ? 26 : 31), hy + 17, L.compact ? 4 : 5,
                g_pal.side);
    for (int k = 0; k < 7; k++)
        hui_fill_rect(&g_surf, x + (L.compact ? 30 : 36) + k,
                      hy + (L.compact ? 20 : 22) + k, 2, 2, g_pal.accent);

    int tx = x + (L.compact ? 40 : 50);
    if (g_launcher_query[0]) {
        int qfs = L.compact ? 16 : 18;
        hui_draw_text_px(&g_surf, tx, hy + (L.compact ? 8 : 9),
                         g_launcher_query, qfs, g_pal.text);
        int tw = hui_text_width(g_launcher_query, qfs);
        hui_fill_rect(&g_surf, tx + tw + 2, hy + (L.compact ? 9 : 9), 2, 18,
                      g_pal.accent);
    } else {
        hui_draw_text_px(&g_surf, tx, hy + (L.compact ? 10 : 12),
                         "Type to search apps", L.compact ? 13 : 14,
                         g_pal.muted);
        hui_fill_rect(&g_surf, tx, hy + 9, 2, 18, g_pal.accent);
    }

    int match[MAX_APPS_TOTAL];
    int nm = launcher_filter(match);
    if (nm <= 0) {
        hui_draw_text_center_px(&g_surf, x + pad, list_y + ch / 2 - 8,
                                w - 2 * pad, "No matching apps", 16,
                                g_pal.muted);
        return;
    }
    if (g_launcher_sel < 0 || g_launcher_sel >= nm) g_launcher_sel = 0;
    int rows = (nm + cols - 1) / cols;
    int sel_row = g_launcher_sel / cols;
    if (sel_row < g_launcher_scroll) g_launcher_scroll = sel_row;
    if (sel_row >= g_launcher_scroll + vis_rows)
        g_launcher_scroll = sel_row - vis_rows + 1;
    int maxs = rows - vis_rows;
    if (maxs < 0) maxs = 0;
    if (g_launcher_scroll > maxs) g_launcher_scroll = maxs;
    if (g_launcher_scroll < 0) g_launcher_scroll = 0;

    for (int r = 0; r < vis_rows; r++) {
        int row = g_launcher_scroll + r;
        if (row >= rows) break;
        for (int c = 0; c < cols; c++) {
            int pos = row * cols + c;
            if (pos >= nm) break;
            int gi = match[pos];
            int cx = x + pad + c * cw;
            int cy = list_y + r * ch;
            int sel = (pos == g_launcher_sel);
            if (sel) {
                draw_card(cx + 2, cy + 2, cw - 4, ch - 4, 10, g_pal.tilehot,
                          g_pal.accent, 0);
            }
            int isz = L.compact ? 40 : 44;
            int ix = cx + (cw - isz) / 2, iy = cy + 10;
            fill_round_rect(&g_surf, ix, iy, isz, isz, 10, g_pal.tile);
            hui_icon_bmp(&g_surf, ix + 6, iy + 6, 32, g_pal.tileglyph,
                         app_icon_bits(gi));
            draw_launcher_label(cx, cy + ch - 26, cw, app_name_at(gi),
                                g_pal.text);
        }
    }

    if (rows > vis_rows) {
        int tx2 = x + w - 14, ty = list_y + 6;
        int th = vis_rows * ch - 12;
        int thumb_h = th * vis_rows / rows;
        if (thumb_h < 24) thumb_h = 24;
        int thumb_y = ty + (th - thumb_h) * g_launcher_scroll / maxs;
        fill_round_rect(&g_surf, tx2, ty, 4, th, 2, g_pal.btn);
        fill_round_rect(&g_surf, tx2, thumb_y, 4, thumb_h, 2,
                        hp_accent());
    }
}

/* S3e-1: 桌面系统组件（hpdesk 小部件基线：CPU 核心 / 内存 / 工作区 / 电池）。
 * 数据全部 live：/proc/cpuinfo、/proc/meminfo（hui_sysinfo_read）与 SYS_SYSTEM_STATUS。
 * 文字走 raw 绘制 + 显式 hui_tr 片段，动态数字拼接也能随语言切换。 */
static void widget_val_right(int right_x, int y, const char *s, int px, uint32_t col)
{
    if (!s || !s[0]) return;
    int tw = hui_text_width_raw(s, px);
    hui_draw_text_px_raw(&g_surf, right_x - tw, y, s, px, col);
}

static void draw_desktop_widgets(void)
{
    if (!g_panel_widgets) return;
    int wx, wy, ww, wh;
    widget_card_geom(&wx, &wy, &ww, &wh);
    glass_card(5, wx, wy, ww, wh, 14, g_pal.side, g_pal.sideborder, 1);
    hui_draw_text_px(&g_surf, wx + 12, wy + 9, "SYSTEM", 10, hp_accent());
    const char *live = hui_tr("LIVE");
    widget_val_right(wx + ww - 10, wy + 9, live, 9,
                     g_sys_status_ok ? g_pal.ok : g_pal.sidemuted);
    hui_fill_rect(&g_surf, wx + 12, wy + 24, ww - 24, 1, g_pal.sideborder);

    hui_sysinfo_t si;
    hui_sysinfo_read(&si);

    /* CPU */
    hui_draw_text_px(&g_surf, wx + 12, wy + 29, "CPU", 11, g_pal.sidemuted);
    char cpu[32];
    int cp = 0;
    cpu[0] = 0;
    if (si.cpu_cores > 0) {
        itoa(si.cpu_cores, cpu, 10);
        while (cpu[cp]) cp++;
        append_str(cpu, &cp, (int)sizeof(cpu), hui_tr(" CORES"));
    } else {
        append_str(cpu, &cp, (int)sizeof(cpu), "N/A");
    }
    widget_val_right(wx + ww - 10, wy + 29, cpu, 11, g_pal.sidefg);

    /* MEMORY: used / total MB */
    hui_draw_text_px(&g_surf, wx + 12, wy + 51, "MEM", 11, g_pal.sidemuted);
    char mem[40];
    int mp = 0;
    mem[0] = 0;
    if (si.mem_total_kb > 0) {
        uint64_t avail = si.mem_avail_kb > 0 ? si.mem_avail_kb : si.mem_free_kb;
        uint64_t used = si.mem_total_kb > avail ? si.mem_total_kb - avail : 0;
        int umb = (int)((used + 512) / 1024);
        int tmb = (int)((si.mem_total_kb + 512) / 1024);
        itoa(umb, mem, 10); while (mem[mp]) mp++;
        append_str(mem, &mp, (int)sizeof(mem), " / ");
        itoa(tmb, mem + mp, 10); while (mem[mp]) mp++;
        append_str(mem, &mp, (int)sizeof(mem), " MB");
    } else {
        append_str(mem, &mp, (int)sizeof(mem), "N/A");
    }
    widget_val_right(wx + ww - 10, wy + 51, mem, 11, g_pal.sidefg);

    /* WORKSPACES: 9 个数字方块，当前工作区用强调色，可点击切换 */
    hui_draw_text_px(&g_surf, wx + 12, wy + 73, "WS", 11, g_pal.sidemuted);
    uint32_t acc = hp_accent();
    for (int i = 0; i < NUM_WS; i++) {
        int rx, ry, rw, rh;
        widget_ws_rect(i, &rx, &ry, &rw, &rh);
        int on = (i == g_ws);
        int hot = in_rect(g_cursor_x, g_cursor_y, rx, ry, rw, rh);
        uint32_t bg = on ? acc : (hot ? g_pal.btnhot : g_pal.btn);
        fill_round_rect(&g_surf, rx, ry, rw, rh, 5, bg);
        char nb[4];
        nb[0] = (char)('1' + i); nb[1] = 0;
        hui_draw_text_center_px_raw(&g_surf, rx, ry + 3, rw, nb, 10,
                                    on ? hui_color_on_accent(acc) : g_pal.sidefg);
    }

    /* BATTERY: 仅展示真实 ACPI/SYS_SYSTEM_STATUS 状态，不伪造读数 */
    hui_draw_text_px(&g_surf, wx + 12, wy + 97, "BATTERY", 11, g_pal.sidemuted);
    const char *bat = "N/A";
    char batbuf[32];
    if (g_sys_status_ok) {
        if (g_sys_status.battery_state == HEPU_BATTERY_VALID) {
            int bp = 0;
            itoa(g_sys_status.battery_percent, batbuf, 10);
            while (batbuf[bp]) bp++;
            append_str(batbuf, &bp, (int)sizeof(batbuf), "%");
            if (g_sys_status.battery_charging)
                append_str(batbuf, &bp, (int)sizeof(batbuf), hui_tr(" CHG"));
            bat = batbuf;
        } else if (g_sys_status.battery_state == HEPU_BATTERY_ABSENT) {
            bat = (g_sys_status.ac_present && g_sys_status.ac_known && g_sys_status.ac_online)
                  ? hui_tr("NO BATTERY (AC)") : hui_tr("NO BATTERY");
        }
    }
    widget_val_right(wx + ww - 10, wy + 97, bat, 11, g_pal.sidefg);

    /* VOLUME: 真实 AC97/SYS_SYSTEM_STATUS 音量与静音态，未就绪如实 N/A */
    hui_draw_text_px(&g_surf, wx + 12, wy + 119, hui_tr("VOLUME"), 11, g_pal.sidemuted);
    char vbuf[24];
    if (!g_sys_status_ok || !g_sys_status.audio_ready) {
        widget_val_right(wx + ww - 10, wy + 119, "N/A", 11, g_pal.sidefg);
    } else if (g_sys_status.audio_muted) {
        widget_val_right(wx + ww - 10, wy + 119, hui_tr("MUTED"), 11, g_pal.sidefg);
    } else {
        int vp = 0;
        itoa(g_sys_status.audio_volume, vbuf, 10);
        while (vbuf[vp]) vp++;
        append_str(vbuf, &vp, (int)sizeof(vbuf), "%");
        widget_val_right(wx + ww - 10, wy + 119, vbuf, 11, g_pal.sidefg);
    }

    /* NETWORK: 真实网卡/链路状态（link=-1 表示驱动无链路查询后端，如实 N/A） */
    hui_draw_text_px(&g_surf, wx + 12, wy + 141, hui_tr("NETWORK"), 11, g_pal.sidemuted);
    const char *netv = "N/A";
    if (g_sys_status_ok && g_sys_status.net_devices > 0) {
        if (g_sys_status.net_link == 1) netv = hui_tr("LINK UP");
        else if (g_sys_status.net_link == 0) netv = hui_tr("LINK DOWN");
    }
    widget_val_right(wx + ww - 10, wy + 141, netv, 11,
                     (g_sys_status_ok && g_sys_status.net_devices > 0 &&
                      g_sys_status.net_link == 1) ? g_pal.ok : g_pal.sidefg);
}

static void draw_weather_card(void)
{
    if (!g_panel_weather) return;
    int x, y, w, h;
    weather_card_geom(&x, &y, &w, &h);
    int hot = in_rect(g_cursor_x, g_cursor_y, x, y, w, h);
    int pad = 12;
    glass_card(4, x, y, w, h, ui_radius(), g_pal.side, g_pal.sideborder, 1);
    int fs = ui_font_small();
    int tempf = ui_clamp(g_ui_cfg.weather_temp_font, 18, 48);
    int descf = ui_clamp(g_ui_cfg.weather_desc_font, 10, 24);
    if (h < 104) { if (tempf > 26) tempf = 26; if (descf > 13) descf = 13; }
    draw_text_shrink(&g_surf, x + pad, y + 7, w - 2 * pad, "Weather",
                     fs, 9, hp_accent());
    int wlink = weather_online();
    int wfresh = wlink && g_weather.valid &&
                 (!g_weather.state_known || g_weather.state_ok);
    char wmain[96], wsub[96], wt[32];
    const char *main_s = "Weather N/A";
    const char *sub_s = "Updating...";
    if (!wlink) {
        main_s = "No network"; sub_s = "Offline - tap card";
    } else if (g_weather.valid) {
        int tp = 0;
        wt[0] = 0;
        append_str(wt, &tp, (int)sizeof(wt), g_weather.temp);
        append_str(wt, &tp, (int)sizeof(wt), "°C");
        weather_make_main(wmain, (int)sizeof(wmain));
        main_s = wt;
        if (wfresh) {
            int p = 0;
            wsub[0] = 0;
            append_str(wsub, &p, (int)sizeof(wsub), g_weather.city);
            append_str(wsub, &p, (int)sizeof(wsub), " · ");
            append_str(wsub, &p, (int)sizeof(wsub), g_weather.desc);
            sub_s = wsub;
        } else {
            sub_s = "Stale - retrying";
        }
    } else if (g_weather.state_known && !g_weather.state_ok) {
        sub_s = "Service unreachable";
    }
    int bw = w - 2 * pad;
    if (bw > 108) bw = 108;
    int bh = 20;
    int by = y + h - bh - 6;
    if (g_weather.valid && wlink) {
        int ty = y + 7 + fs + 3;
        draw_text_shrink(&g_surf, x + pad, ty, w - 2 * pad, main_s,
                         tempf, 12, g_pal.sidefg);
        int dy = ty + tempf + 1;
        if (dy + descf < by - 1) {
            draw_text_shrink(&g_surf, x + pad, dy, w - 2 * pad,
                             g_weather.desc, descf, 9, g_pal.sidefg);
            int cy2 = dy + descf + 1;
            if (cy2 + (fs > 12 ? fs - 2 : 10) <= by - 1)
                draw_text_shrink(&g_surf, x + pad, cy2, w - 2 * pad,
                                 sub_s, fs > 12 ? fs - 2 : 10, 8, g_pal.sidemuted);
        }
    } else {
        int my = y + 7 + fs + 8;
        draw_text_shrink(&g_surf, x + pad, my, w - 2 * pad, main_s,
                         descf > 15 ? descf : 15, 11, g_pal.sidefg);
        int sy = my + (descf > 15 ? descf : 15) + 5;
        if (sy + fs <= by - 1)
            draw_text_shrink(&g_surf, x + pad, sy, w - 2 * pad, sub_s,
                             fs > 11 ? fs - 1 : 10, 8, g_pal.sidemuted);
    }
    if (by > y + 7 && bw >= 48) {
        fill_round_rect(&g_surf, x + pad, by, bw, bh, 10,
                        hot ? g_pal.tilehot : g_pal.tile);
        hui_draw_text_center_px(&g_surf, x + pad, by + (bh - 11) / 2, bw,
                                hui_tr("Change"), 11, g_pal.tileglyph);
    }
}

/* 终端专用：黑色半透明正文 + 中性黑标题栏。只有终端正文文字是绿色；
 * 标题栏文字/图标/按钮用中性灰白，窗口不画绿色描边。终端表面本身画纯黑底，
 * 合成时按 TERM_BODY_ALPHA 叠到下方（壁纸/下层窗口）上而不是整块盖掉。 */
#define TERM_BODY_ALPHA  204
#define TERM_TITLE_ALPHA 232
static int win_is_terminal(const shell_win_t *w)
{
    return w && w->title[0] && strcmp(w->title, "TERMINAL") == 0;
}

static void blit_window(shell_win_t *w)
{
    if (!w->px || win_hidden(w)) return;
    int term = win_is_terminal(w);
    uint32_t *dst = g_surf.px;
    const uint32_t *src = w->px;
    /* S3c-2c: 窗口几何是逻辑坐标；应用表面按全局倍率矢量重绘为物理像素。 */
    int sc = g_ui_scale_pct;
    int pw = (int)((long long)w->w * sc / 100);
    int ph = (int)((long long)w->h * sc / 100);
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    int sx = (int)((long long)w->x * sc / 100);
    int title_top = w->fullscreen ? 0 : w->y + HDESK_TITLE_H;
    int sy = (int)((long long)title_top * sc / 100);
    int top_clip = (int)((long long)(w->fullscreen ? 0 : topbar_inset()) * sc / 100);
    int fast = (w->w == w->surf_w && w->h == w->surf_h);
    int dw = pw, dh = ph;
    int src_w = (int)((long long)w->surf_w * sc / 100);
    int src_h = (int)((long long)w->surf_h * sc / 100);
    if (src_w < 1) src_w = 1;
    if (src_h < 1) src_h = 1;
    int corner_r = (term && !w->fullscreen) ? 10 * sc / 100 : 0;
    if (corner_r < 1 && term && !w->fullscreen) corner_r = 1;
    for (int yy = 0; yy < ph; yy++) {
        int dy = sy + yy;
        if (dy < top_clip || dy >= g_ph) continue;
        uint32_t *drow = dst + (uint32_t)dy * (uint32_t)g_surf.stride;
        /* 终端透明窗保留底部圆角：圆角外像素跳过，露出下方内容。 */
        int edge_ins = 0;
        if (corner_r > 0 && yy >= ph - corner_r) {
            int from_b = ph - 1 - yy;
            int d = corner_r - 1 - from_b;
            edge_ins = corner_r - isqrt_i(corner_r * corner_r - d * d);
        }
        if (fast) {
            const uint32_t *srow = src + (uint32_t)yy * (uint32_t)w->surf_stride;
            for (int xx = 0; xx < pw; xx++) {
                if (xx < edge_ins || xx >= pw - edge_ins) continue;
                int dx = sx + xx;
                if (dx < 0 || dx >= g_pw) continue;
                drow[dx] = term ? blend_rgb(drow[dx], srow[xx], TERM_BODY_ALPHA)
                                : srow[xx];
            }
            continue;
        }
        /* 未声明 resize 能力/尺寸不同步的旧应用保留盒式滤波回退。 */
        int y0 = yy * src_h / dh;
        int y1 = (yy + 1) * src_h / dh;
        if (y1 <= y0) y1 = y0 + 1;
        if (y0 < 0) y0 = 0;
        if (y1 > src_h) y1 = src_h;
        for (int xx = 0; xx < pw; xx++) {
            if (xx < edge_ins || xx >= pw - edge_ins) continue;
            int dx = sx + xx;
            if (dx < 0 || dx >= g_pw) continue;
            int x0 = xx * src_w / dw;
            int x1 = (xx + 1) * src_w / dw;
            if (x1 <= x0) x1 = x0 + 1;
            if (x0 < 0) x0 = 0;
            if (x1 > src_w) x1 = src_w;
            int n = (y1 - y0) * (x1 - x0);
            if (n <= 1) {
                uint32_t p = src[(uint32_t)y0 * (uint32_t)w->surf_stride + (uint32_t)x0];
                drow[dx] = term ? blend_rgb(drow[dx], p, TERM_BODY_ALPHA) : p;
                continue;
            }
            uint32_t ar = 0, ag = 0, ab = 0;
            for (int syy = y0; syy < y1; syy++) {
                const uint32_t *srow = src + (uint32_t)syy * (uint32_t)w->surf_stride;
                for (int sxx = x0; sxx < x1; sxx++) {
                    uint32_t p = srow[sxx];
                    ar += (p >> 16) & 0xFFu;
                    ag += (p >> 8) & 0xFFu;
                    ab += p & 0xFFu;
                }
            }
            uint32_t p = ((ar / (uint32_t)n) << 16) |
                         ((ag / (uint32_t)n) << 8) |
                         (ab / (uint32_t)n);
            drow[dx] = term ? blend_rgb(drow[dx], p, TERM_BODY_ALPHA) : p;
        }
    }
}

static void draw_title_button(int cx, int cy, int kind, int hot, uint32_t base,
                              uint32_t fgbase, uint32_t hotbase)
{
    uint32_t bg = base;
    uint32_t fg = fgbase;
    if (kind == 0 && hot) { bg = g_pal.err; fg = 0x00FFFFFFu; }
    else if (hot) bg = hotbase;
    fill_circle(&g_surf, cx, cy, 9, bg);
    if (kind == 0) {
        hui_draw_text_center_px(&g_surf, cx - 10, cy - 6, 20, "X", 12, fg);
    } else if (kind == 1) {
        int s = 4;
        hui_fill_rect(&g_surf, cx - s, cy - s, 2 * s + 1, 2, fg);
        hui_fill_rect(&g_surf, cx - s, cy + s - 1, 2 * s + 1, 2, fg);
        hui_fill_rect(&g_surf, cx - s, cy - s, 2, 2 * s + 1, fg);
        hui_fill_rect(&g_surf, cx + s - 1, cy - s, 2, 2 * s + 1, fg);
    } else {
        hui_fill_rect(&g_surf, cx - 4, cy, 9, 2, fg);
    }
}

/* P2-2: TAB 布局顶部标签条（所有未最小化窗口，含被 layout_hidden 的非焦点页）。 */
static void tab_strip_chip_geom(int n, int idx, int *cx, int *cy, int *cw, int *ch)
{
    int gap = 4;
    int avail = (int)g_fw - 8;
    int w = (avail - (n - 1) * gap) / (n > 0 ? n : 1);
    if (w > 160) w = 160;
    if (w < 60) w = 60;
    *cx = 4 + idx * (w + gap);
    *cy = work_top();
    *cw = w;
    *ch = TAB_STRIP_H - 2;
}

static int tab_strip_hit(int x, int y)
{
    if (g_ws_layout[g_ws] != LAYOUT_TAB) return -1;
    if (y < work_top() || y >= work_top() + TAB_STRIP_H) return -1;
    int ids[MAX_WINS];
    int n = layout_collect_ids(g_ws, ids, 1, 0);
    for (int i = 0; i < n; i++) {
        int cx, cy, cw, ch;
        tab_strip_chip_geom(n, i, &cx, &cy, &cw, &ch);
        if (in_rect(x, y, cx, cy, cw, ch)) return ids[i];
    }
    return -1;
}

static void draw_tab_strip(void)
{
    if (g_ws_layout[g_ws] != LAYOUT_TAB) return;
    int ids[MAX_WINS];
    int n = layout_collect_ids(g_ws, ids, 1, 0);
    if (n <= 0) return;
    uint32_t acc = hp_accent();
    for (int i = 0; i < n; i++) {
        shell_win_t *w = &g_wins[ids[i]];
        int cx, cy, cw, ch;
        tab_strip_chip_geom(n, i, &cx, &cy, &cw, &ch);
        int active = !w->layout_hidden;
        uint32_t bg = active ? acc : g_pal.titleunf;
        uint32_t fg = active ? hui_color_on_accent(acc) : g_pal.text;
        fill_round_rect(&g_surf, cx, cy, cw, ch, 6, bg);
        /* 字符截断绘制，避免长标题溢出标签 */
        char buf[18];
        int k = 0;
        int maxc = (cw - 14) / 7;
        if (maxc < 3) maxc = 3;
        if (maxc > 16) maxc = 16;
        while (w->title[k] && k < maxc) { buf[k] = w->title[k]; k++; }
        buf[k] = 0;
        hui_draw_text_center_px(&g_surf, cx + 2, cy + 5, cw - 4, buf, 10, fg);
    }
}

static void draw_one_window(shell_win_t *w, int focused)
{
    if (win_hidden(w)) return;
    if (w->fullscreen) {
        /* 基础全屏：内容铺满 1024×768，不画标题栏/边框/阴影。 */
        blit_window(w);
        return;
    }
    int ox = w->x, oy = w->y;
    int ow = w->w, oh = w->h + HDESK_TITLE_H;
    int sc_win = g_ui_scale_pct > 0 ? g_ui_scale_pct : 100;
    int pox = (int)((long long)ox * sc_win / 100);
    int poy = (int)((long long)oy * sc_win / 100);
    int pow_ = (int)(((long long)(ox + ow) * sc_win + 99) / 100) - pox;
    int poh = (int)(((long long)(oy + oh) * sc_win + 99) / 100) - poy;
    int sh_slot = (int)(w - g_wins);
    if (sh_slot < 0 || sh_slot >= 16) sh_slot = 0;
    int term = win_is_terminal(w);
    if (g_disp_cfg.shadow) {
        soft_shadow_phys(sh_slot, pox, poy, pow_, poh, 10 * sc_win / 100,
                         focused ? 132 : 88);
    }
    if (!term) {
        fill_round_rect(&g_surf, ox - 1, oy - 1, ow + 2, oh + 2, 11,
                        focused ? g_pal.border : g_pal.sideborder);
    }
    if (g_disp_cfg.shadow)
        stroke_round_blend_phys(pox - 2, poy - 2, pow_ + 4, poh + 4,
                                12 * sc_win / 100, 0x00FFFFFFu, 20);
    if (!term) {
        fill_round_rect(&g_surf, ox, oy, ow, oh, 10, g_pal.window);
        uint32_t title = focused ? g_pal.title : g_pal.titleunf;
        fill_round_rect(&g_surf, ox, oy, ow, HDESK_TITLE_H + 12, 10, title);
        hui_fill_rect(&g_surf, ox, oy + HDESK_TITLE_H - 1, ow, 11, title);
        hui_fill_rect(&g_surf, ox + 1, oy + HDESK_TITLE_H - 1, ow - 2, 1,
                      focused ? g_pal.accent : g_pal.sideborder);
    } else {
        /* 终端黑色半透明标题栏（顶角圆角一次合成），中性深色分隔线；正文黑底
         * 半透明由 blit_window 叠到壁纸/下层窗口上。 */
        uint32_t tbg = focused ? 0x000C0C0Cu : 0x00121212u;
        fill_top_round_rect_blend(&g_surf, ox, oy, ow, HDESK_TITLE_H, 10, tbg,
                                  focused ? TERM_TITLE_ALPHA : 214);
        hui_fill_rect(&g_surf, ox + 1, oy + HDESK_TITLE_H - 1, ow - 2, 1,
                      focused ? 0x00333333u : 0x00262626u);
    }
    {
        const char *title = w->title[0] ? w->title : "APP";
        const uint32_t *wico = hs_ico_menu;
        if (!strcmp(title, "TERMINAL")) wico = hs_ico_menu_bar;
        else if (!strcmp(title, "FILES")) wico = hs_ico_home_v2;
        else if (!strcmp(title, "TASKS")) wico = hs_ico_clock;
        else if (!strcmp(title, "SETTINGS")) wico = hs_ico_settings;
        else if (!strcmp(title, "NOTES")) wico = hs_ico_doc_list;
        else if (!strcmp(title, "CALCULATOR")) wico = hs_ico_add;
        else if (!strcmp(title, "EDITOR")) wico = hs_ico_read;
        else if (!strcmp(title, "ABOUT")) wico = hs_ico_person;
        else if (!strcmp(title, "SYSTEM TOOLS")) wico = hs_ico_slider;
        else if (!strcmp(title, "BROWSER")) wico = hs_ico_search;
        uint32_t tc = term ? (focused ? 0x00E8E8E8u : 0x00A0A0A0u)
                           : (focused ? g_pal.text : g_pal.muted);
        hui_icon_bmp(&g_surf, ox + 4, oy + 3, 18, tc, wico);
        hui_draw_text_px(&g_surf, ox + 26, oy + 6, title, 12, tc);
    }

    int rgt = ox + ow;
    int by = oy + 14;
    int hotx = g_cursor_x, hoty = g_cursor_y;
    uint32_t btnbase = term ? 0x001C1C1Cu : g_pal.window;
    uint32_t btnfg = term ? 0x00B8B8B8u : g_pal.text;
    uint32_t btnhot = term ? 0x00343434u : g_pal.btnhot;
    draw_title_button(rgt - 16, by, 0,
        hotx >= rgt - 26 && hotx < rgt - 6 && hoty >= by - 10 && hoty < by + 10,
        btnbase, btnfg, btnhot);
    draw_title_button(rgt - 40, by, 1,
        hotx >= rgt - 50 && hotx < rgt - 30 && hoty >= by - 10 && hoty < by + 10,
        btnbase, btnfg, btnhot);
    draw_title_button(rgt - 64, by, 2,
        hotx >= rgt - 74 && hotx < rgt - 54 && hoty >= by - 10 && hoty < by + 10,
        btnbase, btnfg, btnhot);

    blit_window(w);
}

static void draw_taskbar(void)
{
    if (!g_panel_taskbar) return;
    int n = count_ws_wins();
    if (n <= 0) return;
    int sx, sy, sw, sh, cw;
    taskbar_metrics(&sx, &sy, &sw, &sh, &cw);
    glass_card(6, sx, sy, sw, sh, 16, g_pal.side, g_pal.sideborder, 1);
    int top_idx = top_visible_win();
    for (int i = 0; i < n; i++) {
        int wi = ws_chip_to_idx(i);
        if (wi < 0) continue;
        int bx = sx + 8 + i * (cw + 4), by = sy + 4, bh = sh - 8;
        int focused = (wi == top_idx);
        int hot = in_rect(g_cursor_x, g_cursor_y, bx, by, cw, bh);
        uint32_t fill;
        uint32_t fg;
        if (focused) { fill = g_pal.tile; fg = g_pal.tileglyph; }
        else { fill = hot ? g_pal.btnhot : g_pal.btn; fg = g_wins[wi].minimized ? g_pal.muted : g_pal.sidefg; }
        fill_round_rect(&g_surf, bx, by, cw, bh, 11, fill);
        char t[18];
        int k = 0;
        const char *src = g_wins[wi].title[0] ? g_wins[wi].title : "APP";
        for (; src[k] && k < 14; k++) t[k] = src[k];
        t[k] = 0;
        while (k > 1 && hui_text_width(t, 12) > cw - 8) t[--k] = 0;
        int tw = hui_text_width(t, 12);
        hui_draw_text_px(&g_surf, bx + (cw - tw) / 2, by + 6, t, 12, fg);
    }
}

/* S3e-3: hpdesk hs_dock_render 同源图标 Dock。
 * 隐藏态底部居中 120x6 把手；鼠标进入底部 60 逻辑像素后展开，图标随
 * 指针水平距离放大并底边对齐；背景使用阴影 + 半透明暖色 + 顶部高光。 */
static void draw_dock(void)
{
    if (!g_panel_taskbar || g_dock_count <= 0) return;
    int fw = (int)g_fw, fh = (int)g_fh;
    /* 紧凑屏展开侧栏横向盖住底部把手时，不画被遮住一半的把手/ Dock。 */
    if (g_sidebar_open && sidebar_x() + sidebar_w() > (fw - DOCK_HANDLE_W) / 2) return;
    /* 2026-12-28：把手上移 2px（fh-20..fh-15），与 fh-11 起的工作区点留 3px 间隔，
     * 避免收起的白把手和 9 枚指示点贴成一排“齿状”。 */
    int handle_y = fh - 20;
    if (!dock_visible_now()) {
        /* 紧凑高缩放（<700）任务条与把手带重叠时由任务条代表底部入口，避免叠画；
         * 100% 下任务条贴底到 fh-25，把手/工作区点在下方独立可辨。 */
        if ((int)g_fh < 700 && count_ws_wins() > 0) return;
        int hx = (fw - DOCK_HANDLE_W) / 2;
        if (g_disp_cfg.shadow)
            fill_round_rect_blend(&g_surf, hx + 2, handle_y + 3, DOCK_HANDLE_W,
                                  DOCK_HANDLE_H, 3, 0x000000, 40);
        fill_round_rect_blend(&g_surf, hx, handle_y, DOCK_HANDLE_W, DOCK_HANDLE_H,
                              3, g_pal.window, 224);
        draw_round_outline(&g_surf, hx, handle_y, DOCK_HANDLE_W, DOCK_HANDLE_H,
                           3, g_pal.border);
        fill_round_rect(&g_surf, hx + (DOCK_HANDLE_W - 40) / 2, handle_y + 1,
                        40, DOCK_HANDLE_H - 2, 2, g_pal.accent);
        return;
    }

    int base = dock_effective_icon();
    int spacing = (g_dock_w - g_dock_count * base) / (g_dock_count + 1);
    if (spacing < 0) spacing = 0;
    int max_extra = dock_max_extra(base, spacing);
    int dock_h = g_dock_h + max_extra;
    int dock_y = fh - dock_h - dock_margin_bottom();
    int dock_x = (fw - g_dock_w) / 2;
    int radius = 18;

    glass_panel(7, dock_x, dock_y, g_dock_w, dock_h, radius,
                g_pal.window, 214, g_pal.border, 1);

    int baseline = fh - dock_margin_bottom() - 8;
    for (int i = 0; i < g_dock_count; i++) {
        int cx;
        dock_slot_cx(i, base, spacing, &cx);
        int sz = base + dock_calc_extra(cx, base);
        int ix = cx - sz / 2;
        int iy = baseline - sz;
        fill_round_rect(&g_surf, ix, iy, sz, sz, 10, g_pal.accent);
        draw_round_outline(&g_surf, ix, iy, sz, sz, 10, g_pal.tileglyph);
        int isz = sz * 3 / 4;
        hui_icon_bmp(&g_surf, ix + (sz - isz) / 2, iy + (sz - isz) / 2,
                     isz, g_pal.tileglyph, g_app_icons[g_dock_order[i]]);
    }
}

static int runapp_wrap_lines(char lines[4][128], int maxw)
{
    const char *p = g_ext_err;
    int n = 0;
    while (*p && n < 4) {
        int len = 0;
        lines[n][0] = 0;
        while (*p) {
            char probe[128];
            if (len >= (int)sizeof(lines[n]) - 2) break;
            for (int i = 0; i < len; i++) probe[i] = lines[n][i];
            probe[len] = *p;
            probe[len + 1] = 0;
            if (hui_text_width(probe, 12) > maxw) break;
            lines[n][len++] = *p++;
            lines[n][len] = 0;
        }
        if (*p && len > 0) {
            int cut = -1;
            for (int i = len - 1; i > 0; i--) {
                if (lines[n][i] == ' ') { cut = i; break; }
            }
            if (cut > 0) {
                p -= (len - cut);
                lines[n][cut] = 0;
                while (*p == ' ') p++;
                len = cut;
            }
        }
        if (len <= 0) break;
        n++;
    }
    return n;
}

static void draw_runapp_dialog(void)
{
    if (!g_ext_err[0]) return;
    int dx, dy, dw, dh;
    runapp_dialog_geom(&dx, &dy, &dw, &dh);
    /* 模态遮罩，避免背景内容干扰阅读。 */
    fill_round_rect_blend(&g_surf, 0, 0, (int)g_fw, (int)g_fh, 0, 0x000000, 92);
    draw_card(dx, dy, dw, dh, 16, g_pal.window, g_pal.border, 1);

    /* 错误标记 + 标题 */
    fill_circle(&g_surf, dx + 34, dy + 35, 13, g_pal.err);
    hui_draw_text_px(&g_surf, dx + 31, dy + 26, "!", 18, 0x00FFFFFFu);
    hui_draw_text_px(&g_surf, dx + 58, dy + 25, "LAUNCH FAILED", 16, g_pal.err);
    hui_fill_rect(&g_surf, dx + 24, dy + 62, dw - 48, 1, g_pal.border);

    /* 错误正文自动换行（最多 4 行） */
    char lines[4][128];
    int nl = runapp_wrap_lines(lines, dw - 56);
    for (int i = 0; i < nl; i++)
        hui_draw_text_px(&g_surf, dx + 28, dy + 78 + i * 21, lines[i], 12, g_pal.text);

    /* OK 按钮 + 键盘提示 */
    int bx = dx + dw - 28 - ERR_OK_W;
    int by = dy + dh - 26 - ERR_OK_H;
    int hot = in_rect(g_cursor_x, g_cursor_y, bx, by, ERR_OK_W, ERR_OK_H);
    fill_round_rect(&g_surf, bx, by, ERR_OK_W, ERR_OK_H, 10,
                    hot ? g_pal.tilehot : g_pal.tile);
    int tw = hui_text_width("OK", 14);
    hui_draw_text_px(&g_surf, bx + (ERR_OK_W - tw) / 2, by + 11, "OK", 14, g_pal.tileglyph);
    hui_draw_text_px(&g_surf, dx + 28, by + 12, "ENTER / ESC", 11, g_pal.muted);
}

/* hpdesk 同源 Xcursor 箭头（/usr/share/cursors/default.xcur）；
 * 解析失败时退回旧的十字准星，保证桌面始终有指针。 */
static struct {
    uint32_t px[48 * 48];
    int w, h, hx, hy, ready;
} g_xcur;

static uint32_t xcur_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void cursor_load_xcursor(void)
{
    static uint8_t buf[32 * 1024];
    int fd = open("/usr/share/cursors/default.xcur", 0);
    if (fd < 0) return;
    int n = (int)read(fd, buf, sizeof(buf));
    close(fd);
    if (n < 16 || !(buf[0] == 'X' && buf[1] == 'c' && buf[2] == 'u' && buf[3] == 'r'))
        return;
    uint32_t ntoc = xcur_rd32(buf + 12);
    if (ntoc == 0 || ntoc > 256 || 16u + ntoc * 12u > (uint32_t)n) return;
    uint32_t want = 24, best_d = 0xFFFFFFFFu, best_pos = 0, best_nom = 0;
    for (uint32_t i = 0; i < ntoc; i++) {
        const uint8_t *t = buf + 16 + i * 12;
        uint32_t type = xcur_rd32(t), sub = xcur_rd32(t + 4), pos = xcur_rd32(t + 8);
        if (type != 0xFFFD0002u || pos + 36u > (uint32_t)n) continue;
        uint32_t d = sub > want ? sub - want : want - sub;
        if (d < best_d) { best_d = d; best_pos = pos; best_nom = sub; }
    }
    if (!best_nom) return;
    const uint8_t *c = buf + best_pos;
    uint32_t w = xcur_rd32(c + 16), h = xcur_rd32(c + 20);
    uint32_t xh = xcur_rd32(c + 24), yh = xcur_rd32(c + 28);
    if (xcur_rd32(c) != 36u || w == 0 || h == 0 || w > 48 || h > 48) return;
    if (best_pos + 36u + w * h * 4u > (uint32_t)n) return;
    const uint8_t *p = c + 36;
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++)
            g_xcur.px[j * w + i] = xcur_rd32(p + 4u * (j * w + i));
    g_xcur.w = (int)w; g_xcur.h = (int)h;
    g_xcur.hx = xh < w ? (int)xh : (int)(w / 2);
    g_xcur.hy = yh < h ? (int)yh : (int)(h / 2);
    g_xcur.ready = 1;
    printf("[DESK-SHELL] cursor=xcur %dx%d hot=(%d,%d)\n",
           g_xcur.w, g_xcur.h, g_xcur.hx, g_xcur.hy);
}

static void draw_cursor(void)
{
    if (g_cursor_x <= 0 && g_cursor_y <= 0) return;
    if (g_cursor_x < 0 || g_cursor_y < 0) return;
    int sc = g_ui_scale_pct;
    int pcx = (int)((long long)g_cursor_x * sc / 100);
    int pcy = (int)((long long)g_cursor_y * sc / 100);
    if (g_disp_cfg.cursor_theme == 1) {
        hui_cursor_modern_draw(&g_fb_surf, pcx, pcy, sc);
        return;
    }
    if (g_xcur.ready) {
        int cw = g_xcur.w * sc / 100; if (cw < 1) cw = 1;
        int ch = g_xcur.h * sc / 100; if (ch < 1) ch = 1;
        int hx = g_xcur.hx * sc / 100, hy = g_xcur.hy * sc / 100;
        int ox = pcx - hx, oy = pcy - hy;
        for (int j = 0; j < ch; j++) {
            int y = oy + j;
            if (y < 0 || y >= g_ph) continue;
            int sj = j * g_xcur.h / ch;
            for (int i = 0; i < cw; i++) {
                int x = ox + i;
                if (x < 0 || x >= g_pw) continue;
                int si = i * g_xcur.w / cw;
                uint32_t p = g_xcur.px[sj * g_xcur.w + si];
                int a = (int)(p >> 24);
                if (!a) continue;
                uint32_t *d = &g_fb_surf.px[y * g_fb_surf.stride + x];
                *d = a >= 255 ? (p & 0xFFFFFFu) : blend_rgb(*d, p & 0xFFFFFFu, a);
            }
        }
        return;
    }
    int x = g_cursor_x, y = g_cursor_y;
    for (int yy = 0; yy < 10; yy++) {
        for (int xx = 0; xx < 10; xx++) {
            int border = (xx == 0 || xx == 9 || yy == 0 || yy == 9);
            int cross = (xx == 4 || xx == 5 || yy == 4 || yy == 5);
            uint32_t c = border ? HUI_COLOR_CURSOR :
                         (cross ? HUI_COLOR_CURSOR2 : HUI_COLOR_CURSOR);
            hui_fill_rect(&g_surf, x + xx + 1, y + yy + 1, 1, 1, c);
        }
    }
}

static void draw_snap_preview(void)
{
    if (!g_snap_preview || g_drag_id <= 0) return;
    int x, y, w, h;
    snap_rect(g_snap_preview, &x, &y, &w, &h);
    fill_round_rect_blend(&g_surf, x, y, w, h + HDESK_TITLE_H, 10,
                          hp_accent(), 46);
    draw_round_outline(&g_surf, x, y, w, h + HDESK_TITLE_H, 10, hp_accent());
}

static void draw_ctx_menu(void)
{
    ctx_menu_t *c = &g_ctx;
    if (!c->open) return;
    draw_card(c->x, c->y, c->w, c->h, 8, g_pal.side, g_pal.sideborder, 1);
    int hv = c->hover;
    if (g_cursor_x >= 0 && g_cursor_y >= 0) {
        int mh = ctx_item_at(g_cursor_x, g_cursor_y);
        if (mh >= 0) hv = mh;
    }
    for (int i = 0; i < c->n; i++) {
        int iy = c->y + 4 + i * 26;
        int hot = (i == hv);
        if (hot)
            fill_round_rect(&g_surf, c->x + 4, iy + 1, c->w - 8, 24, 5,
                            g_pal.tilehot);
        hui_draw_text_px(&g_surf, c->x + 14, iy + 5, c->labels[i], 13,
                         hot ? g_pal.tileglyph : g_pal.sidefg);
    }
}

static void draw_switcher(void)
{
    if (!g_sw_open) return;
    fill_round_rect_blend(&g_surf, 0, 0, (int)g_fw, (int)g_fh, 0, 0x000000, 120);
    int cols = g_sw_n <= 4 ? (g_sw_n > 0 ? g_sw_n : 1) : 4;
    int rows = (g_sw_n + cols - 1) / (cols > 0 ? cols : 1);
    int ch = 64, gap = 12;
    int total_h = rows * ch + (rows - 1) * gap;
    int y0 = ((int)g_fh - total_h) / 2 - 12;
    for (int i = 0; i < g_sw_n; i++) {
        int idx = g_sw_idx[i];
        if (idx < 0 || idx >= g_nwin) continue;
        shell_win_t *w = &g_wins[idx];
        int cx, cy, dw, dh;
        switcher_card_rect(i, &cx, &cy, &dw, &dh);
        int sel = (i == g_sw_sel);
        draw_card(cx, cy, dw, dh, 12,
                  sel ? g_pal.tile : g_pal.side,
                  sel ? hp_accent() : g_pal.sideborder, 1);
        char t[20];
        int k = 0;
        const char *src = w->title[0] ? w->title : "APP";
        for (; src[k] && k < 15; k++) t[k] = src[k];
        t[k] = 0;
        while (k > 1 && hui_text_width(t, 13) > dw - 24) t[--k] = 0;
        uint32_t fg = sel ? g_pal.tileglyph : g_pal.sidefg;
        hui_draw_text_px(&g_surf, cx + 12, cy + 16, t, 13, fg);
        char sub[32];
        int p2 = 0;
        sub[p2++] = 'W'; sub[p2++] = 'I'; sub[p2++] = 'N'; sub[p2++] = ' ';
        int id = w->win_id;
        char d[8]; int dn = 0;
        if (id == 0) d[dn++] = '0';
        while (id > 0 && dn < 7) { d[dn++] = (char)('0' + id % 10); id /= 10; }
        for (int q = dn - 1; q >= 0 && p2 < 28; q--) sub[p2++] = d[q];
        if (w->minimized) {
            const char *m = "  MIN";
            for (int q = 0; m[q] && p2 < 30; q++) sub[p2++] = m[q];
        } else if (w->fullscreen) {
            const char *m = "  FULL";
            for (int q = 0; m[q] && p2 < 30; q++) sub[p2++] = m[q];
        }
        sub[p2] = 0;
        hui_draw_text_px(&g_surf, cx + 12, cy + 39, sub, 11,
                         sel ? g_pal.tileglyph : g_pal.muted);
    }
    const char *foot = "F1 / TAB: NEXT   ENTER: SWITCH   ESC: CANCEL";
    int fw = hui_text_width(foot, 11);
    hui_draw_text_px(&g_surf, ((int)g_fw - fw) / 2, y0 + total_h + 16,
                     foot, 11, 0x00E8E2D4u);
}

static void draw_bottom_indicator(void)
{
    if (!g_panel_wsdots) return;
    /* S2e：9 工作区胶囊指示条，当前工作区加宽并使用强调色。 */
    for (int i = 0; i < NUM_WS; i++) {
        int x, y, w, h;
        ws_dot_rect(i, &x, &y, &w, &h);
        int hot = in_rect(g_cursor_x, g_cursor_y, x - 4, y - 6, w + 8, h + 12);
        uint32_t col;
        if (i == g_ws) col = hp_accent();
        else col = hot ? g_pal.tile : g_pal.muted;
        fill_round_rect(&g_surf, x, y, w, h, 3, col);
    }
}

/* ===================== S3b: 锁屏 / 登录 ===================== */
static void auth_refresh_status(void)
{
    g_auth_status_ok = 0;
    for (unsigned i = 0; i < sizeof(g_auth_status); i++) ((uint8_t *)&g_auth_status)[i] = 0;
    int64_t r = syscall2(SYS_AUTH, HEPU_AUTH_CMD_STATUS,
                         (uint64_t)(uintptr_t)&g_auth_status);
    if (r == 0 && g_auth_status.abi == HEPU_AUTH_ABI) g_auth_status_ok = 1;
}

/* S3b-3: 登录账户列表 = /account.conf 机主 + /users.conf 附加本地账户。 */
static void auth_refresh_accounts(void)
{
    g_auth_list_ok = 0;
    for (unsigned i = 0; i < sizeof(g_auth_list); i++) ((uint8_t *)&g_auth_list)[i] = 0;
    int64_t r = syscall2(SYS_AUTH, HEPU_AUTH_CMD_LIST,
                         (uint64_t)(uintptr_t)&g_auth_list);
    if (r == 0 && g_auth_list.abi == HEPU_AUTH_ABI) {
        if (g_auth_list.count > HEPU_AUTH_MAX_ACCOUNTS)
            g_auth_list.count = HEPU_AUTH_MAX_ACCOUNTS;
        g_auth_list_ok = 1;
    }
    /* 兼容兜底：若 LIST 不可用但 STATUS 已配置，至少保留机主一项。 */
    if ((!g_auth_list_ok || g_auth_list.count == 0) &&
        g_auth_status_ok && g_auth_status.configured) {
        for (unsigned i = 0; i < sizeof(g_auth_list); i++) ((uint8_t *)&g_auth_list)[i] = 0;
        g_auth_list.abi = HEPU_AUTH_ABI;
        g_auth_list.count = 1;
        for (int i = 0; i < 31 && g_auth_status.user[i]; i++)
            g_auth_list.accounts[0].name[i] = g_auth_status.user[i];
        g_auth_list.accounts[0].role = g_auth_status.role;
        g_auth_list.accounts[0].owner = 1;
        g_auth_list_ok = 1;
    }
}

static int lock_acct_count(void)
{
    if (g_auth_list_ok) return (int)g_auth_list.count;
    return (g_auth_status_ok && g_auth_status.configured) ? 1 : 0;
}

static const char *lock_acct_name(int idx)
{
    if (g_auth_list_ok && idx >= 0 && idx < (int)g_auth_list.count &&
        g_auth_list.accounts[idx].name[0])
        return g_auth_list.accounts[idx].name;
    if (g_auth_status.user[0]) return g_auth_status.user;
    return "user";
}

static int lock_acct_is_owner(int idx)
{
    if (g_auth_list_ok && idx >= 0 && idx < (int)g_auth_list.count)
        return g_auth_list.accounts[idx].owner ? 1 : 0;
    return 1;
}

static void lock_select_current_account(void)
{
    int n = lock_acct_count();
    if (n <= 0) { g_login_acct_idx = 0; return; }
    const char *cur = g_auth_status.user;
    if (g_auth_list_ok && cur && cur[0]) {
        for (int i = 0; i < n; i++) {
            if (strcmp(g_auth_list.accounts[i].name, cur) == 0) {
                g_login_acct_idx = i;
                return;
            }
        }
    }
    if (g_login_acct_idx < 0 || g_login_acct_idx >= n) g_login_acct_idx = 0;
}

static void lock_cycle_account(int dir)
{
    int n = lock_acct_count();
    if (n <= 1) return;
    int idx = g_login_acct_idx + (dir >= 0 ? 1 : n - 1);
    idx %= n;
    if (idx < 0) idx += n;
    g_login_acct_idx = idx;
    g_login_pw_len = 0;
    g_login_pw[0] = 0;
    g_login_err = 0;
    printf("[LOCK] login account -> %s\n", lock_acct_name(g_login_acct_idx));
}

/* 读取 /etc/hepushell/config.hsqml 的 UI.skip_oobe（与 hpdesk 同名开关）。
 * 文件缺失或解析失败默认 0（未配置账户时进入首启向导）。 */
static int oobe_config_skip(void)
{
    int fd = open("/etc/hepushell/config.hsqml", 0);
    if (fd < 0) return 0;
    char buf[2048];
    int n = 0;
    while (n < (int)sizeof(buf) - 1) {
        int r = read(fd, buf + n, (size_t)(sizeof(buf) - 1 - n));
        if (r <= 0) break;
        n += r;
    }
    close(fd);
    buf[n] = '\0';
    for (int i = 0; i + 10 < n; i++) {
        if (buf[i] != 's' || buf[i + 1] != 'k' || buf[i + 2] != 'i' ||
            buf[i + 3] != 'p' || buf[i + 4] != '_' || buf[i + 5] != 'o' ||
            buf[i + 6] != 'o' || buf[i + 7] != 'b' || buf[i + 8] != 'e')
            continue;
        int j = i + 9;
        while (j < n && (buf[j] == ' ' || buf[j] == '\t')) j++;
        if (j >= n || buf[j] != ':') continue;
        j++;
        while (j < n && (buf[j] == ' ' || buf[j] == '\t')) j++;
        if (j < n && buf[j] == '1') return 1;
        if (j < n && buf[j] == '0') return 0;
    }
    return 0;
}

/* P1-1: 冷启锁屏开关（hpdesk lock_cfg_disabled 同源）：
 * 1) /proc/cmdline 含 hepu.lock=0（内核 bootopts_lock_disabled 同规则）
 * 2) /system.conf 含 lock=0（任意位置子串，与 hpdesk 一致）
 * 仅决定默认进桌面后的开机锁屏；OOBE 首启向导优先，不抢占。 */
static int lock_buf_has(const char *s, int n, const char *needle)
{
    int k = 0;
    while (needle[k]) k++;
    if (k <= 0 || n < k) return 0;
    for (int i = 0; i + k <= n; i++) {
        int j = 0;
        while (j < k && s[i + j] == needle[j]) j++;
        if (j == k) return 1;
    }
    return 0;
}

static int lock_boot_cfg_disabled(void)
{
    char buf[512];
    int fd = open("/proc/cmdline", 0);
    if (fd >= 0) {
        int n = read(fd, buf, (size_t)(sizeof(buf) - 1));
        close(fd);
        if (n > 0 && lock_buf_has(buf, n, "hepu.lock=0")) {
            printf("[LOCK] boot lock disabled by /proc/cmdline (hepu.lock=0)\n");
            return 1;
        }
    }
    fd = open("/system.conf", 0);
    if (fd >= 0) {
        int n = read(fd, buf, (size_t)(sizeof(buf) - 1));
        close(fd);
        if (n > 0 && lock_buf_has(buf, n, "lock=0")) {
            printf("[LOCK] boot lock disabled by /system.conf (lock=0)\n");
            return 1;
        }
    }
    return 0;
}

static void oobe_poll_completed(void)
{
    if (!oobe_ui_take_completed()) return;
    auth_refresh_status();
    printf("[DESK-SHELL] auth status=%s user=%s role=%d (oobe)\n",
           g_auth_status_ok && g_auth_status.configured ? "configured" : "none",
           g_auth_status.user[0] ? g_auth_status.user : "-",
           (int)g_auth_status.role);
    g_redraw = 1;
    notif_push("Hepu OS", "Desktop ready - live status connected", 0);
}

static int lock_sx(int v) { return (int)((int64_t)v * (int)g_fw / 1024); }
static int lock_sy(int v) { return (int)((int64_t)v * (int)g_fh / 768); }

/* S3c-2c: 锁屏登录页按逻辑视口排布；高倍率（逻辑屏 < 480 高）切紧凑列，
 * 避免固定坐标使头像/输入框/解锁按钮重叠，也保证点击命中与绘制同源。 */
typedef struct {
    int brand_y, avatar_top, avatar_d, user_y;
    int input_x, input_y, input_w, input_h;
    int unlock_x, unlock_y, unlock_w, unlock_h;
    int esc_y, err_y;
} lock_login_layout_t;

static void lock_login_layout(lock_login_layout_t *L)
{
    int fw = (int)g_fw, fh = (int)g_fh;
    int compact = fh < 480;
    if (!compact) {
        L->avatar_top = lock_sy(180);
        L->avatar_d = 96;
        L->brand_y = L->avatar_top - lock_sy(28);
        L->user_y = L->avatar_top + L->avatar_d + lock_sy(20);
        L->input_w = lock_sx(240);
        L->input_h = lock_sy(36);
        L->input_y = L->user_y + 28;
        L->unlock_w = lock_sx(100);
        L->unlock_h = lock_sy(32);
        L->unlock_y = L->input_y + L->input_h + lock_sy(16);
        L->esc_y = L->unlock_y + L->unlock_h + lock_sy(14);
        L->err_y = L->esc_y + lock_sy(24);
    } else {
        L->avatar_top = 46;
        L->avatar_d = 64;
        L->brand_y = 12;
        L->user_y = L->avatar_top + L->avatar_d + 8;
        L->input_w = lock_sx(240);
        if (L->input_w < 120) L->input_w = 120;
        L->input_h = 30;
        L->input_y = L->user_y + 26;
        L->unlock_w = lock_sx(100);
        if (L->unlock_w < 60) L->unlock_w = 60;
        L->unlock_h = 30;
        L->unlock_y = L->input_y + L->input_h + 12;
        L->esc_y = L->unlock_y + L->unlock_h + 10;
        L->err_y = L->esc_y + 20;
    }
    L->input_x = fw / 2 - L->input_w / 2;
    L->unlock_x = fw / 2 - L->unlock_w / 2;
}

/* hpdesk 0.69.3 纸面锁屏/登录背景（#DADAD2）；不是把桌面快照压成暗玻璃，
 * 也不套居中卡片。锁屏只有品牌字标、大时钟、日期、提示与版本号。 */
static void lock_draw_paper(hui_surf_t *surf)
{
    hui_fill_rect(surf, 0, 0, surf ? surf->w : (int)g_fw,
                  surf ? surf->h : (int)g_fh, 0x00DADAD2u);
}

static void lock_unlock_rect(int *out_x, int *out_y, int *out_w, int *out_h)
{
    lock_login_layout_t L;
    lock_login_layout(&L);
    *out_x = L.unlock_x;
    *out_y = L.unlock_y;
    *out_w = L.unlock_w;
    *out_h = L.unlock_h;
}

static void lock_vkb_geom(int *out_x, int *out_y, int *out_w, int *out_h)
{
    *out_w = lock_sx(640);
    *out_h = lock_sy(4 * 38 + 10);
    *out_x = (int)g_fw / 2 - *out_w / 2;
    *out_y = (int)g_fh - *out_h - lock_sy(16);
}

static void lock_vkb_key_rect(int r, int c, int *kx, int *ky, int *kw, int *kh)
{
    static const int row_n[4] = {10, 10, 9, 7};
    int bx, by, bw, bh;
    lock_vkb_geom(&bx, &by, &bw, &bh);
    int n = row_n[r];
    int key_w = (bw - (n - 1) * lock_sx(4)) / n;
    int row_x = bx + (bw - (n * key_w + (n - 1) * lock_sx(4))) / 2;
    *kx = row_x + c * (key_w + lock_sx(4));
    *ky = by + r * lock_sy(38);
    *kw = key_w;
    *kh = lock_sy(32);
}

static void lock_vkb_del_rect(int *kx, int *ky, int *kw, int *kh)
{
    int bx, by, bw, bh;
    lock_vkb_geom(&bx, &by, &bw, &bh);
    *kw = lock_sx(76);
    *kx = bx + bw - *kw;
    *ky = by + 3 * lock_sy(38);
    *kh = lock_sy(32);
}

static void lock_vkb_append(char ch)
{
    if (g_login_pw_len < 55) {
        g_login_pw[g_login_pw_len++] = ch;
        g_login_pw[g_login_pw_len] = 0;
        g_login_err = 0;
    }
}

/* S3b-5: 锁屏揭示/解锁淡出动画（hpdesk hs_lock_anim 320ms 基线）
 *   - lock->login：0→100 交叉淡入（旧锁屏层↔登录层）；
 *   - unlock：100→0 将登录/锁屏快照按 alpha 盖在完整桌面上淡出，期间吞掉输入。
 * 快照缓冲从用户 brk 堆按需分配（屏幕分辨率×4 字节），不占 ELF BSS。 */
static int g_lock_from = 1;
static int g_lock_reveal = 0;
static int g_lock_target = 0;
static int g_lock_anim_from = 0;
static int g_lock_anim_target = 0;
static int g_lock_anim_active = 0;
static int g_lock_fade_mid_logged = 0;
static uint64_t g_lock_anim_t0 = 0;
static uint32_t *g_lock_buf = 0;
static int g_lock_buf_w = 0, g_lock_buf_h = 0;
static int g_lock_buf_cap_px = 0;   /* S3c-2b: 一次按最大模式分配，分辨率来回切复用 */
static void draw_lock_layer(hui_surf_t *surf, int state);

static uint64_t lock_now_ms(void)
{
    typedef struct { uint64_t sec, nsec; } lock_ts_t;
    lock_ts_t ts;
    ts.sec = 0; ts.nsec = 0;
    int64_t r = (int64_t)syscall2(SYS_LNX64_CLOCK_GETTIME, 1, (uint64_t)(uintptr_t)&ts);
    if (r == 0) return ts.sec * 1000ULL + ts.nsec / 1000000ULL;
    return (uint64_t)g_loop_ticks * 10ULL;
}

static hui_surf_t lock_buf_surf(void)
{
    hui_surf_t t;
    memset(&t, 0, sizeof(t));
    int fw = (int)g_fw, fh = (int)g_fh;
    int sc = g_ui_scale_pct;
    int pw = (int)((long long)fw * sc / 100);
    int ph = (int)((long long)fh * sc / 100);
    int need = pw * ph;
    int cap = g_surf_ceil_w * g_surf_ceil_h;
    if (cap < need) cap = need;
    if (!g_lock_buf || g_lock_buf_cap_px < need) {
        uint64_t cur = (uint64_t)syscall1(SYS_BRK, 0);
        uint64_t base = (cur + 4095ULL) & ~4095ULL;
        uint64_t end = base + (uint64_t)cap * 4ULL + 4096ULL;
        uint64_t nb = (uint64_t)syscall1(SYS_BRK, end);
        if ((int64_t)nb < 0 || nb < end) {
            g_lock_buf = 0; g_lock_buf_w = 0; g_lock_buf_h = 0;
            g_lock_buf_cap_px = 0;
            return t;
        }
        g_lock_buf = (uint32_t *)(uintptr_t)base;
        g_lock_buf_cap_px = cap;
        printf("[DESK-SHELL] lock buffer alloc cap=%dx%d px=%d\n",
               g_surf_ceil_w, g_surf_ceil_h, cap);
    }
    g_lock_buf_w = fw; g_lock_buf_h = fh;
    t.px = g_lock_buf; t.w = fw; t.h = fh; t.stride = pw;
    t.ui_scale_pct = sc;
    return t;
}

static void lock_blend_surf(hui_surf_t *dst, const hui_surf_t *src, int alpha)
{
    if (!dst || !dst->px || !src || !src->px || alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    int sc = dst->ui_scale_pct > 0 ? dst->ui_scale_pct : g_ui_scale_pct;
    int dw = (int)((long long)dst->w * sc / 100);
    int dh = (int)((long long)dst->h * sc / 100);
    int sw = (int)((long long)src->w * sc / 100);
    int sh = (int)((long long)src->h * sc / 100);
    for (int y = 0; y < dh && y < sh; y++) {
        uint32_t *drow = dst->px + (uint32_t)y * (uint32_t)dst->stride;
        const uint32_t *srow = src->px + (uint32_t)y * (uint32_t)src->stride;
        if (alpha >= 255) {
            for (int x = 0; x < dw && x < sw; x++) drow[x] = srow[x] & 0xFFFFFFu;
            continue;
        }
        for (int x = 0; x < dw && x < sw; x++)
            drow[x] = blend_rgb(drow[x], srow[x], alpha);
    }
}

static void lock_anim_begin(int from, int to)
{
    g_lock_reveal = from;
    g_lock_anim_from = from;
    g_lock_target = to;
    g_lock_anim_target = to;
    g_lock_anim_t0 = lock_now_ms();
    g_lock_anim_active = 1;
    g_lock_fade_mid_logged = 0;
    g_redraw = 1;
}

static void lock_reset_anim(void)
{
    g_lock_anim_active = 0;
    g_lock_reveal = 0;
    g_lock_target = 0;
}

static void lock_anim_tick(void)
{
    if (!g_lock_anim_active) return;
    uint64_t now = lock_now_ms();
    uint64_t el = now > g_lock_anim_t0 ? now - g_lock_anim_t0 : 0;
    const uint64_t span = 320ULL;
    int t;
    if (el >= span) t = g_lock_anim_target;
    else t = g_lock_anim_from + (int)((int64_t)(g_lock_anim_target - g_lock_anim_from) *
                                       (int64_t)el / (int64_t)span);
    if (g_locked == 3 && !g_lock_fade_mid_logged && t <= 52) {
        g_lock_fade_mid_logged = 1;
        printf("[LOCK] fade mid (desktop 52%% visible)\n");
        g_redraw = 1;
    }
    if (t != g_lock_reveal) {
        g_lock_reveal = t;
        g_redraw = 1;
    }
    if (t == g_lock_anim_target) {
        g_lock_anim_active = 0;
        if (g_locked == 2 && g_lock_anim_target == 100) {
            printf("[LOCK] reveal done (login ui)\n");
        } else if (g_locked == 3 && g_lock_anim_target == 0) {
            int frm = g_lock_from;
            g_locked = 0;
            g_lock_reveal = 0;
            g_lock_target = 0;
            g_login_pw_len = 0;
            g_login_pw[0] = 0;
            g_login_err = 0;
            g_vkb_visible = 0;
            g_redraw = 1;
            printf("[LOCK] state: %s -> desktop (unlock fade done)\n",
                   frm == 2 ? "login" : "lock");
        }
    }
}

static void lock_unlock(void)
{
    int frm = (g_locked == 2) ? 2 : 1;
    const char *from = (frm == 2) ? "login" : "lock";
    /* 冻结当前锁屏/登录整层为快照，随后 320ms 淡出露出桌面。 */
    hui_surf_t snap = lock_buf_surf();
    if (snap.px) draw_lock_layer(&snap, frm);
    g_lock_from = frm;
    g_locked = 3;
    lock_anim_begin(100, 0);
    g_login_pw_len = 0;
    g_login_pw[0] = 0;
    g_login_err = 0;
    g_vkb_visible = 0;
    ime_reset_all();
    printf("[LOCK] state: %s -> unlocking (fade)\n", from);
}

static void lock_begin_login(const char *via)
{
    if (!g_auth_status_ok) auth_refresh_status();
    auth_refresh_accounts();
    lock_select_current_account();
    if (lock_acct_count() <= 0) {
        printf("[LOCK] state: lock -> unlocking (no password, %s)\n", via ? via : "click");
        lock_unlock();
        return;
    }
    g_locked = 2;
    g_login_pw_len = 0;
    g_login_pw[0] = 0;
    g_login_err = 0;
    g_vkb_visible = 0;
    lock_anim_begin(0, 100);
    printf("[LOCK] state: lock -> login (%s) accounts=%d user=%s\n",
           via ? via : "click", lock_acct_count(), lock_acct_name(g_login_acct_idx));
}

static void lock_submit(void)
{
    if (!g_auth_status_ok) auth_refresh_status();
    if (!g_auth_list_ok) auth_refresh_accounts();
    int n = lock_acct_count();
    if (n <= 0) { lock_unlock(); return; }
    if (g_login_acct_idx < 0 || g_login_acct_idx >= n) g_login_acct_idx = 0;
    const char *user = lock_acct_name(g_login_acct_idx);
    int owner = lock_acct_is_owner(g_login_acct_idx);
    if (g_login_pw_len <= 0) { g_login_err = 1; return; }
    hepu_auth_login_t req;
    for (unsigned i = 0; i < sizeof(req); i++) ((uint8_t *)&req)[i] = 0;
    req.abi = HEPU_AUTH_ABI;
    for (int i = 0; i < 31 && user[i]; i++) req.name[i] = user[i];
    for (int i = 0; i < 55 && g_login_pw[i]; i++) req.pass[i] = g_login_pw[i];
    int64_t ok = syscall2(SYS_AUTH, HEPU_AUTH_CMD_LOGIN,
                          (uint64_t)(uintptr_t)&req);
    if (ok == 1) {
        auth_refresh_status();
        printf("[LOCK] auth ok user=%s (%s), starting unlock\n",
               lock_acct_name(g_login_acct_idx), owner ? "owner" : "local");
        g_login_pw_len = 0;
        g_login_pw[0] = 0;
        lock_unlock();
    } else {
        printf("[LOCK] login: auth failed user=%s\n", user);
        g_login_err = 1;
        g_login_pw_len = 0;
        g_login_pw[0] = 0;
    }
}

static void lock_enter(void)
{
    if (g_locked) return;
    /* 锁屏盖住桌面时立刻复位灵动岛，解锁后不带着展开态残留。 */
    g_island_expanded = 0;
    g_island_t = 0;
    g_island_target = 0;
    lock_reset_anim();
    g_locked = 1;
    g_login_pw_len = 0;
    g_login_pw[0] = 0;
    g_login_err = 0;
    g_vkb_visible = 0;
    ime_reset_all();
    if (!g_auth_status_ok) auth_refresh_status();
    printf("[LOCK] state: desktop -> lock (paper)\n");
    lock_log_clock();
}

static int lock_handle_key(int code)
{
    if (g_locked == 3) return 1; /* 解锁淡出期间吞掉输入 */
    if (g_locked == 1) {
        if (code == '\n' || code == '\r' || code == 32 || code == 27) {
            lock_begin_login("key");
        }
        return 1;
    }
    if (g_locked == 2) {
        if (code == '\t' || code == 0x0F) {
            lock_cycle_account(1);
            return 1;
        }
        if (code == 0x92 || code == 0x93) {
            lock_cycle_account(code == 0x92 ? -1 : 1);
            return 1;
        }
        if (code == 27) {
            lock_reset_anim();
            g_locked = 1;
            g_login_pw_len = 0;
            g_login_pw[0] = 0;
            g_login_err = 0;
            g_vkb_visible = 0;
            printf("[LOCK] state: login -> lock (back)\n");
            return 1;
        }
        if (code == '\n' || code == '\r') {
            lock_submit();
            return 1;
        }
        if (code == 8 || code == 127 || code == 0x0E) {
            if (g_login_pw_len > 0) g_login_pw[--g_login_pw_len] = 0;
            g_login_err = 0;
            return 1;
        }
        if (code >= 32 && code < 127 && g_login_pw_len < 55) {
            g_login_pw[g_login_pw_len++] = (char)code;
            g_login_pw[g_login_pw_len] = 0;
            g_login_err = 0;
        }
        return 1;
    }
    return 0;
}

static int lock_handle_mouse(int x, int y, int down, int up)
{
    (void)up;
    if (g_locked == 3) return 1; /* 解锁淡出期间不穿透到桌面 */
    if (!down) return 1;
    if (g_locked == 1) {
        lock_begin_login("click");
        return 1;
    }
    if (g_locked == 2) {
        /* 虚拟键盘键优先于底部按钮命中（与 hpdesk 顺序一致）。 */
        if (g_vkb_visible) {
            int bx, by, bw, bh;
            lock_vkb_geom(&bx, &by, &bw, &bh);
            if (x >= bx && x < bx + bw && y >= by && y < by + bh) {
                int dx, dy, dw, dh;
                lock_vkb_del_rect(&dx, &dy, &dw, &dh);
                if (x >= dx && x < dx + dw && y >= dy && y < dy + dh) {
                    if (g_login_pw_len > 0) g_login_pw[--g_login_pw_len] = 0;
                    g_login_err = 0;
                    return 1;
                }
                static const char *vkb_rows[4] = {
                    "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"
                };
                static const int row_n[4] = {10, 10, 9, 7};
                for (int r = 0; r < 4; r++) {
                    for (int c = 0; c < row_n[r]; c++) {
                        int kx, ky, kw, kh;
                        lock_vkb_key_rect(r, c, &kx, &ky, &kw, &kh);
                        if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) {
                            lock_vkb_append(vkb_rows[r][c]);
                            return 1;
                        }
                    }
                }
                return 1;
            }
        }
        /* 右下角 VKB / PWR 按钮 */
        int vx = (int)g_fw - lock_sx(200);
        int vy = (int)g_fh - lock_sy(120);
        if (x >= vx && x < vx + lock_sx(88) && y >= vy && y < vy + lock_sy(34)) {
            g_vkb_visible = !g_vkb_visible;
            return 1;
        }
        int px = vx + lock_sx(104);
        if (x >= px && x < px + lock_sx(88) && y >= vy && y < vy + lock_sy(34)) {
            printf("[LOCK] power action=shutdown\n");
            int64_t r = syscall1(SYS_POWER_ACTION, HEPU_POWER_ACTION_SHUTDOWN);
            if (r < 0) printf("[LOCK] power shutdown FAIL rc=%d\n", (int)r);
            return 1;
        }
        /* 用户名区域：多账户时点击循环切换（与 hpdesk 一致，Tab 亦可）。 */
        if (lock_acct_count() > 1) {
            lock_login_layout_t L;
            lock_login_layout(&L);
            int cx = (int)g_fw / 2;
            int ny = L.user_y - 4;
            if (x >= cx - lock_sx(150) && x < cx + lock_sx(150) &&
                y >= ny && y < ny + lock_sy(52)) {
                lock_cycle_account(1);
                return 1;
            }
        }
        int bx, by, bw, bh;
        lock_unlock_rect(&bx, &by, &bw, &bh);
        if (x >= bx && x < bx + bw && y >= by && y < by + bh) lock_submit();
    }
    return 1;
}

static void draw_lock_layer(hui_surf_t *surf, int state)
{
    (void)0;
    lock_draw_paper(surf);
    int fw = (int)g_fw, fh = (int)g_fh;
    uint32_t fg = 0x003D3226u;
    uint32_t accent = 0x00C9A96Eu;
    uint32_t muted = 0x008A7A66u;
    if (!g_auth_status_ok) auth_refresh_status();

    if (state == 1) {
        char tb[8], date[64];
        clock_hhmm(tb);
        clock_date(date, sizeof(date));
        hui_draw_text_center_px(surf, 0, lock_sy(144), fw, "HEPU", 15, fg);
        hui_draw_text_center_px(surf, 0, lock_sy(200), fw, tb, 64, fg);
        /* S3c-2c: 时钟字形随 UI 倍率变大，日期按逻辑间距 86 跟随（100% 等价旧 286），
         * 高倍率下不再压在大时钟底部。 */
        hui_draw_text_center_px(surf, 0, lock_sy(200) + 86, fw, date, 20, accent);
        const char *hint = g_auth_status.configured ?
            "CLICK ANY ACTION TO UNLOCK" : "CLICK ANY ACTION TO ENTER DESKTOP";
        hui_draw_text_center_px(surf, 0, fh - lock_sy(80), fw, hint, 14, muted);
        hui_draw_text_px(surf, lock_sx(40), fh - lock_sy(40),
                         "HEPU OS 0.69.3", 11, muted);
        return;
    }

    /* state == 2: hpdesk 纸面登录页（无卡片外框） */
    lock_login_layout_t L;
    lock_login_layout(&L);
    int cx = fw / 2;
    int avatar_cy = L.avatar_top + L.avatar_d / 2;
    hui_draw_text_center_px(surf, 0, L.brand_y, fw, "HEPU", 12, muted);
    fill_circle(surf, cx, avatar_cy, L.avatar_d / 2, accent);
    int acct_n = lock_acct_count();
    if (g_login_acct_idx < 0 || g_login_acct_idx >= acct_n) g_login_acct_idx = 0;
    const char *user = lock_acct_name(g_login_acct_idx);
    char initial_ch = (user && user[0]) ? user[0] : 'U';
    if (initial_ch >= 'a' && initial_ch <= 'z') initial_ch = (char)(initial_ch - 32);
    char initial[2] = { initial_ch, 0 };
    int iw = hui_text_width(initial, 48);
    hui_draw_text_px(surf, cx - iw / 2,
                     L.avatar_top + (L.avatar_d - 46) / 2,
                     initial, 48, 0x0033524Eu);
    hui_draw_text_center_px(surf, 0, L.user_y, fw, user, 20, fg);
    if (acct_n > 1) {
        hui_draw_text_center_px(surf, 0, L.user_y + 22, fw,
                                "TAB / CLICK TO SWITCH ACCOUNT", 10, muted);
    }

    fill_round_rect(surf, L.input_x, L.input_y, L.input_w, L.input_h,
                    lock_sx(8), 0x00E8DFD0u);
    draw_round_outline(surf, L.input_x, L.input_y, L.input_w, L.input_h,
                       lock_sx(8), accent);
    int n = g_login_pw_len;
    if (n > 12) n = 12;
    for (int i = 0; i < n; i++) {
        fill_circle(surf, L.input_x + lock_sx(20) + i * lock_sx(18),
                    L.input_y + L.input_h / 2, 5, fg);
    }

    int bx = L.unlock_x, by = L.unlock_y, bw = L.unlock_w, bh = L.unlock_h;
    int hov = g_cursor_x >= bx && g_cursor_x < bx + bw &&
              g_cursor_y >= by && g_cursor_y < by + bh;
    fill_round_rect(surf, bx, by, bw, bh, lock_sx(8),
                    hov ? 0x00D8B982u : accent);
    hui_draw_text_center_px(surf, bx, by + (bh - 16) / 2, bw, "Unlock", 16,
                            0x0033524Eu);
    hui_draw_text_center_px(surf, 0, L.esc_y, fw, "ESC to lock", 12, muted);
    if (g_login_err) {
        hui_draw_text_center_px(surf, 0, L.err_y, fw,
                                "Wrong password, please try again", 13,
                                0x00CC4444u);
    }

    /* 右下角 VKB / PWR 按钮 */
    int vx = fw - lock_sx(200), vy = fh - lock_sy(120);
    int vw = lock_sx(88), vh = lock_sy(34);
    fill_round_rect(surf, vx, vy, vw, vh, lock_sx(8), 0x00E8DFD0u);
    draw_round_outline(surf, vx, vy, vw, vh, lock_sx(8), accent);
    int vfs = vh - 8;
    if (vfs > 16) vfs = 16;
    if (vfs < 9) vfs = 9;
    hui_draw_text_center_px(surf, vx, vy + (vh - vfs) / 2, vw, "VKB", vfs, fg);
    int px = vx + lock_sx(104);
    fill_round_rect(surf, px, vy, vw, vh, lock_sx(8), 0x007E443Cu);
    draw_round_outline(surf, px, vy, vw, vh, lock_sx(8), accent);
    hui_draw_text_center_px(surf, px, vy + (vh - vfs) / 2, vw, "PWR", vfs,
                            0x00F0EBE0u);
    hui_draw_text_px(surf, lock_sx(40), fh - lock_sy(40),
                     "HEPU OS 0.69.3", 11, muted);

    if (g_vkb_visible) {
        static const char *vkb_rows[4] = {
            "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"
        };
        static const int row_n[4] = {10, 10, 9, 7};
        int kb_x, kb_y, kb_w, kb_h;
        lock_vkb_geom(&kb_x, &kb_y, &kb_w, &kb_h);
        fill_round_rect(surf, kb_x - lock_sx(6), kb_y - lock_sy(6),
                        kb_w + lock_sx(12), kb_h + lock_sy(12), lock_sx(12),
                        0x0022201Cu);
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < row_n[r]; c++) {
                int kx, ky, kw, kh;
                lock_vkb_key_rect(r, c, &kx, &ky, &kw, &kh);
                fill_round_rect(surf, kx, ky, kw, kh, lock_sx(6),
                                0x00E8DFD0u);
                char ch[2] = {vkb_rows[r][c], 0};
                int kfs = kh - 6;
                if (kfs > 16) kfs = 16;
                if (kfs < 9) kfs = 9;
                hui_draw_text_center_px(surf, kx, ky + (kh - kfs) / 2, kw, ch,
                                        kfs, fg);
            }
        }
        int dx, dy, dw, dh;
        lock_vkb_del_rect(&dx, &dy, &dw, &dh);
        fill_round_rect(surf, dx, dy, dw, dh, lock_sx(6), 0x00A87F42u);
        int dfs = dh - 6;
        if (dfs > 16) dfs = 16;
        if (dfs < 9) dfs = 9;
        hui_draw_text_center_px(surf, dx, dy + (dh - dfs) / 2, dw, "DEL", dfs,
                                0x00F0EBE0u);
    }
}


/* 帧末锁屏层：state=1/2 直接画；登录揭示期做锁屏↔登录整层交叉淡入；
 * state=3 把解锁前冻结的锁屏/登录快照按 alpha 盖在已画好的桌面上。 */
static void draw_lock_screen(void)
{
    if (!g_locked) return;
    if (g_locked == 1) {
        draw_lock_layer(&g_surf, 1);
        return;
    }
    if (g_locked == 2) {
        if (g_lock_anim_active && g_lock_target == 100 && g_lock_reveal < 100) {
            hui_surf_t snap = lock_buf_surf();
            if (snap.px) {
                draw_lock_layer(&snap, 2);
                draw_lock_layer(&g_surf, 1);
                lock_blend_surf(&g_surf, &snap, g_lock_reveal * 255 / 100);
                return;
            }
        }
        draw_lock_layer(&g_surf, 2);
        return;
    }
    if (g_locked == 3) {
        hui_surf_t snap = lock_buf_surf();
        if (snap.px && g_lock_reveal > 0)
            lock_blend_surf(&g_surf, &snap, g_lock_reveal * 255 / 100);
    }
}

static void draw_frame(void)
{
    /* S3c-1: 屏保只画纯黑并提交，不重绘桌面/窗口/光标；任意输入唤醒后全量重绘。 */
    if (g_saver_active) {
        hui_fill_rect(&g_surf, 0, 0, g_surf.w, g_surf.h, 0x000000);
        syscall0(SYS_FB_FLIP);
        g_redraw = 0;
        return;
    }
    int theme = read_theme();
    (void)color_reload();
    load_pal(theme);
    draw_wallpaper(theme);
    /* AUTO 壁纸取色可能在 draw_wallpaper 内刚更新 g_color_auto_rgb；重载调色板
     * 让本帧顶栏/侧栏/窗口边框立即用新强调色，内置应用经 hui_theme_poll 同步。 */
    load_pal(theme);
    int top = top_visible_win();
    int full = (top >= 0 && g_wins[top].fullscreen);
    if (!full) {
        draw_desktop_clock();
        draw_desktop_widgets();
        draw_weather_card();
    }
    if (!full) draw_tab_strip();
    /* 侧栏展开时是前景浮层（压在窗口上）；收起时只留左侧把手，
     * 画在窗口之前，贴左/最大化的窗口可以完整覆盖它。 */
    if (!full && !g_sidebar_open && g_panel_sidebar) draw_sidebar();
    for (int i = 0; i < g_nwin; i++)
        if (win_on_cur_ws(&g_wins[i]))
            draw_one_window(&g_wins[i], i == top);
    draw_snap_preview();
    if (!full) {
        draw_taskbar();
        draw_bottom_indicator();
        draw_dock();
        draw_topbar();
        if (g_sidebar_open) draw_sidebar();
    }
    if (g_launcher_open) draw_app_launcher();
    draw_ctx_menu();
    if (g_sw_open) draw_switcher();
    draw_runapp_dialog();
    /* P2-3: 系统托盘面板 / 控制中心 / 电源菜单 / 通知中心 / 电池面板 / 桌面 toast */
    draw_tray_panel();
    draw_control_center();
    draw_power_menu();
    draw_notif_center();
    draw_battery_panel();
    draw_toasts();
    if (g_locked) draw_lock_screen();
    if (oobe_ui_active()) oobe_ui_render(&g_surf, (int)g_fw, (int)g_fh);
    draw_ime_bar();
    draw_cursor();
    syscall0(SYS_FB_FLIP);
    /* 淡入进行中时 wp_fade_apply 已置 g_redraw=1；不要在这里清掉，否则停帧。 */
    if (!wp_fade_active()) g_redraw = 0;
}

int main(void)
{
    printf("[UDESK] start: 64-bit user desktop\n");
    printf("[DESK-SHELL] K2.1 multi-window userspace desktop pid=%d\n", getpid());
    init_window_rules();
    load_ui_cfg();
    app_spec_init();

    if ((int)syscall0(SYS_IPC_QUEUE_CREATE) < 0) {
        printf("[DESK-SHELL] FAIL ipc queue create\n");
        return 1;
    }
    publish_pid();

    /* 关键顺序：先 fork 启动器，再 FB_ACQUIRE，应用不继承 LFB 映射 */
    spawn_launcher();
    int font_ok = hui_font_init() == 0;
    printf("[DESK-SHELL] font=%s path=/fonts/DejaVuSans-Subset.ttf\n",
           font_ok ? "TTF" : "BITMAP5x7");
    cursor_load_xcursor();

    hepu_fb_desc_t desc;
    if ((int64_t)syscall1(SYS_FB_DESC, (uint64_t)(uintptr_t)&desc) < 0) {
        printf("[UDESK] FAIL fb_desc\n");
        return 1;
    }
    int acquire_32 = (desc.flags & HEPU_FB_FLAG_DOUBLE_BUFFERED) &&
                     (desc.flags & HEPU_FB_FLAG_ACQUIRE_32BPP);
    g_fb_db_flag = acquire_32 ? 1 : 0;
    if (!desc.phys || !desc.width || !desc.height ||
        !(acquire_32 || (desc.bpp == 32 && desc.pitch >= desc.width * 4))) {
        printf("[UDESK] FAIL fb_desc contract\n");
        return 1;
    }
    g_pw = (int)desc.width;
    g_ph = (int)desc.height;
    k2_ui_auto_apply("boot");
    g_ui_scale_pct = k2_ui_scale_read();
    g_fstride = acquire_32 ? desc.width : desc.pitch / 4;
    k2_apply_scale_geometry();
    printf("[UDESK] fb_desc ok physical=%dx%d logical=%dx%d scale=%d%%\n",
           g_pw, g_ph, (int)g_fw, (int)g_fh, g_ui_scale_pct);

    uint64_t fbv = syscall1(SYS_FB_ACQUIRE, 0);
    if (!fbv || fbv == (uint64_t)-16) {
        printf("[UDESK] %s\n", fbv == (uint64_t)-16 ?
               "FAIL fb_acquire EBUSY" : "FAIL fb_acquire");
        return 1;
    }
    g_fb = (volatile uint32_t *)(uintptr_t)fbv;
    g_surf.px = (uint32_t *)(uintptr_t)fbv;
    k2_apply_scale_geometry();
    g_cursor_x = (int)g_fw / 2;
    g_cursor_y = (int)g_fh / 2;
    printf("[UDESK] fb_acquire ok, owner=this pid\n");
    /* S3c-2b: 先确定窗口表面 ceiling，再应用 /data/k2_resolution 里的持久化分辨率。
     * 此时还没有应用连入，窗口 SHM 和 OOBE 都按最终屏幕尺寸初始化。 */
    k2_surface_ceiling_init();
    resolution_poll(1);
    ui_scale_poll(1);
    printf("[DESK-SHELL] ui_scale geometry %dx%d logical=%dx%d\n",
           g_pw, g_ph, (int)g_fw, (int)g_fh);

    reload_ext_apps();
    g_sidebar_open = read_sidebar_open();
    g_side_scroll = 0;
    if (g_sidebar_open) printf("[DESK-SHELL] sidebar restored open (persist=1)\n");
    ensure_wallpaper_schema();
    load_desktop_prefs();
    load_panel_prefs();
    dock_prefs_load();
    weather_poll();
    drvupd_poll();
    auth_refresh_status();
    printf("[DESK-SHELL] auth status=%s user=%s role=%d\n",
           g_auth_status_ok && g_auth_status.configured ? "configured" : "none",
           g_auth_status.user[0] ? g_auth_status.user : "-",
           (int)g_auth_status.role);
    if (g_auth_status_ok && !g_auth_status.configured) {
        if (oobe_config_skip()) {
            printf("[OOBE] skipped by /etc/hepushell/config.hsqml (skip_oobe=1)\n");
        } else {
            oobe_ui_start((int)g_fw, (int)g_fh);
        }
    }
    if (!oobe_ui_active()) {
        /* P1-1: 冷启默认纸面锁屏；hepu.lock=0 或 /system.conf lock=0 关闭。 */
        if (lock_boot_cfg_disabled()) {
            printf("[LOCK] boot lock disabled; entering desktop directly\n");
        } else {
            lock_enter();
            printf("[LOCK] booting to lock screen\n");
        }
    } else {
        printf("[LOCK] boot lock deferred: OOBE active\n");
    }
    sys_status_poll(0);
    island_stats_poll();
    update_clock();
    ime_config_init();
    display_cfg_init();
    int ticks = 0;
    g_loop_ticks = 0;
    if (!oobe_ui_active() && !g_locked)
        notif_push("Hepu OS", "Desktop ready - live status connected", 0);
    draw_frame();
    printf("[UDESK] scene submitted to LFB\n");

    while (!g_quit) {
        g_loop_ticks = ticks;
        process_messages();
        handle_input();
        ime_sync_target();
        ctx_tick();
        notif_tick();
        lock_anim_tick();
        island_anim_tick();
        if (g_locked && update_clock()) g_redraw = 1;
        if (ticks > 0 && (ticks % 25) == 0) island_stats_poll();
        if (ticks > 0 && (ticks % 100) == 0) {
            reload_ext_apps();
            if (update_clock()) g_redraw = 1;
            sys_status_poll(0);
            int np = read_digit_file("/data/k2_notif_pos", 0, 3, 0);
            if (np != g_notif_pos) {
                g_notif_pos = np;
                g_redraw = 1;
                printf("[DESK-SHELL] notif_pos=%d source=settings\n", np);
            }
        }
        if (ticks > 0 && (ticks % 32) == 0 && hui_lang_poll()) {
            g_redraw = 1;
            printf("[DESK-SHELL] language=%s source=settings\n",
                   hui_lang_is_zh() ? "zh" : "en");
        }
        if (ticks > 0 && (ticks % 16) == 0) {
            /* S3c-2a: Settings 写 /data/k2_colors.conf、壁纸或主题后无需鼠标事件也重绘。 */
            if (color_reload()) { g_redraw = 1; g_color_settle = 3; }
            /* S3c-2b: Settings 写 /data/k2_resolution 后请求内核实时改模式。 */
            resolution_poll(0);
            /* S3c-2c: Settings 写 /data/k2_uiscale 后即时重排/重绘。 */
            ui_scale_poll(0);
            panel_prefs_poll();
            dock_prefs_poll();
            weather_poll();
            drvupd_poll();
        }
        if (ticks > 0 && (ticks % 300) == 0 && g_panel_widgets && !g_locked)
            g_redraw = 1;
        if (ticks > 0 && (ticks % 32) == 0) {
            display_cfg_poll();
            ime_config_poll();
        }
        if (ticks > 0 && (ticks % 20) == 0) { poll_runapp_error(); prune_dead_windows(); }
        screensaver_tick();
        if (g_redraw) {
            if (g_color_settle > 0) g_color_settle--;
            else draw_frame();
        }
        ticks++;
        if (ticks == 3)
            printf("[UDESK] main loop alive, input active\n");
        /* OPEN-05/K2.1: 非驻留 logd worker 每 6 秒一次；由启动器 fork+exec 并收尸，
         * 不阻塞合成器，也不依赖内核 hpdesk 主循环。 */
        if (ticks > 0 && (ticks % 600) == 0) {
            launch_app("/bin/logd.elf");
            printf("[DESK-SHELL] logd worker requested tick=%d\n", ticks);
        }
        /* S3e-2: 联网天气 worker（非驻留，链路 up 才拉起；成功 10min / 失败 60s） */
        weather_poll_worker(ticks);
        /* P3: 联网驱动仓库检查 worker（解锁桌面 1800 tick 后单次拉起，对齐旧 hpdesk） */
        drvupd_poll_worker(ticks);
        msleep(10);
    }

    /* 退出前通知所有窗口走正常关闭路径，并释放 FB 前台 */
    for (int i = g_nwin - 1; i >= 0; i--)
        send_close_to_win(&g_wins[i]);
    if (g_nwin > 0) msleep(60);
    syscall0(SYS_FB_RELEASE);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HDESK_PATH_PID);
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)HDESK_PATH_PID_DATA);
    printf("[DESK-SHELL] exit ticks=%d windows=%d\n", ticks, g_nwin);
    return 0;
}

void _start(void)
{
    exit(main());
}