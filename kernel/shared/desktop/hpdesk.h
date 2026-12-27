/* ============================================================================
 * 赫普OS - Hepu Desktop 桌面环境
 * 复现 Quickshell 核心功能：面板、小部件、启动器、窗口管理
 * V0.10.160
 * ========================================================================== */

#ifndef HPDESK_H
#define HPDESK_H

#include <stdint.h>
#include <stddef.h>

/* 最大配置 */
#define HS_MAX_WIDGETS     16
#define HS_MAX_WINDOWS     32
#define HS_MAX_WORKSPACES  9
#define HS_MAX_APPS        32
#define HS_PANEL_HEIGHT    28
#define HS_MAX_TRAY_ICONS  16
#define HS_MAX_NOTIFICATIONS 32

/* 主题类型 */
typedef enum {
    HS_THEME_LIGHT = 0,  /* 浅色主题（Quickshell风格） */
    HS_THEME_DARK = 1,   /* 深色主题 */
    HS_THEME_MONO = 2,   /* 极简黑白风格 */
} hs_theme_t;

/* 主题颜色 */
typedef struct {
    uint32_t bg;           /* 背景色 */
    uint32_t panel_bg;     /* 面板背景 */
    uint32_t panel_fg;     /* 面板文字 */
    uint32_t border;       /* 边框色 */
    uint32_t border_strong;/* 焦点/强调边框(比 border 深一档, 规格化对比度) */
    uint32_t accent;       /* 强调色 */
    uint32_t accent_pressed;/* 按下/选中态(深一档) */
    uint32_t window_bg;    /* 窗口背景(surface) */
    uint32_t window_fg;    /* 窗口文字(主文本) */
    uint32_t text_secondary;/* 次要文本 */
    uint32_t titlebar_bg;  /* 标题栏背景 */
    uint32_t workspace_active;   /* 活动工作区 */
    uint32_t workspace_inactive; /* 非活动工作区 */
} hs_theme_colors_t;

/* V0.13.8 S0: UI 设计令牌 — 间距(5档)/圆角(4档)/字号(7档) 全系统统一 */
/* 系统版本号唯一宏 —— 界面/终端/任务管理器都引用它, 别再多点硬编码。
 * 自 0.60.7 起移到 kernel/include/version.h, 供 32/64 位共用同一份定义。 */
#include <version.h>

#define HS_SP_1 4
#define HS_SP_2 8
#define HS_SP_3 12
#define HS_SP_4 16
#define HS_SP_5 24
#define HS_RD_BTN   4   /* 按钮/勾选 */
#define HS_RD_INPUT 8   /* 输入框/滚动条滑块 */
#define HS_RD_WIN   10  /* 窗口/浮层(对齐 Clavis cornerRadius=10) */
#define HS_RD_CARD  12  /* 卡片/启动器 */
#define HS_FS_10 10     /* 角标 */
#define HS_FS_12 12     /* 次要文本 */
#define HS_FS_14 14     /* 正文 */
#define HS_FS_16 16     /* 标题 */
#define HS_FS_20 20     /* 窗口标题 */
#define HS_FS_28 28     /* 大时钟 */
#define HS_FS_48 48     /* 锁屏 */

/* 小部件类型 */
typedef enum {
    HS_WIDGET_CLOCK = 0,
    HS_WIDGET_CPU,
    HS_WIDGET_MEMORY,
    HS_WIDGET_WORKSPACES,
    HS_WIDGET_BATTERY,
    HS_WIDGET_VOLUME,
    HS_WIDGET_NETWORK,
    HS_WIDGET_CUSTOM,
} hs_widget_type_t;

/* 小部件 */
typedef struct {
    hs_widget_type_t type;
    int x;
    int y;
    int width;
    int height;
    char text[64];
    void (*render)(void *widget, int x, int y);
    void (*update)(void *widget);
} hs_widget_t;

/* 面板位置 */
typedef enum {
    HS_PANEL_TOP = 0,
    HS_PANEL_BOTTOM = 1,
} hs_panel_pos_t;

/* 面板 */
typedef struct {
    hs_panel_pos_t position;
    int height;
    int widget_count;
    hs_widget_t widgets[HS_MAX_WIDGETS];
} hs_panel_t;

