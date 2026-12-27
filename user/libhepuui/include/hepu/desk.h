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
    HDESK_MSG_PONG    = 7,
    HDESK_MSG_CAPS    = 8,   /* app -> compositor: 声明能力（a=HDESK_CAP_RESIZE） */
    HDESK_MSG_TEXT_CARET = 9 /* S3b-5: app -> compositor: 文本光标（a=active,b=x,c=y,d=h） */
};

enum {
    HDESK_EV_KEY    = 1,
    HDESK_EV_MOUSE  = 2,
    HDESK_EV_RESIZE = 3,  /* x=新内容宽 y=新高（client 库已同步 surf.w/h） */
    HDESK_EV_TEXT   = 4   /* S3b-5: IME 提交文本（UTF-8 在 wire.title，用 poll_event_ex 读取） */
};

/* P1-2: 合成器窗口关闭动作（标题栏 X / Ctrl+W / 右键关闭）。
 * 与 ESC(27) 区分：Terminal 等应用可让 ESC 只作普通按键而不退出。 */
#define HDESK_KEY_CLOSE 0x9F

#define HDESK_CAP_RESIZE 1u

/* 客户端支持原生重排 resize（hdesk_set_resizable）时合成器发送 HDESK_EV_RESIZE。 */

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

/* 运行时调色板：与 desk_shell 的主题 1/2/3 同步（1=浅暖默认，2=深青，3=暖琥珀）。
 * 源码常量均按 0x00RRGGBB 书写（小端内存序即 BGRX）。 */
typedef struct {
    uint32_t bg, topbar, accent, window, title, border, text, muted;
    uint32_t btn, btnhot, ok, err;
    uint32_t field, row, row_alt, input;
} hui_palette_t;

extern hui_palette_t g_hui_pal;

/* 调色板宏指向运行时调色板；未调用 hui_theme_load() 时默认是主题 1 浅暖色。 */
#define HUI_COLOR_BG       (g_hui_pal.bg)
#define HUI_COLOR_TOPBAR   (g_hui_pal.topbar)
#define HUI_COLOR_ACCENT   (g_hui_pal.accent)
#define HUI_COLOR_WINDOW   (g_hui_pal.window)
#define HUI_COLOR_TITLE    (g_hui_pal.title)
#define HUI_COLOR_BORDER   (g_hui_pal.border)
#define HUI_COLOR_TEXT     (g_hui_pal.text)
#define HUI_COLOR_MUTED    (g_hui_pal.muted)
#define HUI_COLOR_BTN      (g_hui_pal.btn)
#define HUI_COLOR_BTN_HOT  (g_hui_pal.btnhot)
#define HUI_COLOR_OK       (g_hui_pal.ok)
#define HUI_COLOR_ERR      (g_hui_pal.err)
#define HUI_COLOR_FIELD    (g_hui_pal.field)
#define HUI_COLOR_ROW      (g_hui_pal.row)
#define HUI_COLOR_ROW_ALT  (g_hui_pal.row_alt)
#define HUI_COLOR_INPUT    (g_hui_pal.input)
#define HUI_COLOR_CURSOR   0x00FFFFFFu
#define HUI_COLOR_CURSOR2  0x00000000u

/* 桌面主题同步：读 /data/k2_theme（1..3），缺省或非法值回落主题 1。 */
int  hui_theme_read(void);
void hui_theme_apply(int theme);
void hui_theme_load(void);
int  hui_theme_poll(void);

/* S3c-2a: 高级配色后端（桌面合成器与 Settings/内置应用共用）。
 * /data/k2_colors.conf 为 16 字节定长覆盖写：accent=NN\nbg=NN\n
 *   accent: 00..07=8 组强调色预设，08=AUTO（桌面按壁纸取色），09=跟随主题
 *   bg:     00..08=9 组桌面背景色板，09=跟随主题
 * /data/k2_colors.auto 为 14 字节运行期结果：accent=RRGGBB\n（仅 AUTO 使用，
 * 由 desk_shell 在壁纸缓存就绪后采样写入，内置应用读取同步强调色）。 */
#define HUI_COLOR_CFG_PATH  "/data/k2_colors.conf"
#define HUI_COLOR_AUTO_PATH "/data/k2_colors.auto"
#define HUI_ACCENT_PRESET_COUNT 8
#define HUI_BG_PRESET_COUNT 9
#define HUI_COLOR_ACCENT_AUTO    8
#define HUI_COLOR_ACCENT_THEME   9
#define HUI_COLOR_BG_THEME       9