/* 应用程序 */
typedef struct {
    char name[32];
    char command[64];
    char icon[8];  /* 简单字符图标 */
} hs_app_t;

/* 系统托盘图标 */
typedef struct {
    char name[32];
    char icon[8];
    int visible;
    int active;
    void (*on_click)(void);
} hs_tray_icon_t;

/* 通知 */
typedef struct {
    int id;
    char title[64];
    char body[128];
    int urgency;  /* 0=low, 1=normal, 2=critical */
    int timestamp;
    int visible;
    int timeout;  /* 0=persistent */
    uint32_t born_frame; /* 发送时的渲染帧号 (到期/滑入/进度条时基) */
} hs_notification_t;

/* 通知中心 */
typedef struct {
    hs_notification_t notifications[HS_MAX_NOTIFICATIONS];
    int count;
    int visible;
    int next_id;
} hs_notification_center_t;

/* 媒体播放器状态 */
typedef struct {
    int playing;
    int volume;
    int position;
    int duration;
    char title[64];
    char artist[64];
} hs_media_player_t;

/* 电池状态：ABSENT 不画图标；DECLARED/UNKNOWN 只画轮廓；VALID 才画百分比 */
typedef enum {
    HS_BATTERY_ABSENT = 0,
    HS_BATTERY_DECLARED,
    HS_BATTERY_VALID,
    HS_BATTERY_UNKNOWN,
} hs_battery_state_t;

/* 电池图标外观映射（纯函数，主机端可单测）：
 * 0 = 不画（ABSENT）
 * 1 = 轮廓 + 两道短线（DECLARED/UNKNOWN：有电池设备，但读不到可信电量）
 * 2 = 轮廓 + 按比例填充（VALID）
 * 判据只看状态，不看"台式/笔记本"机型。 */
static inline int hs_battery_ui_mode(int state)
{
    if (state == HS_BATTERY_ABSENT) return 0;
    if (state == HS_BATTERY_VALID) return 2;
    return 1;
}

/* 低电量阈值：低于该百分比用告警色，高于则用前景色（保持图标单色） */
#define HS_BATTERY_LOW_PERCENT 20

/* VALID 时的填充宽度（像素）。percent 钳到 0..100；
 * 非零电量至少给 1px —— 整除会把 1~3% 抹成 0，显示成"空电池"比小数点更误导。 */
static inline int hs_battery_fill_px(int inner_w, int percent)
{
    if (inner_w <= 0 || percent <= 0) return 0;
    if (percent > 100) percent = 100;
    int fill = (inner_w * percent + 99) / 100;
    if (fill < 1) fill = 1;
    if (fill > inner_w) fill = inner_w;
    return fill;
}

/* 系统状态 */
typedef struct {
    int volume;         /* 0-100 */
    int brightness;     /* 0-100 */
    int battery_state;  /* hs_battery_state_t */
    int battery_percent; /* 仅 VALID 时可信 */
    int battery_charging;
    int battery_health;  /* full/design 百分比；仅 VALID 且固件给出时 >=0 */
    int battery_minutes; /* 放电剩余分钟；充电/未知为 -1 */
    int battery_minutes_full; /* 充电到满分钟；放电/未知为 -1 */
    int ac_present;      /* ACPI0003 声明 */
    int ac_known;        /* _PSR 读到 */
    int ac_online;       /* 仅 ac_known=1 时有效 */
    int network_connected;
    char network_type[16];  /* "ethernet"/"wifi"/"none" */
    int cpu_usage;
    int mem_usage;
} hs_system_status_t;

/* 窗口类型（对标Quickshell） */
typedef enum {
    HS_WINDOW_PANEL = 0,    /* 面板窗口：顶部/底部栏，固定位置 */
    HS_WINDOW_FLOATING,     /* 浮动窗口：可拖动/缩放 */
    HS_WINDOW_POPUP,        /* 弹出窗口：通知/菜单，临时显示 */
} hs_window_type_t;

/* 窗口状态 */
typedef enum {
    HS_WINDOW_STATE_NORMAL = 0,
    HS_WINDOW_STATE_MAXIMIZED,
    HS_WINDOW_STATE_MINIMIZED,
    HS_WINDOW_STATE_FULLSCREEN,
} hs_window_state_t;

/* 布局模式 */
typedef enum {
    HS_LAYOUT_TILE = 0,      /* 平铺布局 */
    HS_LAYOUT_FLOATING,      /* 浮动布局 */
    HS_LAYOUT_TAB,           /* 标签布局 */
    HS_LAYOUT_SINGLE,        /* 单窗布局 */
    HS_LAYOUT_BSP,           /* BSP二分布局 */
    HS_LAYOUT_COLUMNS,       /* niri 式横向滚动列 */
} hs_layout_mode_t;

/* 窗口规则 */
typedef struct {
    char app_name[32];
    hs_layout_mode_t layout;
    int workspace;
    int floating;
    int fullscreen;
} hs_window_rule_t;

/* 应用窗口布局策略（DIP）。窗口创建/缩放/resize 都从这里取默认与下限，
 * 应用代码不再自己记一组窗口尺寸常数。 */
typedef struct {
    int app_id;
    const char *title;
    int default_w, default_h;   /* DIP */
    int min_w, min_h;           /* DIP */
    unsigned fullscreen_modes;  /* HS_FS_BIT_* 位图 */
    int maximizable;
} hs_app_layout_spec_t;

/* 全屏模式：与“工作区最大化”分离。FULLSCREEN 必须带 IMMERSIVE 或 CONTENT，
 * 不允许 state=FULLSCREEN 且 mode=NONE 的裸全屏。 */
typedef enum {
    HS_FS_NONE = 0,
    HS_FS_IMMERSIVE,      /* 整屏；保留应用工具栏 */
    HS_FS_CONTENT         /* 整屏；隐藏应用工具栏，只留临时 OVERLAY */
} hs_fullscreen_mode_t;

#define HS_FS_BIT_IMMERSIVE (1u << 0)
#define HS_FS_BIT_CONTENT   (1u << 1)

/* 窗口 */
typedef struct hs_window {
    int id;
    int app_id;                 /* HS_APP_* / HS_APP_IMAGE / HS_APP_VIEWER */
    const hs_app_layout_spec_t *layout_spec;
    int min_width, min_height;  /* 物理像素，由策略表 DIP 换算 */
    hs_window_type_t type;
    hs_window_state_t state;
    hs_fullscreen_mode_t fullscreen_mode;
    /* 进入全屏前的普通矩形与状态；从最大化进入时 restore_state=MAXIMIZED，
     * 退出后重新落回工作区最大化。 */
    int fs_restore_x, fs_restore_y, fs_restore_w, fs_restore_h;
    hs_window_state_t fs_restore_state;
    char title[64];
    int x, y, width, height;
    int prev_x, prev_y, prev_w, prev_h;  /* 最大化前的位置 */
    int visible;
    int focus;
    int focus_seq;    /* P17.2: LRU 时间戳 (窗口切换器排序) */
    uint64_t anim_start;  /* 打开动画起始 tick (PIT, 1ms) */
    uint32_t anim_dur;    /* 打开动画时长(ms), 200=Clavis small */
    int workspace;
    int always_on_top;
    uint32_t bg_color;
    uint32_t border_color;
    /* 拖动状态 */
    int dragging;
    int drag_offset_x, drag_offset_y;
    /* 窗口 surface(V0.59.11): 常驻 ARGB 画布(w*h*4), 内容画在这里再合成到屏幕。
     * 分配失败时为 0, 渲染退回直接画屏幕的老路径。 */
    void *surface;
    int surface_w, surface_h;
    /* V0.59.12 窗口级脏标记: 内容没变就只贴上一帧的 surface, 不重画。
     * 置脏来源: 创建/尺寸变化/标题变化/hpdesk_mark_dirty()/鼠标相对窗口位置变化。
     * 拖动时鼠标相对窗口不动, 所以拖动帧能命中"免重画" —— 这是 Surface 的收益点。 */
    int content_dirty;
    int hover_rel_x, hover_rel_y, hover_inside;
    /* 内容渲染回调 */
    void (*render)(struct hs_window *win);
} hs_window_t;