typedef struct {
    int accent; /* 0..7 预设，8 AUTO 壁纸取色，9 跟随主题 */
    int bg;     /* 0..8 背景色板，9 跟随主题 */
} hui_color_cfg_t;

extern const uint32_t hui_accent_presets[HUI_ACCENT_PRESET_COUNT];
extern const uint32_t hui_bg_presets[HUI_BG_PRESET_COUNT];

void hui_color_cfg_defaults(hui_color_cfg_t *out);
int  hui_color_cfg_load(hui_color_cfg_t *out);
int  hui_color_cfg_save(const hui_color_cfg_t *in);
int  hui_color_cfg_equal(const hui_color_cfg_t *a, const hui_color_cfg_t *b);
uint32_t hui_color_theme_accent(int theme);
uint32_t hui_color_theme_bg(int theme);
uint32_t hui_color_resolve_accent(const hui_color_cfg_t *cfg, int theme, uint32_t auto_rgb);
uint32_t hui_color_resolve_bg(const hui_color_cfg_t *cfg, int theme);
uint32_t hui_color_read_auto(void);
int  hui_color_write_auto(uint32_t rgb);
/* 6x4 网格（12.5% 边距）取饱和度最高的像素；无彩色时返回 0。 */
uint32_t hui_color_sample_wallpaper(const uint32_t *px, int w, int h, int stride);
/* 把壁纸采样色转成 AUTO 强调色：旋转主题强调色色相，保留其 S/L。 */
uint32_t hui_color_auto_from_sample(int theme, uint32_t sampled_rgb);
/* 强调色填充上的可读前景色（按压字对比度选深/浅）。 */
uint32_t hui_color_on_accent(uint32_t accent);
/* 将 /data/k2_colors.conf + .auto 应用到已载入主题默认值的调色板。 */
void hui_color_apply_palette(hui_palette_t *pal, int theme);

/* S3c-2c: 全局界面缩放（/data/k2_uiscale，100..200，默认 100）。
 * 所有 hui_* 绘制原语把逻辑坐标/字号换算为物理像素重绘（矢量字形不拉伸），
 * 客户端进程用 hui_theme_poll() 内建的 hui_ui_scale_poll() 感知变化后重绘。 */
#define HUI_UI_SCALE_PATH "/data/k2_uiscale"
int  hui_ui_scale_load(void);
int  hui_ui_scale_reload(void);
int  hui_ui_scale_poll(void);
int  hui_ui_scale_get(void);
void hui_ui_scale_set(int pct);
/* 通用像素表面（compositor 的 FB 和 app 的共享窗口缓冲共用同一套绘制函数）。 */
typedef struct {
    uint32_t *px;
    int w, h, stride;      /* 逻辑宽高（compositor 的 g_fb_surf 为物理宽高，scale=100） */
    int ui_scale_pct;      /* 0=跟随本进程 hui_ui_scale；>0=表面固定缩放（compositor 用） */
    int off_x, off_y;      /* S3c-2c: 逻辑坐标平移（Settings 滚动内容用） */
    int clip_x, clip_y, clip_w, clip_h; /* 物理像素裁剪矩形；clip_w<=0 表示不裁剪 */
} hui_surf_t;

/* 逻辑坐标裁剪（按表面 ui_scale 换算为物理裁剪矩形）；w/h<=0 表示清除裁剪。 */
void hui_surf_set_clip(hui_surf_t *s, int x, int y, int w, int h);
void hui_surf_clear_clip(hui_surf_t *s);

void hui_fill_rect(hui_surf_t *s, int x, int y, int w, int h, uint32_t color);
void hui_draw_text(hui_surf_t *s, int x, int y, const char *text, int scale, uint32_t color);
void hui_draw_frame(hui_surf_t *s, int x, int y, int w, int h, int t, uint32_t color);
void hui_draw_text_center(hui_surf_t *s, int x, int y, int w, const char *text,
                          int scale, uint32_t color);

/* S2b-3: hpdesk 同源字体/图标迁移到 ring3。
 * 字体默认加载 /fonts/DejaVuSans-Subset.ttf（ASCII，hpdesk 同名文件），
 * S3b-4 起同时加载 /fonts/HepuUI32.ttf 作为 UTF-8 中文回退字体；
 * 缺文件时所有 *_px 接口仍可用，自动回落到 5x7 点阵。
 * 带 _raw 的接口不经过语言目录翻译，用于文件名、文件内容等用户数据。 */