/* 窗口管理器 */
typedef struct {
    int window_count;
    hs_window_t windows[HS_MAX_WINDOWS];
    int focus_window;
    int z_order[HS_MAX_WINDOWS];  /* 窗口层级，从底到顶 */
    int z_count;
    int cascade_index;            /* V0.13.13: 自动级联定位游标 */
} hs_window_manager_t;

/* 工作区 */
typedef struct {
    int id;
    char name[16];
    int window_count;
    hs_layout_mode_t layout;
} hs_workspace_t;

/* 面板ID */
typedef enum {
    HS_PANEL_TOP_BAR = 0,
    HS_PANEL_DOCK,
    HS_PANEL_SIDEBAR,
    HS_PANEL_CONTROL_CENTER,
    HS_PANEL_DESKTOP_CLOCK,
    HS_PANEL_WEATHER,
    HS_PANEL_DYNAMIC_ISLAND,
    HS_PANEL_COUNT
} hs_panel_id_t;

/* 面板注册表项 */
typedef struct {
    const char *name;
    int enabled;
    void (*render)(void);
} hs_panel_registry_t;

/* Hepu Desktop 主结构 */
typedef struct {
    uint32_t canary_start;  /* 头部canary，检测结构前越界写入 */
    int initialized;
    hs_theme_t theme;
    hs_theme_colors_t colors;
    uint32_t theme_source;  /* 当前取色器源色（matugen seed） */
    hs_panel_t top_panel;
    hs_panel_t bottom_panel;
    hs_workspace_t workspaces[HS_MAX_WORKSPACES];
    int current_workspace;
    hs_window_t windows[HS_MAX_WINDOWS];
    int window_count;
    hs_app_t apps[HS_MAX_APPS];
    int app_count;
    int launcher_visible;
    char launcher_input[64];
    int launcher_cursor;
    int selected_app;
    int screen_width;
    int screen_height;
    /* 自适应缩放因子（基准1024x768） */
    float scale_x;
    float scale_y;
    float scale;      /* min(scale_x, scale_y)，用于字体和正方形元素 */
    /* UI配置（从配置文件加载，基准1024x768坐标） */
    struct {
        int clock_x, clock_y;
        int clock_font_size;
        int date_font_size;
        int weather_margin_right, weather_margin_bottom;
        int weather_width, weather_height;
        int weather_temp_font, weather_desc_font;
        int sidebar_x, sidebar_y, sidebar_width, sidebar_height;
        int cc_margin_right, cc_y, cc_width, cc_height;
        int bar_height;
        int island_width, island_height, island_font_size;
        int dock_width, dock_height, dock_margin_bottom, dock_icon_size;
        int corner_radius;
        int window_shadow;   /* 窗口投影开关(Display 页可关) */
        int cursor_theme;    /* 0=经典(素材包 xcur), 1=Modern(内置) */
        int font_small, font_normal, font_large;
    } ui;
    /* 系统托盘 */
    hs_tray_icon_t tray_icons[HS_MAX_TRAY_ICONS];
    int tray_count;
    /* 通知中心 */
    hs_notification_center_t notifications;
    /* 媒体播放器 */
    hs_media_player_t media;
    /* 系统状态 */
    hs_system_status_t status;
    /* 面板注册表（放在结构内避免静态变量内存冲突） */
    hs_panel_registry_t panel_registry[HS_PANEL_COUNT];
    /* 鼠标位置（用于Dock悬停弹出等交互） */
    int mouse_x;
    int mouse_y;
    int mouse_wheel;  /* V0.13.5: 最近滚轮增量 (滚动/缩放预留) */
    /* 控制中心状态 */
    struct {
        int toggles[6];  /* WiFi, BT, Air, DND, Loc, Torch */
        int volume;      /* 0-100 */
        int brightness;  /* 0-100 */
    } cc;
    uint32_t canary_end;  /* 尾部canary，检测结构后越界写入 */
} hpdesk_t;

/* 全局实例 */
extern hpdesk_t g_shell;

/* 面板注册表API */
void hs_panel_registry_init(void);
int hs_panel_set_enabled(const char *name, int enabled);
int hs_panel_is_enabled(const char *name);
void hs_panel_render_all(void);

/* API */
int hpdesk_init(int width, int height);
void hpdesk_run(void);
void hpdesk_render(void);

/* P0: 标记内容层脏, 下一帧重绘(交互/动画/数据变化时调用) */
void hpdesk_mark_dirty(void);

/* EDID 摘要/DPI：S4 迁到 kernel/shared/desktop/hs_edid.c（32/64 共用）。 */
int hs_edid_summary(int *wmm, int *hmm, int *pw, int *ph);
int hs_edid_dpi(void);
void hpdesk_handle_key(int key);
void hpdesk_update_mouse(int x, int y);
void hpdesk_handle_click(int x, int y);
void hpdesk_handle_right_click(int x, int y);
void hpdesk_mouse_down(int x, int y);
void hpdesk_mouse_up(int x, int y);
void hpdesk_update_wheel(int delta);  /* V0.13.5: 滚轮累积 (滚动/缩放预留) */

/* P3 组合快捷键钩子 (hsinput 引擎调用) */
void hpdesk_lock(void);
void hpdesk_toggle_theme(void);
void hpdesk_switch_workspace_delta(int delta);
void hpdesk_cycle_window_focus(void);
void hpdesk_close_focused_window(void);

/* V0.13.7 P4: 消费应用启动请求 (Dock/启动器图标) */
void hpdesk_handle_pending_app(int app);
void hpdesk_pinch_resize(int dir);  /* V0.13.8 P5: 触摸捏合缩放 */

/* 应用启动请求（Dock图标点击时设置，desktop64主循环检测并启动）。
 *
 * P2-7: 唯一应用清单（X-macro）。枚举值、启动器登记、Dock 映射、布局策略、
 * 标题/图标/显示名全部从这一张表展开，不再各自维护一份 `app_map`。
 * 字段顺序（C 宏和 tools/audit_ui_layout.py 共用）:
 *   id, command, title, glyph, icon_bmp, default_w, default_h,
 *   min_w, min_h, fullscreen_bits, maximizable, launcher_rank, dock_rank
 * launcher_rank / dock_rank 为 0 表示不出现；rank 从 1 连续递增。
 * 枚举顺序必须保持与旧 ABI 一致：1..15 不变，新增项只追加在末尾。 */
#define HEPU_APP_LIST(X) \
    X(HS_APP_TERMINAL,   "terminal", "Terminal",       "[>]", hs_ico_menu_bar,  720, 460, 480, 300, HS_FS_BIT_IMMERSIVE,                 1, 1,  1) \
    X(HS_APP_FILES,      "files",    "Files",          "[/]", hs_ico_home_v2,   780, 500, 560, 360, HS_FS_BIT_IMMERSIVE,                 1, 2,  2) \
    X(HS_APP_BROWSER,    "browser",  "Browser",        "[@]", hs_ico_search,    800, 560, 560, 360, HS_FS_BIT_IMMERSIVE,                 1, 3,  3) \
    X(HS_APP_SETTINGS,   "settings", "Settings",       "[*]", hs_ico_settings,  600, 560, 480, 440, 0,                                    1, 4,  4) \
    X(HS_APP_EDITOR,     "editor",   "Editor",         "[~]", hs_ico_mail,      820, 560, 600, 400, HS_FS_BIT_IMMERSIVE,                 1, 5,  5) \
    X(HS_APP_CALCULATOR, "calc",     "Calculator",     "[=]", hs_ico_add,       340, 440, 300, 380, 0,                                    1, 6,  6) \
    X(HS_APP_NOTES,      "notes",    "Notes",          "[#]", hs_ico_doc_list,  560, 460, 400, 320, HS_FS_BIT_IMMERSIVE,                 1, 7,  7) \
    X(HS_APP_ABOUT,      "about",    "About",          "[?]", hs_ico_person,    620, 440, 440, 320, 0,                                    1, 10, 8) \
    X(HS_APP_TASK,       "taskmgr",  "Task Manager",   "[!]", hs_ico_clock,     680, 480, 560, 360, 0,                                    1, 8,  0) \
    X(HS_APP_DEVMGR,     "devmgr",   "Device Manager", "[D]", hs_ico_sliders,   720, 520, 600, 400, 0,                                    1, 11, 0) \
    X(HS_APP_DISKMGR,    "diskmgr",  "Disk Manager",   "[S]", hs_ico_download,  720, 540, 600, 400, 0,                                    1, 12, 0) \
    X(HS_APP_LOGVIEW,    "logview",  "Log Viewer",     "[L]", hs_ico_read,      780, 540, 600, 400, HS_FS_BIT_IMMERSIVE,                 1, 13, 0) \
    X(HS_APP_IMAGE,      "image",    "Image",          "[I]", hs_ico_photo,     680, 520, 400, 300, HS_FS_BIT_CONTENT,                   1, 0,  0) \
    X(HS_APP_VIEWER,     "viewer",   "Viewer",         "[V]", hs_ico_photo,     600, 480, 420, 320, HS_FS_BIT_IMMERSIVE,                 1, 0,  0) \
    X(HS_APP_GAME,       "game",     "Game",           "[G]", hs_ico_grid_all,  640, 480, 320, 200, 0,                                    1, 0,  0) \
    X(HS_APP_STORE,      "store",    "App Store",      "[$]", hs_ico_grid_all,  760, 520, 560, 360, HS_FS_BIT_IMMERSIVE,                 1, 9,  0)