int  hui_font_init(void);
int  hui_font_init_path(const char *path);
int  hui_font_ready(void);
int  hui_text_width(const char *text, int px);
int  hui_text_width_raw(const char *text, int px);
void hui_draw_text_px(hui_surf_t *s, int x, int y, const char *text, int px, uint32_t color);
void hui_draw_text_px_raw(hui_surf_t *s, int x, int y, const char *text, int px, uint32_t color);
void hui_draw_text_center_px(hui_surf_t *s, int x, int y, int w, const char *text,
                             int px, uint32_t color);
void hui_draw_text_center_px_raw(hui_surf_t *s, int x, int y, int w, const char *text,
                                 int px, uint32_t color);
void hui_draw_text_mono_px(hui_surf_t *s, int x, int y, const char *text,
                           int px, int cell, uint32_t color);

/* S3b-4: 系统语言（/lang.conf，en|zh）与界面文案目录。
 * hui_theme_poll() 同时检测主题与语言变化；desk_shell 可单独调 hui_lang_poll()。
 * hui_lang_preview(-1) 取消向导预览，0=英文，1=中文。 */
int  hui_lang_is_zh(void);
int  hui_lang_poll(void);
void hui_lang_reload(void);
void hui_lang_preview(int lang);
const char *hui_tr(const char *en);
/* S3b-5: ring3 输入法配置（/data/ime.conf：mode=zh|en, candidates=5|7|9, freq=on|off）。 */
#define HUI_IME_CFG_PATH "/data/ime.conf"
int  hui_ime_cfg_load(int *mode, int *cand, int *freq);
int  hui_ime_cfg_save(int mode, int cand, int freq);

/* S3c-1: 显示外观配置（/data/k2_display.conf：shadow=0|1, cursor=0|1,
 * screensaver=00|01|05|10 分钟）。desk_shell 与 Settings Display 页共用。 */
#define HUI_DISPLAY_CFG_PATH "/data/k2_display.conf"
typedef struct {
    int shadow;          /* 1=窗口/卡片投影开启 */
    int cursor_theme;    /* 0=Classic Xcursor, 1=Modern 内置箭头 */
    int screensaver_min; /* 0=关闭, 1/5/10 分钟 */
} hui_display_cfg_t;
int  hui_display_cfg_load(hui_display_cfg_t *out);
int  hui_display_cfg_save(const hui_display_cfg_t *cfg);
int  hui_display_cfg_equal(const hui_display_cfg_t *a, const hui_display_cfg_t *b);
void hui_cursor_modern_draw(hui_surf_t *s, int x, int y, int scale_pct);
void hui_icon_bmp(hui_surf_t *s, int x, int y, int size, uint32_t color,
                  const uint32_t *bits);
void hui_icon_bmp64(hui_surf_t *s, int x, int y, int size, uint32_t color,
                    uint32_t bg, const uint64_t *bits);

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
/* 声明客户端支持原生重排 resize（未声明的旧应用仍由合成器缩放表面）。 */
int  hdesk_set_resizable(hdesk_t *d, int on);
int  hdesk_poll_event(hdesk_t *d, int *kind, int *code, int *x, int *y, int *buttons);
/* S3b-5: 额外带回 HDESK_EV_TEXT 的 UTF-8 文本（其余事件 text=""）。 */
int  hdesk_poll_event_ex(hdesk_t *d, int *kind, int *code, int *x, int *y, int *buttons,
                         char *text, int textcap);
/* S3b-5: 文本目标向合成器上报窗口本地光标矩形；输入法候选条据此跟随。 */
int  hdesk_set_text_caret(hdesk_t *d, int active, int x, int y, int h);
int  hdesk_commit(hdesk_t *d);
int  hdesk_close(hdesk_t *d);
void hdesk_fill_rect(hdesk_t *d, int x, int y, int w, int h, uint32_t color);
void hdesk_draw_text(hdesk_t *d, int x, int y, const char *text, int scale, uint32_t color);
void hdesk_draw_frame(hdesk_t *d, int x, int y, int w, int h, int t, uint32_t color);
int  hdesk_hit(int x, int y, int rx, int ry, int rw, int rh);

#endif /* HEPU_DESK_H */