#define HEPU_APP_ENUM_ROW(id, cmd, title, glyph, icon, dw, dh, mw, mh, fs, mx, lr, dr) id,
enum {
    HS_APP_NONE = 0,
    HEPU_APP_LIST(HEPU_APP_ENUM_ROW)
    HEPU_APP_COUNT
};
#undef HEPU_APP_ENUM_ROW

extern int g_pending_app;
void hpdesk_set_theme(hs_theme_t theme);
void hpdesk_add_widget(hs_panel_pos_t panel, hs_widget_type_t type);
void hpdesk_add_app(const char *name, const char *command, const char *icon);
void hpdesk_toggle_launcher(void);
/* 外部应用 (I2): 读取 /data/apps/registry.tsv 追加到启动器/侧栏.
 * hpdesk_take_external_launch: 取走一次由 HS_APP_GAME 发起的启动请求,
 * 返回 1 并填充 app_id/entry/runtime; 无请求返回 0. */
void hpdesk_registry_reload(void);
int  hpdesk_take_external_launch(char *app_id, int app_id_cap,
                                 char *entry, int entry_cap,
                                 char *runtime, int runtime_cap);
void hpdesk_external_session_begin(void);
void hpdesk_external_session_end(void);
void hpdesk_show_desktop(void);
void hpdesk_switch_workspace(int ws);
int hpdesk_reload(void);  /* 重新加载配置 */

/* 主题 */
void hs_theme_init(hs_theme_colors_t *colors, hs_theme_t theme);

/* 小部件 */
void hs_widget_clock_render(hs_widget_t *w, int x, int y);
void hs_widget_cpu_render(hs_widget_t *w, int x, int y);
void hs_widget_memory_render(hs_widget_t *w, int x, int y);
void hs_widget_workspaces_render(hs_widget_t *w, int x, int y);
void hs_widget_update_all(void);

/* 面板 */
void hs_panel_render(hs_panel_t *panel);
void hs_panel_init(hs_panel_t *panel, hs_panel_pos_t pos, int height);

/* 启动器 */
void hs_launcher_render(void);
void hs_launcher_handle_key(int key);

/* 系统单色矢量图标: 控制中心 BT/Air/DND/Loc/Torch 使用。
 * 0-3 是顶栏 power/gear/speaker/WiFi 的保留号段; 它们已改用用户提供的
 * assets/icons-status64 64x64 位图(hs_icon_bmp64), 不再走 hs_draw_icon。 */
typedef enum {
    HS_GLYPH_POWER = 0,
    HS_GLYPH_GEAR,
    HS_GLYPH_SPEAKER,
    HS_GLYPH_WIFI,
    HS_GLYPH_BLUETOOTH,
    HS_GLYPH_AIRPLAY,
    HS_GLYPH_DND,
    HS_GLYPH_LOCATION,
    HS_GLYPH_TORCH,
    HS_GLYPH_COUNT
} hs_glyph_t;
void hs_draw_icon(int x, int y, int size, uint32_t color, int glyph_id);

/* 系统托盘 */
void hs_tray_init(void);
int hs_tray_add_icon(const char *name, const char *icon);
void hs_tray_remove_icon(const char *name);
void hs_tray_render(int x, int y, int max_width);
void hs_tray_handle_click(int x, int y);

/* 通知中心 */
void hs_notification_init(void);
int hs_notification_send(const char *title, const char *body, int urgency, int timeout);
void hs_notification_render(void);
void hs_notification_toggle_center(void);
void hs_notification_dismiss(int id);
void hs_notification_clear_all(void);

/* 媒体控制 */
void hs_media_init(void);
void hs_media_render(int x, int y);
void hs_media_play_pause(void);
void hs_media_next(void);
void hs_media_prev(void);
void hs_media_set_volume(int vol);

/* 系统状态小部件 */
void hs_status_init(void);
void hs_status_update(void);
void hs_volume_render(int x, int y, int width);
void hs_brightness_render(int x, int y, int width);
void hs_battery_render(int x, int y);
void hs_network_render(int x, int y);
void hs_tasklist_render(int x, int y, int width);
void hs_status_render_all(int panel_y);

/* 窗口管理 */
void hs_window_manager_init(void);
void hs_window_render_all(void);
void hs_window_tile(void);
hs_window_t *hs_window_create(hs_window_type_t type, const char *title,
                              int x, int y, int w, int h);
/* 按应用策略表创建：默认尺寸取 DIP，最小尺寸随窗口生效。 */
hs_window_t *hs_window_create_app(int app_id, const char *title);
const hs_app_layout_spec_t *hs_app_layout_spec_get(int app_id);
void hs_window_set_app_layout(hs_window_t *win, int app_id);
void hs_window_destroy(hs_window_t *win);
void hs_window_focus(hs_window_t *win);
void hs_window_show(hs_window_t *win);
void hs_window_hide(hs_window_t *win);
void hs_window_maximize(hs_window_t *win);
void hs_window_restore(hs_window_t *win);
/* 全屏：按应用策略表资格进入；mode 必须是 IMMERSIVE 或 CONTENT。
 * 返回 1=已进入，0=已在全屏/无效，-1=该应用无此全屏资格。 */
int hs_window_set_fullscreen(hs_window_t *win, hs_fullscreen_mode_t mode);
void hs_window_exit_fullscreen(hs_window_t *win);
int hs_window_toggle_fullscreen(hs_window_t *win);
hs_window_t *hs_window_get_fullscreen(void);
int hs_window_fullscreen_active(void);
/* L6: 内容全屏的临时 OVERLAY 是否还在计时窗口内；渲染循环用它决定
 * 是否要跳过“只刷光标”的快速路径，否则鼠标移动不会触发重绘。 */
int hs_viewer_overlay_active(void);
void hs_window_raise(hs_window_t *win);
void hs_scrollbar_draw(int x, int track_y, int track_h, int offset, int max_scroll);
void hs_window_lower(hs_window_t *win);
void hs_window_move(hs_window_t *win, int x, int y);
void hs_window_resize(hs_window_t *win, int w, int h);
hs_window_t *hs_window_at(int x, int y);
hs_window_t *hs_window_get_focused(void);

/* 布局管理 */
void hs_layout_set(hs_layout_mode_t mode);
hs_layout_mode_t hs_layout_get(void);
void hs_layout_apply(void);
void hs_layout_cycle(void);
void hs_layout_tile(void);
void hs_layout_bsp(void);
void hs_layout_single(void);
void hs_layout_columns(void);
void hs_columns_scroll(int dir);

/* 窗口拖动 */
void hs_window_drag_start(int x, int y);
void hs_window_drag_move(int x, int y);
void hs_window_drag_end(void);
int hs_window_is_dragging(void);

/* 窗口规则 */
void hs_window_rule_init(void);
int hs_window_rule_add(const char *app, hs_layout_mode_t layout,
                       int workspace, int floating);
void hs_window_rule_apply(hs_window_t *win);

/* 工作区完善 */
void hs_workspace_set_name(int ws, const char *name);
void hs_workspace_move_window(hs_window_t *win, int ws);
void hs_workspace_send_to_next(void);
void hs_workspace_send_to_prev(void);

#endif /* HPDESK_H */
