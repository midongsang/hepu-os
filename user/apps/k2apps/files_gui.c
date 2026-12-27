/* ============================================================================
 * HepuOS P1-3 — files_gui：ring3 文件管理器（Files 基础增强）
 * 基础：ROOT/DATA/BIN、路径栏、修改日期/大小、右键菜单、重命名/新建/
 *       删除二次确认/属性（类型/时间/打开方式/权限）/只读查看器（文本+PNG）。
 * P1-3：名称/日期/大小排序升降序、名称过滤、多选 marks（勾选/全选/批量
 *       复制/批量删除）、网格视图 + PNG 缩略图缓存、复制/删除进度浮层与取消。
 *       列表/网格都支持 PgUp/PgDn/方向键滚动与窗口原生重排。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "../desk_shell/wp_png.h"
#include "../desk_shell/wp_jpeg.h"

#define INIT_W 720
#define INIT_H 460
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAX_ENT 96
#define MAX_CLIP MAX_ENT
#define MAX_THUMB 12
#define THUMB_W 48
#define THUMB_H 36
#define ROW_H 23
#define GRID_CW 108
#define GRID_CH 82
#define GRID_GAP 8
#define O_WRONLY 1
#define O_CREAT  0x40
#define EDITOR_REQ "/data/k2_editor_request"
#define TAB_MAX 4
#define QUICK_MAX 6
#define TREE_MAX 64
#define TREE_ROW_H 19
#define TREE_W 136
#define TAB_H 24
#define SEARCH_MAX_DIRS 64
#define DRAG_THRESH 8

typedef struct { const char *label; const char *path; } nav_t;
static const nav_t g_nav[3] = {
    {"ROOT", "/"}, {"DATA", "/data"}, {"BIN", "/bin"}
};

/* ------------------------------ 动态布局 ------------------------------ */
static int g_nav_x[3];
static int g_nav_w, g_nav_y, g_nav_h;
static int g_refresh_x, g_refresh_y, g_refresh_w, g_refresh_h;
static int g_view_x, g_sort_x, g_dir_x, g_all_x, g_ctrl_y, g_ctrl_h;
static int g_ctrl_view_w, g_ctrl_sort_w, g_ctrl_dir_w, g_ctrl_all_w;
static int g_path_x, g_path_y, g_path_w, g_path_h;
static int g_head_y, g_row_y0, g_tb_rows;
static int g_tab_y, g_tab_h, g_tab_w;
static int g_quick_x, g_quick_y, g_quick_w, g_quick_h;
static int g_search_x, g_search_y, g_search_w, g_search_h;
static int g_tree_visible, g_tree_x, g_tree_y, g_tree_w, g_tree_h;
static int g_grid_top;

/* ------------------------------ 数据 ------------------------------ */
static char g_path[160] = "/";
static char g_raw_names[MAX_ENT][64];
static char g_raw_types[MAX_ENT];
static uint32_t g_raw_sizes[MAX_ENT];
static uint32_t g_raw_modes[MAX_ENT];
static uint32_t g_raw_mtime[MAX_ENT];
static uint32_t g_raw_ctime[MAX_ENT];
static int g_raw_count;
static int g_total;

/* 当前视图（排序 + 过滤后的可见条目，容量 MAX_ENT）。 */
static char g_names[MAX_ENT][64];
static char g_types[MAX_ENT];
static uint32_t g_sizes[MAX_ENT];
static uint32_t g_modes[MAX_ENT];
static uint32_t g_mtime[MAX_ENT];
static uint32_t g_ctime[MAX_ENT];
static int g_count;
static int g_status;
static char g_err[80];
static int g_need_draw;
static int g_ticks;
static int g_scroll;
static unsigned char g_marked[MAX_ENT];

enum { SORT_NAME = 0, SORT_DATE = 1, SORT_SIZE = 2 };
static int g_sort_mode = SORT_NAME;
static int g_sort_desc = 0;
static int g_grid_view = 0;
static char g_filter[48];
static int g_filter_len;
static int g_filter_focus;

/* P2-1b：多标签（每标签保存路径/视图/排序/过滤/滚动）。 */
typedef struct {
    char path[160];
    int scroll;
    int grid_view;
    int sort_mode;
    int sort_desc;
    char filter[48];
    int filter_len;
} tab_state_t;
static tab_state_t g_tabs[TAB_MAX];
static int g_tab_count = 1;
static int g_tab_cur = 0;

/* P2-1b：快捷目录（/hs-quick.txt 持久化，最多 6 个）。 */
static char g_quick[QUICK_MAX][160];
static int g_quick_n;

/* P2-1b：左侧目录树（扁平数组，展开/收起/定位当前目录）。 */
static char g_tree_path[TREE_MAX][160];
static char g_tree_label[TREE_MAX][64];
static signed char g_tree_depth[TREE_MAX];
static unsigned char g_tree_exp[TREE_MAX];
static int g_tree_n;
static int g_tree_sel = -1;
static int g_tree_scroll;
static int g_last_mx, g_last_my;

/* P2-1b：递归搜索结果（g_raw_* 复用为结果，g_path 仍为搜索根）。 */
static int g_search_mode;
static char g_search_query[48];
static int g_search_dirs;
static int g_search_trunc;

/* P2-1b：鼠标拖拽移动（按下待定/拖拽中 + 当前悬停目标）。 */
static int g_drag_state;
static int g_drag_row = -1;
static int g_drag_x0, g_drag_y0, g_drag_x, g_drag_y;
static int g_drop_tree = -1;
static int g_drop_row = -1;

/* 右键菜单（动态项） */
enum {
    ACT_NONE = 0, ACT_OPEN, ACT_VIEW, ACT_EDITOR, ACT_COPY, ACT_PASTE,
    ACT_RENAME, ACT_DELETE, ACT_PROPS, ACT_NEWFILE, ACT_NEWFOLDER,
    ACT_REFRESH, ACT_CANCEL, ACT_MARK, ACT_COPY_MARKED, ACT_DELETE_MARKED,
    ACT_CLEAR_MARKS
};
static int g_ctx_open;
static int g_ctx_row;
static int g_ctx_x, g_ctx_y;
static int g_ctx_n;
static int g_ctx_ids[14];
static char g_ctx_labels[14][28];
#define CTX_W 184
#define CTX_ITEM_H 26

/* 剪贴板：单文件或 marks 批量复制（复制非剪切） */
static int g_clip_count;
static char g_clip_path[MAX_CLIP][220];
static char g_clip_name[MAX_CLIP][64];
static int g_clip_isdir[MAX_CLIP];

/* 输入提示浮层 */
enum { PR_NONE = 0, PR_RENAME, PR_NEWFILE, PR_NEWFOLDER, PR_SEARCH };
static int g_prompt_open;
static int g_prompt_kind;
static int g_prompt_row;
static char g_prompt_title[64];
static char g_prompt_buf[64];
static int g_prompt_len;

/* 删除确认浮层 */
static int g_confirm_del;
static int g_confirm_mode; /* 0=单行 1=marked 批量 */
static int g_confirm_row;
static int g_confirm_count;
static char g_confirm_name[64];

/* 属性浮层 */
static int g_props_open;
static int g_prop_row;
static char g_prop_name[64];
static char g_prop_path[200];
static uint32_t g_prop_mode;
static uint32_t g_prop_size;
static uint32_t g_prop_mtime, g_prop_ctime;
static int g_prop_isdir;
static char g_prop_type[48];
static const char *g_prop_openwith;
static int g_prop_perm;
static char g_msg[96];
static int g_msg_ticks = -10000;

/* 只读查看器浮层 */
static int g_view_open;
static char g_view_name[64];
static char g_view_buf[4097];
static int g_view_len;
static int g_view_trunc;
static int g_view_png;   /* 0 text / 1 PNG / 2 JPEG */
static int g_view_scroll;
static wp_png_image_t g_view_img;
static wp_jpeg_image_t g_view_jpeg_img;
#define VIEW_LINES 200
#define VIEW_LINE_CH 96
static char g_vlines[VIEW_LINES][VIEW_LINE_CH];
static int g_vline_count;
#define VIEW_TEXT_MAX 4096

/* PNG 缩略图缓存（网格视图） */
typedef struct {
    int valid;
    int ok;
    char key[220];
    uint32_t px[THUMB_W * THUMB_H];
} thumb_t;
static thumb_t g_thumbs[MAX_THUMB];
static int g_thumb_next;
/* P1-3：网格首帧只画占位，PNG 解码放到已提交首帧之后逐张补；避免打开/粘贴
 * 新目录时在清屏与解码之间长时间只显示空白窗口（实测 1024x768 PNG 解码约 1s）。 */
static int g_thumb_pending;
static char g_thumb_pending_path[220];

/* 进度浮层与取消 */
static hdesk_t *g_desk;
static int g_prev_buttons;
static int g_prog_active;
static int g_prog_cancel;
static int g_prog_done;
static int g_prog_total;
static int g_prog_ticks;
static int g_prog_last_draw;
static int g_prog_anim;
static char g_prog_title[40];
static char g_prog_detail[128];

static int streq(const char *a, const char *b) { return strcmp(a, b) == 0; }
static void note_msg(const char *s);
static const char *file_ext(const char *name);
static int ext_is(const char *ext, const char *a);
static void tree_sync(void);
static void tabs_store(void);
static void clamp_scroll(void);
static int list_visible_rows(void);
static int files_list_bottom(void);
static int delete_tree_prog(const char *path, char type, int depth);
static void load_dir(const char *path);
static void navigate_to(const char *path);

static void copy_str(char *d, int cap, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}

static void append_str(char *d, int cap, const char *s)
{
    int n = (int)strlen(d);
    for (int i = 0; s && s[i] && n < cap - 1; i++) d[n++] = s[i];
    d[n] = 0;
}

static void append_int(char *d, int cap, int v)
{
    char nb[16];
    itoa(v, nb, 10);
    append_str(d, cap, nb);
}

static void path_up(char *p)
{
    int n = (int)strlen(p);
    if (n <= 1) { strcpy(p, "/"); return; }
    while (n > 1 && p[n - 1] == '/') n--;
    while (n > 1 && p[n - 1] != '/') n--;
    if (n > 1) n--;
    p[n] = 0;
    if (p[0] == 0) strcpy(p, "/");
}

static void path_join(char *out, int cap, const char *base, const char *name)
{
    if (streq(name, "..")) {
        copy_str(out, cap, base);
        path_up(out);
        return;
    }
    int pos = 0;
    int bl = (int)strlen(base);
    for (int i = 0; i < bl && pos < cap - 1; i++) out[pos++] = base[i];
    if (pos == 0 || out[pos - 1] != '/') {
        if (pos < cap - 1) out[pos++] = '/';
    }
    for (int i = 0; name[i] && pos < cap - 1; i++) out[pos++] = name[i];
    out[pos] = 0;
}

static int stat_raw(const char *path, uint32_t *mode, uint32_t *size,
                    uint32_t *mtime, uint32_t *ctime, uint32_t *atime)
{
    uint64_t sb[18];
    for (int i = 0; i < 18; i++) sb[i] = 0;
    int rc = (int)syscall2(SYS_STAT, (uint64_t)(uintptr_t)path,
                           (uint64_t)(uintptr_t)sb);
    const unsigned char *b = (const unsigned char *)sb;
    if (rc != 0) return -1;
    uint32_t m = 0, sz = 0;
    uint64_t mt = 0, ct = 0, at = 0;
    for (int i = 0; i < 4; i++) {
        m  |= (uint32_t)b[24 + i] << (i * 8);
        sz |= (uint32_t)b[48 + i] << (i * 8);
    }
    for (int i = 0; i < 8; i++) {
        mt |= (uint64_t)b[88 + i] << (i * 8);
        ct |= (uint64_t)b[104 + i] << (i * 8);
        at |= (uint64_t)b[72 + i] << (i * 8);
    }
    if (mode) *mode = m;
    if (size) *size = sz;
    if (mtime) *mtime = (uint32_t)mt;
    if (ctime) *ctime = (uint32_t)ct;
    if (atime) *atime = (uint32_t)at;
    return 0;
}

static int path_exists(const char *p)
{
    uint32_t m = 0;
    return stat_raw(p, &m, 0, 0, 0, 0) == 0;
}

static void path_dirname(const char *full, char *out, int cap)
{
    copy_str(out, cap, full);
    int n = (int)strlen(out);
    while (n > 1 && out[n - 1] != '/') n--;
    if (n <= 1) { copy_str(out, cap, "/"); return; }
    out[n - 1] = 0;
    if (!out[0]) copy_str(out, cap, "/");
}

/* 读取目录中的名字（跳过 . / ..），调用方按需筛选目录或匹配；返回条数，<0 失败。 */
static int dir_scan(const char *dir, char names[][64], char *types, int max)
{
    static char dbuf[8192];
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)dir,
                          (uint64_t)(uintptr_t)dbuf, sizeof(dbuf));
    if (n < 0) return -1;
    int cnt = 0, off = 0;
    while (off + 2 < n) {
        const char *name = dbuf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = dbuf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (cnt >= max) continue;
        int k = 0;
        for (; k < nl && k < 63; k++) names[cnt][k] = name[k];
        names[cnt][k] = 0;
        types[cnt] = t;
        cnt++;
    }
    return cnt;
}

static int is_image_name(const char *name)
{
    const char *e = file_ext(name);
    return ext_is(e, "png") || ext_is(e, "jpg") || ext_is(e, "jpeg");
}

static int is_image_magic(const unsigned char *b, int n)
{
    if (n >= 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return 1;
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return 2;
    return 0;
}

/* ------------------------------ 快捷目录 ------------------------------ */
static void quick_defaults(void)
{
    static const char *const d[4] = {"/", "/usr", "/fonts", "/usr/share"};
    g_quick_n = 0;
    for (int i = 0; i < 4; i++) copy_str(g_quick[g_quick_n++], 160, d[i]);
}

static void quick_save(void)
{
    char out[QUICK_MAX * 160 + 16];
    int n = 0;
    for (int i = 0; i < g_quick_n; i++) {
        for (int k = 0; g_quick[i][k] && n < (int)sizeof(out) - 2; k++) out[n++] = g_quick[i][k];
        out[n++] = '\n';
    }
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)"/hs-quick.txt");
    int fd = open("/hs-quick.txt", O_WRONLY | O_CREAT);
    if (fd >= 0) {
        if (n > 0) write(fd, out, (size_t)n);
        close(fd);
    }
}

static void quick_load(void)
{
    char buf[QUICK_MAX * 160 + 64];
    int fd = open("/hs-quick.txt", 0);
    int n = 0;
    if (fd >= 0) {
        n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
    }
    if (n <= 0) { quick_defaults(); return; }
    buf[n] = 0;
    g_quick_n = 0;
    int i = 0;
    while (i < n && g_quick_n < QUICK_MAX) {
        while (i < n && (buf[i] == '\n' || buf[i] == '\r' || buf[i] == ' ')) i++;
        int st = i;
        while (i < n && buf[i] != '\n' && buf[i] != '\r') i++;
        int len = i - st;
        if (len < 1 || len >= 160 || buf[st] != '/') continue;
        int k = 0;
        for (; k < len; k++) g_quick[g_quick_n][k] = buf[st + k];
        g_quick[g_quick_n][k] = 0;
        g_quick_n++;
    }
    if (g_quick_n == 0) quick_defaults();
}

/* 一个按钮兼顾钉上与取消（与 hpdesk 基线一致）。 */
static void quick_toggle_here(void)
{
    for (int i = 0; i < g_quick_n; i++) {
        if (streq(g_quick[i], g_path)) {
            for (int k = i; k + 1 < g_quick_n; k++) copy_str(g_quick[k], 160, g_quick[k + 1]);
            g_quick_n--;
            quick_save();
            note_msg("UNPINNED FROM SHORTCUTS");
            printf("[FILES-GUI] quick unpin path=%s n=%d\n", g_path, g_quick_n);
            return;
        }
    }
    if (g_quick_n >= QUICK_MAX) {
        for (int k = 0; k + 1 < QUICK_MAX; k++) copy_str(g_quick[k], 160, g_quick[k + 1]);
        g_quick_n = QUICK_MAX - 1;
    }
    copy_str(g_quick[g_quick_n++], 160, g_path);
    quick_save();
    note_msg("PINNED TO SHORTCUTS");
    printf("[FILES-GUI] quick pin path=%s n=%d\n", g_path, g_quick_n);
}

static const char *quick_label(int i, char *out, int cap)
{
    const char *p = g_quick[i];
    if (streq(p, "/")) { copy_str(out, cap, "/"); return out; }
    const char *slash = p;
    for (const char *q = p; *q; q++) if (*q == '/') slash = q;
    copy_str(out, cap, slash + 1);
    if (!out[0]) copy_str(out, cap, "/");
    return out;
}

/* 返回 0..n-1 快捷目录，QUICK_MAX 表示钉/取消按钮，-1 空白。 */
static int quick_hit_test(int x, int y)
{
    if (y < g_quick_y || y >= g_quick_y + g_quick_h) return -1;
    int lx = g_quick_x + 2;
    int limit = g_search_x - 6;
    for (int i = 0; i < g_quick_n; i++) {
        char lb[24];
        quick_label(i, lb, sizeof(lb));
        int lw = hui_text_width_raw(lb, 12) + 12;
        if (lx + lw > limit) break;
        if (x >= lx && x < lx + lw) return i;
        lx += lw + 4;
    }
    if (lx + 18 <= limit && x >= lx && x < lx + 18) return QUICK_MAX;
    return -1;
}

static void files_layout(void)
{
    g_tab_y = 4; g_tab_h = TAB_H; g_tab_w = 84;
    if (g_win_w >= 660) {
        g_tb_rows = 1;
        g_nav_w = 78; g_nav_y = g_tab_y + g_tab_h + 4; g_nav_h = 26;
        for (int i = 0; i < 3; i++) g_nav_x[i] = 10 + i * 82;
        g_refresh_w = 94; g_refresh_x = g_win_w - 104; g_refresh_y = g_nav_y; g_refresh_h = 26;
        g_ctrl_y = g_nav_y; g_ctrl_h = 26;
        g_view_x = 258; g_ctrl_view_w = 58;
        g_sort_x = 320; g_ctrl_sort_w = 100;
        g_dir_x = 424; g_ctrl_dir_w = 52;
        g_all_x = 480; g_ctrl_all_w = 72;
        g_path_x = 10; g_path_y = g_nav_y + g_nav_h + 4; g_path_w = g_win_w - 20; g_path_h = 26;
    } else {
        g_tb_rows = 2;
        g_nav_w = 54; g_nav_y = g_tab_y + g_tab_h + 4; g_nav_h = 24;
        for (int i = 0; i < 3; i++) g_nav_x[i] = 8 + i * 60;
        g_refresh_w = 80; g_refresh_x = g_win_w - 88; g_refresh_y = g_nav_y; g_refresh_h = 24;
        g_ctrl_y = g_nav_y + g_nav_h + 4; g_ctrl_h = 24;
        g_view_x = 8; g_ctrl_view_w = 52;
        g_sort_x = 66; g_ctrl_sort_w = 96;
        g_dir_x = 168; g_ctrl_dir_w = 44;
        g_all_x = 218; g_ctrl_all_w = 64;
        g_path_x = 8; g_path_y = g_ctrl_y + g_ctrl_h + 4; g_path_w = g_win_w - 16; g_path_h = 24;
    }
    g_quick_x = g_path_x; g_quick_w = g_path_w;
    g_quick_y = g_path_y + g_path_h + 3; g_quick_h = 22;
    g_search_w = (g_win_w >= 520) ? 70 : 54;
    g_search_h = g_quick_h;
    g_search_x = g_win_w - g_path_x - g_search_w; g_search_y = g_quick_y;
    g_head_y = g_quick_y + g_quick_h + 4;
    g_row_y0 = g_head_y + 18;
    g_grid_top = g_head_y;
    g_tree_visible = (g_win_w >= 560) ? 1 : 0;
    g_tree_x = 8; g_tree_y = g_grid_top; g_tree_w = TREE_W;
    g_tree_h = g_win_h - 24 - g_tree_y;
    if (g_tree_h < 40) g_tree_h = 40;
}

static void filter_rect(int *fx, int *fy, int *fw, int *fh)
{
    int w = g_win_w >= 660 ? 220 : (g_win_w >= 480 ? 160 : 128);
    *fw = w;
    *fx = g_win_w - g_path_x - w;
    *fy = g_path_y;
    *fh = g_path_h;
}

static int list_visible_rows(void)
{
    int bottom = g_win_h - 24;
    int rows = (bottom - g_row_y0) / ROW_H;
    if (rows < 1) rows = 1;
    return rows;
}

static int content_x0(void)
{
    return g_tree_visible ? (g_tree_x + g_tree_w + 8) : 12;
}

static void grid_geom(int *cols, int *rows, int *top)
{
    int t = g_grid_top;
    int bottom = g_win_h - 24;
    int area = bottom - t;
    if (area < GRID_CH) area = GRID_CH;
    int x0 = content_x0();
    int c = (g_win_w - x0 - 10 + GRID_GAP) / (GRID_CW + GRID_GAP);
    if (c < 1) c = 1;
    if (c > MAX_ENT) c = MAX_ENT;
    int r = (area + GRID_GAP) / (GRID_CH + GRID_GAP);
    if (r < 1) r = 1;
    *cols = c;
    *rows = r;
    if (top) *top = t;
}

static int grid_item_at(int x, int y)
{
    int cols, rows, top;
    grid_geom(&cols, &rows, &top);
    int x0 = content_x0();
    if (x < x0 || y < top) return -1;
    int col = (x - x0) / (GRID_CW + GRID_GAP);
    int row = (y - top) / (GRID_CH + GRID_GAP);
    if (col < 0 || col >= cols || row < 0 || row >= rows) return -1;
    int cx = x0 + col * (GRID_CW + GRID_GAP);
    int cy = top + row * (GRID_CH + GRID_GAP);
    if (x >= cx + GRID_CW || y >= cy + GRID_CH) return -1;
    if (cy + GRID_CH > g_win_h - 24) return -1;
    int idx = g_scroll + row * cols + col;
    if (idx < 0 || idx >= g_count) return -1;
    return idx;
}

static void grid_cell_rect(int item, int *cx, int *cy)
{
    int cols, rows, top;
    grid_geom(&cols, &rows, &top);
    int rel = item - g_scroll;
    if (rel < 0) rel = 0;
    int col = rel % cols, row = rel / cols;
    *cx = content_x0() + col * (GRID_CW + GRID_GAP);
    *cy = top + row * (GRID_CH + GRID_GAP);
}

static int list_row_at(int x, int y)
{
    int x0 = content_x0();
    if (x < x0 || x >= g_win_w - 12) return -1;
    if (y < g_row_y0 || y >= files_list_bottom() || y >= g_win_h - 24) return -1;
    int vi = (y - g_row_y0) / ROW_H;
    if (vi < 0 || vi >= list_visible_rows()) return -1;
    int ry = g_row_y0 + vi * ROW_H;
    if (y >= ry + ROW_H - 2) return -1;
    int row = g_scroll + vi;
    if (row < 0 || row >= g_count) return -1;
    return row;
}

static void note_msg(const char *s);

static void clear_marks(void)
{
    for (int i = 0; i < MAX_ENT; i++) g_marked[i] = 0;
}

static int marked_count(void)
{
    int n = 0;
    for (int i = 0; i < g_count && i < MAX_ENT; i++) if (g_marked[i]) n++;
    return n;
}

static void toggle_mark(int row)
{
    if (row < 0 || row >= g_count) return;
    if (streq(g_names[row], "..")) { note_msg("CANNOT MARK .."); return; }
    g_marked[row] = g_marked[row] ? 0 : 1;
    printf("[FILES-GUI] mark row=%d name=%s marked=%d total=%d\n",
           row, g_names[row], g_marked[row], marked_count());
}

static int name_cmp(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && b[i]) {
        unsigned char ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca >= 'a' && ca <= 'z') ca = (unsigned char)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (unsigned char)(cb - 32);
        if (ca != cb) return ca < cb ? -1 : 1;
        i++;
    }
    if (a[i]) return 1;
    if (b[i]) return -1;
    return 0;
}

static int filter_matches(const char *name)
{
    if (g_filter_len <= 0 || !g_filter[0]) return 1;
    int nl = (int)strlen(name);
    if (g_filter_len > nl) return 0;
    for (int i = 0; i + g_filter_len <= nl; i++) {
        int ok = 1;
        for (int k = 0; k < g_filter_len; k++) {
            unsigned char a = (unsigned char)name[i + k];
            unsigned char b = (unsigned char)g_filter[k];
            if (a >= 'a' && a <= 'z') a = (unsigned char)(a - 32);
            if (b >= 'a' && b <= 'z') b = (unsigned char)(b - 32);
            if (a != b) { ok = 0; break; }
        }
        if (ok) return 1;
    }
    return 0;
}

static int sort_cmp_raw(int ia, int ib)
{
    int c = 0;
    if (g_sort_mode == SORT_DATE) {
        if (g_raw_mtime[ia] != g_raw_mtime[ib])
            c = g_raw_mtime[ia] < g_raw_mtime[ib] ? -1 : 1;
    } else if (g_sort_mode == SORT_SIZE) {
        if (g_raw_sizes[ia] != g_raw_sizes[ib])
            c = g_raw_sizes[ia] < g_raw_sizes[ib] ? -1 : 1;
    } else {
        c = name_cmp(g_raw_names[ia], g_raw_names[ib]);
    }
    if (c == 0) c = name_cmp(g_raw_names[ia], g_raw_names[ib]);
    return g_sort_desc ? -c : c;
}

/* 从 raw 数组重建当前可见列表（应用名称过滤与排序）。 */
static void rebuild_view(void)
{
    int order[MAX_ENT];
    int n = 0;
    for (int i = 0; i < g_raw_count && i < MAX_ENT; i++) {
        if (filter_matches(g_raw_names[i])) order[n++] = i;
    }
    for (int i = 1; i < n; i++) {
        int key = order[i];
        int j = i - 1;
        while (j >= 0 && sort_cmp_raw(order[j], key) > 0) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }
    g_count = n;
    for (int k = 0; k < n; k++) {
        int r = order[k];
        copy_str(g_names[k], 64, g_raw_names[r]);
        g_types[k] = g_raw_types[r];
        g_sizes[k] = g_raw_sizes[r];
        g_modes[k] = g_raw_modes[r];
        g_mtime[k] = g_raw_mtime[r];
        g_ctime[k] = g_raw_ctime[r];
    }
    clear_marks();
    g_scroll = 0;
    g_ctx_open = 0;
}

static void load_dir(const char *path)
{
    static char buf[8192];
    g_search_mode = 0;
    g_search_query[0] = 0;
    g_search_dirs = 0;
    g_search_trunc = 0;
    g_raw_count = 0;
    g_count = 0;
    g_total = 0;
    g_status = 0;
    g_err[0] = 0;
    g_ctx_open = 0;
    g_props_open = 0;
    g_prompt_open = 0;
    g_confirm_del = 0;
    g_view_open = 0;
    g_scroll = 0;
    clear_marks();
    /* 缩略图缓存按完整路径复用（LRU 覆盖），不随刷新/切目录整批作废。 */
    g_thumb_pending = 0;
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) {
        strcpy(g_err, "READDIR FAILED");
        g_status = 1;
        return;
    }
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".")) continue;
        g_total++;
        if (g_raw_count < MAX_ENT) {
            int r = g_raw_count;
            int k = 0;
            for (; k < nl && k < 63; k++) g_raw_names[r][k] = name[k];
            g_raw_names[r][k] = 0;
            g_raw_types[r] = t;
            g_raw_sizes[r] = 0;
            g_raw_modes[r] = 0;
            g_raw_mtime[r] = 0;
            g_raw_ctime[r] = 0;
            char full[220];
            path_join(full, sizeof(full), path, g_raw_names[r]);
            (void)stat_raw(full, &g_raw_modes[r], &g_raw_sizes[r],
                           &g_raw_mtime[r], &g_raw_ctime[r], 0);
            g_raw_count++;
        }
    }
    rebuild_view();
    tree_sync();
}

static void navigate_to(const char *path)
{
    copy_str(g_path, sizeof(g_path), path);
    g_filter[0] = 0;
    g_filter_len = 0;
    g_filter_focus = 0;
    g_scroll = 0;
    g_drag_state = 0;
    g_drop_tree = -1;
    g_drop_row = -1;
    printf("[FILES-GUI] cd %s\n", g_path);
    load_dir(g_path);
    g_need_draw = 1;
}

/* ------------------------------ 多标签 ------------------------------ */
static void tabs_store(void)
{
    if (g_tab_cur < 0 || g_tab_cur >= g_tab_count) return;
    tab_state_t *t = &g_tabs[g_tab_cur];
    copy_str(t->path, sizeof(t->path), g_path);
    t->scroll = g_scroll;
    t->grid_view = g_grid_view;
    t->sort_mode = g_sort_mode;
    t->sort_desc = g_sort_desc;
    copy_str(t->filter, sizeof(t->filter), g_filter);
    t->filter_len = g_filter_len;
}

static void tabs_restore(int idx)
{
    if (idx < 0 || idx >= g_tab_count) return;
    g_tab_cur = idx;
    tab_state_t *t = &g_tabs[idx];
    copy_str(g_path, sizeof(g_path), t->path[0] ? t->path : "/");
    g_grid_view = t->grid_view;
    g_sort_mode = t->sort_mode;
    g_sort_desc = t->sort_desc;
    copy_str(g_filter, sizeof(g_filter), t->filter);
    g_filter_len = t->filter_len;
    if (g_filter_len > (int)sizeof(g_filter) - 1) g_filter_len = (int)sizeof(g_filter) - 1;
    g_filter[g_filter_len] = 0;
    g_filter_focus = 0;
    load_dir(g_path);
    g_scroll = t->scroll;
    clamp_scroll();
    printf("[FILES-GUI] tab switch idx=%d/%d path=%s view=%s sort=%s filter=%s\n",
           idx + 1, g_tab_count, g_path, g_grid_view ? "grid" : "list",
           g_sort_mode == SORT_DATE ? "date" : (g_sort_mode == SORT_SIZE ? "size" : "name"),
           g_filter);
    g_need_draw = 1;
}

static void tab_new(void)
{
    if (g_tab_count >= TAB_MAX) { note_msg("MAX 4 TABS"); printf("[FILES-GUI] tab new rejected max=%d\n", g_tab_count); return; }
    tabs_store();
    int idx = g_tab_count++;
    tab_state_t *t = &g_tabs[idx];
    copy_str(t->path, sizeof(t->path), "/");
    t->scroll = 0; t->grid_view = g_grid_view;
    t->sort_mode = g_sort_mode; t->sort_desc = g_sort_desc;
    t->filter[0] = 0; t->filter_len = 0;
    printf("[FILES-GUI] tab new idx=%d/%d path=/\n", idx + 1, g_tab_count);
    tabs_restore(idx);
}

static void tab_close(void)
{
    if (g_tab_count <= 1) { note_msg("LAST TAB"); printf("[FILES-GUI] tab close rejected last=1\n"); return; }
    tabs_store();
    for (int i = g_tab_cur; i + 1 < g_tab_count; i++) g_tabs[i] = g_tabs[i + 1];
    g_tab_count--;
    if (g_tab_cur >= g_tab_count) g_tab_cur = g_tab_count - 1;
    printf("[FILES-GUI] tab close cur=%d/%d\n", g_tab_cur + 1, g_tab_count);
    tabs_restore(g_tab_cur);
}

static void tab_label_at(int i, char *out, int cap)
{
    const char *p = g_tabs[i].path[0] ? g_tabs[i].path : "/";
    if (streq(p, "/")) { copy_str(out, cap, "ROOT"); return; }
    const char *slash = p;
    for (const char *q = p; *q; q++) if (*q == '/') slash = q;
    copy_str(out, cap, slash + 1);
    if (!out[0]) copy_str(out, cap, "ROOT");
}

/* 返回 tab 索引；-2 = 新建 + 按钮；-1 = 空白。close_out 表示命中标签右侧 x。 */
static int tab_hit_test(int x, int y, int *close_out)
{
    if (close_out) *close_out = 0;
    if (y < g_tab_y || y >= g_tab_y + g_tab_h) return -1;
    for (int i = 0; i < g_tab_count; i++) {
        int tx = 10 + i * (g_tab_w + 4);
        if (x >= tx && x < tx + g_tab_w) {
            if (close_out && x >= tx + g_tab_w - 16) *close_out = 1;
            return i;
        }
    }
    int nx = 10 + g_tab_count * (g_tab_w + 4);
    if (g_tab_count < TAB_MAX && x >= nx && x < nx + 24) return -2;
    return -1;
}

/* ------------------------------ 左侧目录树 ------------------------------ */
static void tree_insert(int at, const char *path, const char *label, int depth)
{
    if (g_tree_n >= TREE_MAX || at < 0 || at > g_tree_n) return;
    for (int i = g_tree_n; i > at; i--) {
        copy_str(g_tree_path[i], sizeof(g_tree_path[i]), g_tree_path[i - 1]);
        copy_str(g_tree_label[i], sizeof(g_tree_label[i]), g_tree_label[i - 1]);
        g_tree_depth[i] = g_tree_depth[i - 1];
        g_tree_exp[i] = g_tree_exp[i - 1];
    }
    copy_str(g_tree_path[at], sizeof(g_tree_path[at]), path);
    copy_str(g_tree_label[at], sizeof(g_tree_label[at]), label);
    g_tree_depth[at] = (signed char)depth;
    g_tree_exp[at] = 0;
    g_tree_n++;
    if (g_tree_sel >= at) g_tree_sel++;
}

static void tree_expand_node(int i)
{
    if (i < 0 || i >= g_tree_n || g_tree_exp[i]) return;
    static char nm[TREE_MAX][64];
    static char tp[TREE_MAX];
    int n = dir_scan(g_tree_path[i], nm, tp, TREE_MAX);
    if (n < 0) n = 0;
    char dirs[TREE_MAX][64];
    int m = 0;
    for (int k = 0; k < n && k < TREE_MAX; k++) {
        if (tp[k] != 'd') continue;
        copy_str(dirs[m++], 64, nm[k]);
    }
    for (int a = 1; a < m; a++) {
        char key[64];
        copy_str(key, 64, dirs[a]);
        int b = a - 1;
        while (b >= 0 && name_cmp(dirs[b], key) > 0) { copy_str(dirs[b + 1], 64, dirs[b]); b--; }
        copy_str(dirs[b + 1], 64, key);
    }
    g_tree_exp[i] = 1;
    int at = i + 1;
    for (int k = 0; k < m && g_tree_n < TREE_MAX; k++) {
        char full[160];
        path_join(full, sizeof(full), g_tree_path[i], dirs[k]);
        tree_insert(at++, full, dirs[k], (int)g_tree_depth[i] + 1);
    }
}

static void tree_collapse_node(int i)
{
    if (i < 0 || i >= g_tree_n || !g_tree_exp[i]) return;
    int end = i + 1;
    while (end < g_tree_n && g_tree_depth[end] > g_tree_depth[i]) end++;
    int removed = end - (i + 1);
    if (removed > 0) {
        for (int k = end; k < g_tree_n; k++) {
            copy_str(g_tree_path[k - removed], sizeof(g_tree_path[0]), g_tree_path[k]);
            copy_str(g_tree_label[k - removed], sizeof(g_tree_label[0]), g_tree_label[k]);
            g_tree_depth[k - removed] = g_tree_depth[k];
            g_tree_exp[k - removed] = g_tree_exp[k];
        }
        g_tree_n -= removed;
        if (g_tree_sel > i) g_tree_sel = i;
    }
    g_tree_exp[i] = 0;
}

static void tree_reveal_current(void)
{
    g_tree_sel = 0;
    int cur = 0;
    if (streq(g_path, "/")) return;
    const char *p = g_path;
    if (*p == '/') p++;
    while (*p) {
        char comp[64];
        int len = 0;
        while (p[len] && p[len] != '/' && len < 63) { comp[len] = p[len]; len++; }
        comp[len] = 0;
        p += len;
        while (*p == '/') p++;
        tree_expand_node(cur);
        int found = -1;
        for (int i = cur + 1; i < g_tree_n; i++) {
            if (g_tree_depth[i] <= g_tree_depth[cur]) break;
            if (g_tree_depth[i] == g_tree_depth[cur] + 1 && streq(g_tree_label[i], comp)) { found = i; break; }
        }
        if (found < 0) return;
        cur = found;
        g_tree_sel = cur;
    }
    /* 当前目录本身也展开，让用户直接看到其子目录 */
    tree_expand_node(cur);
    {
        int end = cur + 1;
        int vis = g_tree_h / TREE_ROW_H;
        while (end < g_tree_n && g_tree_depth[end] > g_tree_depth[cur]) end++;
        if (vis < 1) vis = 1;
        if (end - 1 >= g_tree_scroll + vis) g_tree_scroll = end - vis;
        if (g_tree_scroll > cur) g_tree_scroll = cur;
        if (g_tree_scroll < 0) g_tree_scroll = 0;
    }
}

static void tree_sync(void)
{
    static char exp_paths[TREE_MAX][160];
    int en = 0;
    for (int i = 0; i < g_tree_n && en < TREE_MAX; i++) {
        if (g_tree_exp[i]) copy_str(exp_paths[en++], 160, g_tree_path[i]);
    }
    g_tree_n = 0;
    g_tree_sel = -1;
    tree_insert(0, "/", "/", 0);
    tree_expand_node(0);
    for (int e = 0; e < en; e++) {
        if (streq(exp_paths[e], "/")) continue;
        for (int i = 0; i < g_tree_n; i++) {
            if (streq(g_tree_path[i], exp_paths[e])) { tree_expand_node(i); break; }
        }
    }
    tree_reveal_current();
    int vis = g_tree_h / TREE_ROW_H;
    if (vis < 1) vis = 1;
    if (g_tree_sel >= 0) {
        if (g_tree_sel < g_tree_scroll) g_tree_scroll = g_tree_sel;
        if (g_tree_sel >= g_tree_scroll + vis) g_tree_scroll = g_tree_sel - vis + 1;
    }
    if (g_tree_scroll > g_tree_n - vis) g_tree_scroll = g_tree_n - vis;
    if (g_tree_scroll < 0) g_tree_scroll = 0;
}

static int tree_row_at(int x, int y)
{
    if (!g_tree_visible) return -1;
    if (x < g_tree_x || x >= g_tree_x + g_tree_w) return -1;
    if (y < g_tree_y || y >= g_tree_y + g_tree_h) return -1;
    int row = g_tree_scroll + (y - g_tree_y) / TREE_ROW_H;
    if (row < 0 || row >= g_tree_n) return -1;
    return row;
}

/* ------------------------------ 递归搜索 ------------------------------ */
static int substr_ci(const char *hay, const char *needle)
{
    if (!needle || !needle[0]) return 1;
    int nl = (int)strlen(needle);
    for (int i = 0; hay[i]; i++) {
        int k = 0;
        for (; k < nl && hay[i + k]; k++) {
            char a = hay[i + k], b = needle[k];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
        }
        if (k == nl) return 1;
    }
    return 0;
}

static void search_exit(void)
{
    printf("[FILES-GUI] search exit base=%s\n", g_path);
    g_search_mode = 0;
    g_search_query[0] = 0;
    load_dir(g_path);
    note_msg("SEARCH CLOSED");
    g_need_draw = 1;
}

static void run_search(const char *q)
{
    char query[48];
    copy_str(query, sizeof(query), q ? q : "");
    if (!query[0]) { note_msg("SEARCH EMPTY"); g_need_draw = 1; return; }
    static char queue[SEARCH_MAX_DIRS][160];
    static char nm[TREE_MAX][64];
    static char tp[TREE_MAX];
    int qh = 0, qt = 0;
    copy_str(queue[qt++], 160, g_path);
    g_raw_count = 0;
    g_total = 0;
    g_search_dirs = 0;
    g_search_trunc = 0;
    g_filter[0] = 0;
    g_filter_len = 0;
    g_filter_focus = 0;
    while (qh < qt && g_raw_count < MAX_ENT) {
        char dir[160];
        copy_str(dir, sizeof(dir), queue[qh++]);
        g_search_dirs++;
        int n = dir_scan(dir, nm, tp, TREE_MAX);
        if (n < 0) continue;
        if (n >= TREE_MAX) g_search_trunc = 1;
        for (int k = 0; k < n && g_raw_count < MAX_ENT; k++) {
            char full[220];
            path_join(full, sizeof(full), dir, nm[k]);
            const char *rel = full;
            int bl = (int)strlen(g_path);
            if (bl > 0 && strncmp(full, g_path, bl) == 0) {
                rel = full + bl;
                if (*rel == '/') rel++;
            }
            if (!rel[0]) continue;
            if (tp[k] == 'd' && qt < SEARCH_MAX_DIRS) copy_str(queue[qt++], 160, full);
            else if (tp[k] == 'd' && qt >= SEARCH_MAX_DIRS) g_search_trunc = 1;
            if (!substr_ci(nm[k], query) && !substr_ci(rel, query)) continue;
            int r = g_raw_count;
            copy_str(g_raw_names[r], 64, rel);
            g_raw_types[r] = tp[k];
            g_raw_sizes[r] = 0; g_raw_modes[r] = 0; g_raw_mtime[r] = 0; g_raw_ctime[r] = 0;
            (void)stat_raw(full, &g_raw_modes[r], &g_raw_sizes[r],
                           &g_raw_mtime[r], &g_raw_ctime[r], 0);
            g_raw_count++;
        }
    }
    if (g_raw_count >= MAX_ENT) g_search_trunc = 1;
    g_total = g_raw_count;
    copy_str(g_search_query, sizeof(g_search_query), query);
    g_search_mode = 1;
    g_scroll = 0;
    rebuild_view();
    printf("[FILES-GUI] search base=%s q=%s dirs=%d raw=%d hits=%d trunc=%d\n",
           g_path, query, g_search_dirs, g_raw_count, g_total, g_search_trunc);
    if (g_total > 0) { note_msg("SEARCH MATCHES FOUND"); }
    else { note_msg("NO SEARCH MATCHES"); }
    g_need_draw = 1;
}

static void fmt_time(uint32_t ts, char *out, int cap)
{
    if (ts == 0) { copy_str(out, cap, "----/--/-- --:--"); return; }
    ts += 8u * 3600u;
    uint32_t days = ts / 86400u;
    uint32_t rem = ts % 86400u;
    int hh = (int)(rem / 3600u);
    int mm = (int)((rem % 3600u) / 60u);
    int z = (int)days + 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    int m = (int)(mp + (mp < 10 ? 3 : -9));
    if (m <= 2) y++;
    char tmp[32];
    itoa(y, tmp, 10);
    copy_str(out, cap, tmp);
    append_str(out, cap, "-");
    if (m < 10) append_str(out, cap, "0");
    itoa(m, tmp, 10); append_str(out, cap, tmp);
    append_str(out, cap, "-");
    if (d < 10) append_str(out, cap, "0");
    itoa(d, tmp, 10); append_str(out, cap, tmp);
    append_str(out, cap, " ");
    if (hh < 10) append_str(out, cap, "0");
    itoa(hh, tmp, 10); append_str(out, cap, tmp);
    append_str(out, cap, ":");
    if (mm < 10) append_str(out, cap, "0");
    itoa(mm, tmp, 10); append_str(out, cap, tmp);
}

static void fmt_size(uint32_t sz, int isdir, char *out, int cap)
{
    if (isdir) { copy_str(out, cap, "<DIR>"); return; }
    if (sz < 1024u) {
        itoa((int)sz, out, 10);
        append_str(out, cap, " B");
    } else if (sz < 1024u * 1024u) {
        itoa((int)(sz / 1024u), out, 10);
        append_str(out, cap, " KB");
    } else {
        itoa((int)(sz / (1024u * 1024u)), out, 10);
        append_str(out, cap, " MB");
    }
}

static const char *file_ext(const char *name)
{
    const char *dot = 0;
    for (int i = 0; name[i]; i++) {
        if (name[i] == '/') return "";
        if (name[i] == '.') dot = name + i + 1;
    }
    return dot ? dot : "";
}

static int ext_is(const char *ext, const char *a)
{
    int i = 0;
    for (; ext[i] && a[i]; i++) {
        char c = ext[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != a[i]) return 0;
    }
    return ext[i] == 0 && a[i] == 0;
}

static int is_text_name(const char *name)
{
    static const char *const exts[] = {
        "txt", "md", "log", "cfg", "conf", "ini", "lst", "hsqml", "json",
        "sh", "c", "h", "py", "js", "csv", "xml", "html", "yaml", "rs", "go", 0
    };
    const char *e = file_ext(name);
    for (int i = 0; exts[i]; i++) if (ext_is(e, exts[i])) return 1;
    return 0;
}

static const char *open_with_for(const char *name, char type)
{
    if (type == 'd') return "FILES (FOLDER)";
    if (is_text_name(name)) return "EDITOR";
    if (ext_is(file_ext(name), "hug")) return "HEPU-RUNAP";
    if (ext_is(file_ext(name), "elf") || ext_is(file_ext(name), "sh")) return "VIEWER / TERMINAL";
    return "VIEWER";
}

static void set_type_label(const char *name, char type, char *out, int cap)
{
    if (type == 'd') { copy_str(out, cap, hui_tr("FOLDER")); return; }
    const char *e = file_ext(name);
    if (!e[0]) { copy_str(out, cap, hui_tr("FILE (NO EXT)")); return; }
    char up[24];
    int i = 0;
    for (; e[i] && i < 20; i++) {
        char c = e[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        up[i] = c;
    }
    up[i] = 0;
    copy_str(out, cap, up);
    append_str(out, cap, hui_lang_is_zh() ? " 文件" : " FILE");
}

static void note_msg(const char *s)
{
    copy_str(g_msg, sizeof(g_msg), s);
    g_msg_ticks = g_ticks;
}

static void files_cols(int *date_x, int *size_x, int *show_date)
{
    *size_x = g_win_w - 78;
    if (g_win_w >= 330) {
        *date_x = *size_x - 150;
        *show_date = 1;
    } else {
        *date_x = 0;
        *show_date = 0;
    }
}

static int files_list_bottom(void)
{
    return g_row_y0 + list_visible_rows() * ROW_H;
}

static void clamp_scroll(void)
{
    if (g_grid_view) {
        int cols, rows, top;
        grid_geom(&cols, &rows, &top);
        int total_rows = (g_count + cols - 1) / cols;
        int max_row = total_rows - rows;
        if (max_row < 0) max_row = 0;
        int row = g_scroll / cols;
        if (row > max_row) row = max_row;
        if (row < 0) row = 0;
        g_scroll = row * cols;
    } else {
        int vis = list_visible_rows();
        int maxs = g_count - vis;
        if (maxs < 0) maxs = 0;
        if (g_scroll > maxs) g_scroll = maxs;
        if (g_scroll < 0) g_scroll = 0;
    }
}

static void scroll_by(int delta)
{
    if (g_grid_view) {
        int cols, rows, top;
        grid_geom(&cols, &rows, &top);
        if (delta == 1) delta = cols;
        else if (delta == -1) delta = -cols;
        else if (delta == 2) delta = rows * cols;
        else if (delta == -2) delta = -rows * cols;
        g_scroll += delta;
    } else {
        int vis = list_visible_rows();
        if (delta == 2) delta = vis;
        else if (delta == -2) delta = -vis;
        g_scroll += delta;
    }
    clamp_scroll();
    printf("[FILES-GUI] scroll top=%d view=%s\n", g_scroll, g_grid_view ? "grid" : "list");
    g_need_draw = 1;
}

static void props_geom(int *dx, int *dy, int *dw, int *dh)
{
    int w = g_win_w - 24, h = g_win_h - 24;
    if (w > 540) w = 540;
    if (h > 340) h = 340;
    if (w < 200) w = 200;
    if (h < 200) h = 200;
    if (w > g_win_w - 4) w = g_win_w - 4;
    if (h > g_win_h - 4) h = g_win_h - 4;
    *dw = w; *dh = h;
    *dx = (g_win_w - w) / 2;
    *dy = (g_win_h - h) / 2;
    if (*dx < 0) *dx = 0;
    if (*dy < 0) *dy = 0;
}

static void dialog_geom(int wantw, int wanth, int *dx, int *dy, int *dw, int *dh)
{
    int w = wantw, h = wanth;
    if (w > g_win_w - 12) w = g_win_w - 12;
    if (h > g_win_h - 12) h = g_win_h - 12;
    if (w < 160) w = 160;
    if (h < 100) h = 100;
    *dw = w; *dh = h;
    *dx = (g_win_w - w) / 2;
    *dy = (g_win_h - h) / 2;
    if (*dx < 0) *dx = 0;
    if (*dy < 0) *dy = 0;
}

static void progress_geom(int *dx, int *dy, int *dw, int *dh)
{
    int w = 420, h = 126;
    if (w > g_win_w - 12) w = g_win_w - 12;
    if (h > g_win_h - 12) h = g_win_h - 12;
    if (w < 220) w = 220;
    if (h < 100) h = 100;
    *dw = w; *dh = h;
    *dx = (g_win_w - w) / 2;
    *dy = (g_win_h - h) / 2;
    if (*dx < 0) *dx = 0;
    if (*dy < 0) *dy = 0;
}

static void draw_button(hdesk_t *d, int x, int y, int w, int h, const char *label,
                        int primary)
{
    hdesk_fill_rect(d, x, y, w, h, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 15) / 2, w, label, 13,
                            primary ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
}

static void draw_clipped(hdesk_t *d, int x, int y, const char *s, int maxw,
                         int px, uint32_t color)
{
    char tmp[128];
    int i = 0;
    for (; s && s[i] && i < 120; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px(&d->surf, x, y, tmp, px, color);
}

static void draw_clipped_raw(hdesk_t *d, int x, int y, const char *s, int maxw,
                             int px, uint32_t color)
{
    char tmp[220];
    int i = 0;
    for (; s && s[i] && i < 210; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width_raw(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px_raw(&d->surf, x, y, tmp, px, color);
}

static void draw_mark_box(hdesk_t *d, int x, int y, int marked)
{
    hdesk_fill_rect(d, x, y, 14, 14, marked ? HUI_COLOR_ACCENT : HUI_COLOR_INPUT);
    hdesk_draw_frame(d, x, y, 14, 14, 2, marked ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    if (marked)
        hui_draw_text_center_px(&d->surf, x, y + 1, 14, "X", 11,
                                hui_color_on_accent(HUI_COLOR_ACCENT));
}

/* ------------------------------ 文件动作 ------------------------------ */

static void open_in_editor(const char *full, const char *name)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)EDITOR_REQ);
    int fd = open(EDITOR_REQ, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        int n = (int)strlen(full);
        write(fd, full, (size_t)n);
        write(fd, "\n", 1);
        close(fd);
    }
    int pid = fork();
    if (pid == 0) {
        char *argv[3];
        argv[0] = (char *)"/bin/editor_gui.elf";
        argv[1] = (char *)full;
        argv[2] = 0;
        char *envp[1];
        envp[0] = 0;
        execve(argv[0], argv, envp);
        exit(127);
    }
    printf("[FILES-GUI] open-editor path=%s fork=%d\n", full, pid);
    if (pid > 0) {
        char msg[96];
        copy_str(msg, sizeof(msg), hui_tr("OPENED IN EDITOR: "));
        append_str(msg, sizeof(msg), name);
        note_msg(msg);
    } else {
        note_msg("EDITOR FORK FAILED");
    }
}

static void build_vlines(int maxw)
{
    g_vline_count = 0;
    int i = 0;
    char tmp[VIEW_LINE_CH];
    while (i < g_view_len && g_vline_count < VIEW_LINES) {
        int len = 0;
        while (i < g_view_len && g_view_buf[i] != '\n') {
            unsigned char c = (unsigned char)g_view_buf[i];
            if (c == '\r' || c == '\t') c = ' ';
            int step = 1;
            if (c >= 0xC0) {
                if ((c & 0xE0) == 0xC0) step = 2;
                else if ((c & 0xF0) == 0xE0) step = 3;
                else if ((c & 0xF8) == 0xF0) step = 4;
                for (int k = 1; k < step; k++) {
                    if (i + k >= g_view_len ||
                        ((unsigned char)g_view_buf[i + k] & 0xC0) != 0x80) {
                        step = k;
                        break;
                    }
                }
            }
            if (len + step > VIEW_LINE_CH - 1) break;
            for (int k = 0; k < step; k++) {
                unsigned char ck = (unsigned char)g_view_buf[i + k];
                if (ck == '\r' || ck == '\t') ck = ' ';
                tmp[len++] = (char)ck;
            }
            tmp[len] = 0;
            if (len > step && hui_text_width_raw(tmp, 13) > maxw) {
                len -= step;
                tmp[len] = 0;
                break;
            }
            i += step;
        }
        tmp[len] = 0;
        copy_str(g_vlines[g_vline_count], VIEW_LINE_CH, tmp);
        g_vline_count++;
        if (i < g_view_len && g_view_buf[i] == '\n') i++;
        else if (len == 0) i++;
    }
    if (g_vline_count == 0) {
        copy_str(g_vlines[0], VIEW_LINE_CH, "(EMPTY FILE)");
        g_vline_count = 1;
    }
}

static void open_viewer(const char *full, const char *name, char type)
{
    uint32_t sz = 0, m = 0, mt = 0, ct = 0;
    stat_raw(full, &m, &sz, &mt, &ct, 0);
    copy_str(g_view_name, sizeof(g_view_name), name);
    g_view_open = 1;
    g_view_scroll = 0;
    g_view_png = 0;
    g_view_trunc = 0;
    g_view_len = 0;
    g_view_buf[0] = 0;
    if (type == 'd') {
        copy_str(g_view_buf, sizeof(g_view_buf), "(FOLDER - USE OPEN TO ENTER)");
        g_view_len = (int)strlen(g_view_buf);
        note_msg("FOLDER CANNOT BE VIEWED");
        return;
    }
    int fd = open(full, 0);
    if (fd < 0) {
        copy_str(g_view_buf, sizeof(g_view_buf), "READ FAILED");
        g_view_len = (int)strlen(g_view_buf);
        note_msg("VIEWER READ FAILED");
        return;
    }
    int n = (int)read(fd, g_view_buf, VIEW_TEXT_MAX);
    close(fd);
    if (n < 0) n = 0;
    g_view_buf[n] = 0;
    g_view_len = n;
    g_view_trunc = (sz > (uint32_t)n) ? 1 : 0;
    int magic = is_image_magic((const unsigned char *)g_view_buf, n);
    if (magic == 1) {
        if (wp_png_decode_file(full, &g_view_img) == 0) {
            g_view_png = 1;
            printf("[FILES-GUI] viewer png name=%s size=%dx%d\n",
                   name, g_view_img.width, g_view_img.height);
        }
    } else if (magic == 2) {
        if (wp_jpeg_decode_file(full, &g_view_jpeg_img) == 0) {
            g_view_png = 2;
            printf("[FILES-GUI] viewer jpeg name=%s size=%dx%d\n",
                   name, g_view_jpeg_img.width, g_view_jpeg_img.height);
        }
    }
    printf("[FILES-GUI] viewer open name=%s bytes=%d trunc=%d img=%d\n",
           name, g_view_len, g_view_trunc, g_view_png);
    note_msg("READ-ONLY VIEW");
}

static int open_default(int row)
{
    if (row < 0 || row >= g_count) return 0;
    char full[220];
    path_join(full, sizeof(full), g_path, g_names[row]);
    if (g_types[row] == 'd' || streq(g_names[row], "..")) {
        navigate_to(full);
        return 1;
    }
    if (is_text_name(g_names[row])) {
        open_in_editor(full, g_names[row]);
    } else {
        open_viewer(full, g_names[row], g_types[row]);
    }
    return 0;
}

/* ------------------------------ 进度与复制/删除 ------------------------------ */
static void draw_ui(hdesk_t *d);

static int progress_pump(int force_draw)
{
    if (!g_prog_active) return 0;
    g_prog_ticks++;
    /* 进度重绘会整窗重画（ring3 约几十毫秒/帧）；按 16 次 pump（约 64KB）
     * 节流，3.5MB 复制从约 220 帧降到约 55 帧，仍保持进度平滑更新。 */
    int draw = force_draw || g_prog_last_draw < 0 || (g_prog_ticks - g_prog_last_draw >= 16);
    if (draw && g_desk) {
        draw_ui(g_desk);
        hdesk_commit(g_desk);
        g_prog_last_draw = g_prog_ticks;
        syscall1(SYS_SLEEP, 2);
    }
    int kind, code, x, y, buttons;
    while (g_desk && hdesk_poll_event(g_desk, &kind, &code, &x, &y, &buttons)) {
        if (kind == HDESK_EV_KEY) {
            if (code == 27 || code == HDESK_KEY_CLOSE || code == 0xA1) g_prog_cancel = 1;
        } else if (kind == HDESK_EV_MOUSE) {
            int lbtn = (buttons & 1) != 0;
            int lp = lbtn && !(g_prev_buttons & 1);
            g_prev_buttons = buttons;
            if (lp) {
                int dx, dy, dw, dh;
                progress_geom(&dx, &dy, &dw, &dh);
                if (hdesk_hit(x, y, dx + dw - 106, dy + dh - 40, 94, 28))
                    g_prog_cancel = 1;
            }
        }
    }
    return g_prog_cancel;
}

static void progress_begin(const char *title, int total)
{
    copy_str(g_prog_title, sizeof(g_prog_title), title);
    copy_str(g_prog_detail, sizeof(g_prog_detail), title);
    g_prog_done = 0;
    g_prog_total = total > 0 ? total : 1;
    g_prog_cancel = 0;
    g_prog_active = 1;
    g_prog_ticks = 0;
    g_prog_last_draw = -100;
    g_prog_anim = 0;
    g_prev_buttons = 0;
    printf("[FILES-GUI] progress begin title=%s total=%d\n", g_prog_title, g_prog_total);
    progress_pump(1);
}

static void progress_detail(const char *detail)
{
    copy_str(g_prog_detail, sizeof(g_prog_detail), detail);
}

static void progress_end(void)
{
    printf("[FILES-GUI] progress end title=%s done=%d total=%d canceled=%d\n",
           g_prog_title, g_prog_done, g_prog_total, g_prog_cancel);
    g_prog_active = 0;
    g_prog_cancel = 0;
    g_prev_buttons = 0;
}

static int delete_tree_raw_rec(const char *path, char type, int depth, int *count)
{
    if (depth > 8) return -2;
    if (type != 'd') {
        int rc = (int)syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)path);
        return rc == 0 ? 0 : -1;
    }
    char buf[4096];
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) return -1;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (++(*count) > 256) return -3;
        char nm[64];
        int k = 0;
        for (; k < nl && k < 63; k++) nm[k] = name[k];
        nm[k] = 0;
        char full[220];
        path_join(full, sizeof(full), path, nm);
        int rc = delete_tree_raw_rec(full, t, depth + 1, count);
        if (rc != 0) return rc;
    }
    int rc = (int)syscall1(SYS_RMDIR, (uint64_t)(uintptr_t)path);
    return rc == 0 ? 0 : -1;
}

static int delete_tree_raw(const char *path, char type, int depth)
{
    int count = 0;
    return delete_tree_raw_rec(path, type, depth, &count);
}

static int copy_one_file(const char *src, const char *dst, uint32_t mode)
{
    static char buf[8192];
    uint32_t sz = 0;
    if (stat_raw(src, 0, &sz, 0, 0, 0) != 0) return -1;
    if (sz > 4u * 1024u * 1024u) return -2;
    int in = open(src, 0);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT);
    if (out < 0) { close(in); return -1; }
    int total = 0, bad = 0, canceled = 0;
    for (;;) {
        if (progress_pump(0)) { canceled = 1; break; }
        int n = (int)read(in, buf, sizeof(buf));
        if (n < 0) { bad = 1; break; }
        if (n == 0) break;
        int off = 0;
        while (off < n) {
            int w = (int)write(out, buf + off, (size_t)(n - off));
            if (w <= 0) { bad = 1; break; }
            off += w;
        }
        if (bad) break;
        total += n;
        g_prog_done += n;
        if (g_prog_done > g_prog_total) g_prog_total = g_prog_done;
        if (progress_pump(0)) { canceled = 1; break; }
    }
    close(in);
    close(out);
    if (bad || total != (int)sz) {
        syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)dst);
        return canceled ? -5 : -1;
    }
    uint32_t m = mode & 0777u;
    if (m) syscall2(SYS_CHMOD, (uint64_t)(uintptr_t)dst, m);
    return 0;
}

static int tree_count;
static int copy_tree(const char *src, const char *dst, int depth)
{
    if (depth > 4) return -3;
    if (progress_pump(0)) return -5;
    char buf[4096];
    if (syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)dst, 0755) != 0) return -1;
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)src,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) { delete_tree_raw(dst, 'd', 0); return -1; }
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (++tree_count > 128) { delete_tree_raw(dst, 'd', 0); return -4; }
        char nm[64];
        int k = 0;
        for (; k < nl && k < 63; k++) nm[k] = name[k];
        nm[k] = 0;
        char s2[220], d2[220];
        path_join(s2, sizeof(s2), src, nm);
        path_join(d2, sizeof(d2), dst, nm);
        char det[128];
        copy_str(det, sizeof(det), "COPY ");
        append_str(det, sizeof(det), nm);
        progress_detail(det);
        if (progress_pump(1)) { delete_tree_raw(dst, 'd', 0); return -5; }
        int rc;
        if (t == 'd') {
            rc = copy_tree(s2, d2, depth + 1);
        } else {
            uint32_t m = 0;
            stat_raw(s2, &m, 0, 0, 0, 0);
            rc = copy_one_file(s2, d2, m);
        }
        if (rc != 0) {
            if (rc != -5) delete_tree_raw(dst, 'd', 0);
            else delete_tree_raw(dst, 'd', 0);
            return rc;
        }
    }
    return 0;
}

static void make_copy_name(const char *name, int isdir, char *out, int cap)
{
    if (isdir) {
        for (int n = 1; n < 100; n++) {
            copy_str(out, cap, name);
            append_str(out, cap, "_copy");
            if (n > 1) append_int(out, cap, n);
            char cand[220];
            path_join(cand, sizeof(cand), g_path, out);
            if (!path_exists(cand)) return;
        }
        return;
    }
    char base[64], ext[24];
    const char *dot = 0;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    if (dot && dot != name) {
        int bl = (int)(dot - name);
        if (bl > 50) bl = 50;
        for (int i = 0; i < bl; i++) base[i] = name[i];
        base[bl] = 0;
        copy_str(ext, sizeof(ext), dot);
    } else {
        copy_str(base, sizeof(base), name);
        ext[0] = 0;
    }
    for (int n = 1; n < 100; n++) {
        copy_str(out, cap, base);
        append_str(out, cap, " (copy");
        if (n > 1) append_int(out, cap, n);
        append_str(out, cap, ")");
        append_str(out, cap, ext);
        char cand[220];
        path_join(cand, sizeof(cand), g_path, out);
        if (!path_exists(cand)) return;
    }
}

static int measure_tree(const char *path, char type, int depth, int *entries, uint64_t *bytes)
{
    if (depth > 8) return -2;
    (*entries)++;
    if (type != 'd') {
        uint32_t sz = 0;
        if (stat_raw(path, 0, &sz, 0, 0, 0) == 0) *bytes += sz;
        return 0;
    }
    char buf[4096];
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) return -1;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (*entries > 300) return -4;
        char nm[64];
        int k = 0;
        for (; k < nl && k < 63; k++) nm[k] = name[k];
        nm[k] = 0;
        char full[220];
        path_join(full, sizeof(full), path, nm);
        int rc = measure_tree(full, t, depth + 1, entries, bytes);
        if (rc != 0) return rc;
    }
    return 0;
}

static void clip_set_row(int row)
{
    if (row < 0 || row >= g_count) return;
    if (streq(g_names[row], "..")) { note_msg("CANNOT COPY .."); return; }
    g_clip_count = 1;
    path_join(g_clip_path[0], sizeof(g_clip_path[0]), g_path, g_names[row]);
    copy_str(g_clip_name[0], sizeof(g_clip_name[0]), g_names[row]);
    g_clip_isdir[0] = (g_types[row] == 'd');
    printf("[FILES-GUI] copy-to-clipboard path=%s dir=%d count=1\n",
           g_clip_path[0], g_clip_isdir[0]);
    note_msg("COPIED - USE PASTE IN A FOLDER");
}

static void clip_set_marked(void)
{
    int n = 0;
    for (int i = 0; i < g_count && i < MAX_ENT && n < MAX_CLIP; i++) {
        if (!g_marked[i] || streq(g_names[i], "..")) continue;
        path_join(g_clip_path[n], sizeof(g_clip_path[n]), g_path, g_names[i]);
        copy_str(g_clip_name[n], sizeof(g_clip_name[n]), g_names[i]);
        g_clip_isdir[n] = (g_types[i] == 'd');
        n++;
    }
    if (n <= 0) { note_msg("NO MARKED ITEMS"); return; }
    g_clip_count = n;
    printf("[FILES-GUI] copy-marked-to-clipboard count=%d\n", n);
    char msg[96];
    copy_str(msg, sizeof(msg), "COPIED ");
    append_int(msg, sizeof(msg), n);
    append_str(msg, sizeof(msg), " MARKED ITEM(S)");
    note_msg(msg);
}

static void paste_clipboard(const char *destdir)
{
    if (g_clip_count <= 0) { note_msg("CLIPBOARD EMPTY"); return; }
    int valid[MAX_CLIP];
    int vn = 0;
    uint64_t total_bytes = 0;
    for (int k = 0; k < g_clip_count; k++) {
        if (!path_exists(g_clip_path[k])) {
            printf("[FILES-GUI] paste skip missing src=%s\n", g_clip_path[k]);
            continue;
        }
        int entries = 0;
        uint64_t bytes = 0;
        measure_tree(g_clip_path[k], g_clip_isdir[k] ? 'd' : 'f', 0, &entries, &bytes);
        total_bytes += bytes;
        valid[vn++] = k;
    }
    if (vn <= 0) {
        g_clip_count = 0;
        note_msg("CLIPBOARD SOURCE MISSING");
        printf("[FILES-GUI] paste failed: all sources missing\n");
        return;
    }
    char save_path[160];
    copy_str(save_path, sizeof(save_path), g_path);
    progress_begin("PASTE", total_bytes > 0 ? (int)total_bytes : 1);
    copy_str(g_path, sizeof(g_path), destdir);
    int ok = 0, canceled = 0, last_rc = 0, zero_files = 0;
    for (int vi = 0; vi < vn; vi++) {
        int k = valid[vi];
        if (progress_pump(0)) { canceled = 1; break; }
        char det[128];
        copy_str(det, sizeof(det), "PASTE ");
        append_int(det, sizeof(det), vi + 1);
        append_str(det, sizeof(det), "/");
        append_int(det, sizeof(det), vn);
        append_str(det, sizeof(det), " ");
        append_str(det, sizeof(det), g_clip_name[k]);
        progress_detail(det);
        if (progress_pump(1)) { canceled = 1; break; }
        char newname[96];
        make_copy_name(g_clip_name[k], g_clip_isdir[k], newname, sizeof(newname));
        char dst[220];
        path_join(dst, sizeof(dst), destdir, newname);
        int rc;
        if (g_clip_isdir[k]) {
            tree_count = 0;
            rc = copy_tree(g_clip_path[k], dst, 0);
        } else {
            uint32_t m = 0, sz = 0;
            stat_raw(g_clip_path[k], &m, &sz, 0, 0, 0);
            rc = copy_one_file(g_clip_path[k], dst, m);
            if (rc == 0 && sz == 0) zero_files++; /* 非空文件的字节已由 copy_one_file 累计 */
        }
        if (rc == -5) { canceled = 1; last_rc = rc; break; }
        if (rc == 0) {
            ok++;
            printf("[FILES-GUI] paste one src=%s dst=%s rc=0\n", g_clip_path[k], dst);
        } else {
            last_rc = rc;
            printf("[FILES-GUI] paste one src=%s dst=%s rc=%d\n", g_clip_path[k], dst, rc);
        }
    }
    if (g_prog_done > g_prog_total) g_prog_total = g_prog_done;
    if (!canceled && zero_files > 0 && g_prog_done == 0) g_prog_done = g_prog_total;
    copy_str(g_path, sizeof(g_path), save_path);
    printf("[FILES-GUI] paste count=%d ok=%d canceled=%d rc=%d dst=%s\n",
           vn, ok, canceled, last_rc, destdir);
    progress_end();
    load_dir(g_path);
    g_need_draw = 1;
    if (canceled) {
        note_msg("PASTE CANCELED");
    } else if (ok == vn) {
        char msg[96];
        copy_str(msg, sizeof(msg), hui_tr("PASTED "));
        append_int(msg, sizeof(msg), ok);
        append_str(msg, sizeof(msg), ok == 1 ? hui_tr(" ITEM") : hui_tr(" ITEMS"));
        note_msg(msg);
    } else if (last_rc == -2) {
        note_msg("COPY FAILED: FILE TOO LARGE (4 MB MAX)");
    } else if (last_rc == -3) {
        note_msg("COPY FAILED: FOLDER DEPTH > 4");
    } else if (last_rc == -4) {
        note_msg("COPY FAILED: MORE THAN 128 ENTRIES");
    } else {
        note_msg("COPY FAILED");
    }
}

static const char *path_basename(const char *p)
{
    const char *r = p;
    for (const char *q = p; *q; q++) if (*q == '/') r = q + 1;
    return r[0] ? r : p;
}

/* P2-1b：拖拽移动 = 复制 + 删除源（与 hpdesk 基线一致，避免 ext2 目录 rename 不修 .. 的问题）。 */
static void move_item_to(int src_row, const char *dstdir, const char *via)
{
    if (src_row < 0 || src_row >= g_count) return;
    if (streq(g_names[src_row], "..")) { note_msg("CANNOT MOVE .."); return; }
    int isdir = (g_types[src_row] == 'd');
    char src[220];
    path_join(src, sizeof(src), g_path, g_names[src_row]);
    char basebuf[64];
    copy_str(basebuf, sizeof(basebuf), path_basename(g_names[src_row]));
    const char *base = basebuf;
    int dl = (int)strlen(dstdir);
    if (streq(dstdir, src) || (dl > (int)strlen(src) && strncmp(dstdir, src, (int)strlen(src)) == 0 &&
                               dstdir[strlen(src)] == '/')) {
        printf("[FILES-GUI] drag reject into-self src=%s dst=%s\n", src, dstdir);
        note_msg("CANNOT MOVE INTO ITSELF");
        g_need_draw = 1;
        return;
    }
    char dst[240];
    path_join(dst, sizeof(dst), dstdir, base);
    if (streq(dst, src)) {
        printf("[FILES-GUI] drag reject same src=%s dst=%s\n", src, dst);
        note_msg("ALREADY IN THIS FOLDER");
        g_need_draw = 1;
        return;
    }
    if (path_exists(dst)) {
        printf("[FILES-GUI] drag reject exists src=%s dst=%s\n", src, dst);
        note_msg("MOVE FAILED: TARGET EXISTS");
        g_need_draw = 1;
        return;
    }
    int entries = 0;
    uint64_t bytes = 0;
    measure_tree(src, isdir ? 'd' : 'f', 0, &entries, &bytes);
    char save_q[48];
    int was_search = g_search_mode;
    copy_str(save_q, sizeof(save_q), g_search_query);
    progress_begin("MOVE", bytes > 0 ? (int)bytes : 1);
    char det[128];
    copy_str(det, sizeof(det), "MOVE ");
    append_str(det, sizeof(det), base);
    append_str(det, sizeof(det), " -> ");
    append_str(det, sizeof(det), dstdir);
    progress_detail(det);
    progress_pump(1);
    int crc;
    if (isdir) {
        tree_count = 0;
        crc = copy_tree(src, dst, 0);
    } else {
        uint32_t m = 0, sz = 0;
        stat_raw(src, &m, &sz, 0, 0, 0);
        crc = copy_one_file(src, dst, m);
        if (crc == 0 && sz == 0) g_prog_done++;
    }
    int drc = -1;
    if (crc == 0) {
        if (g_prog_done > g_prog_total) g_prog_total = g_prog_done;
        tree_count = 0;
        drc = delete_tree_prog(src, isdir ? 'd' : 'f', 0);
    }
    int ok = (crc == 0 && drc == 0);
    printf("[FILES-GUI] drag drop src=%s dst=%s kind=%s via=%s copy_rc=%d del_rc=%d ok=%d\n",
           src, dst, isdir ? "dir" : "file", via ? via : "list", crc, drc, ok);
    progress_end();
    if (was_search) run_search(save_q); else load_dir(g_path);
    if (ok) {
        char msg[96];
        copy_str(msg, sizeof(msg), hui_tr("MOVED "));
        append_str(msg, sizeof(msg), base);
        note_msg(msg);
    } else if (crc == -3) {
        note_msg("MOVE FAILED: FOLDER DEPTH > 4");
    } else if (crc == -2) {
        note_msg("MOVE FAILED: FILE TOO LARGE (4 MB MAX)");
    } else {
        note_msg("MOVE FAILED");
    }
    g_need_draw = 1;
}

static int delete_tree_prog(const char *path, char type, int depth)
{
    if (depth > 8) return -2;
    if (progress_pump(0)) return -5;
    if (type != 'd') {
        int rc = (int)syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)path);
        if (rc == 0) {
            g_prog_done++;
            if (g_prog_done > g_prog_total) g_prog_total = g_prog_done;
            progress_pump(0);
            return 0;
        }
        return -1;
    }
    char buf[4096];
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) return -1;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (++tree_count > 256) return -3;
        char nm[64];
        int k = 0;
        for (; k < nl && k < 63; k++) nm[k] = name[k];
        nm[k] = 0;
        char full[220];
        path_join(full, sizeof(full), path, nm);
        char det[128];
        copy_str(det, sizeof(det), "DELETE ");
        append_str(det, sizeof(det), nm);
        progress_detail(det);
        progress_pump(1);
        int rc = delete_tree_prog(full, t, depth + 1);
        if (rc != 0) return rc;
    }
    int rc = (int)syscall1(SYS_RMDIR, (uint64_t)(uintptr_t)path);
    if (rc == 0) {
        g_prog_done++;
        if (g_prog_done > g_prog_total) g_prog_total = g_prog_done;
        progress_pump(0);
        return 0;
    }
    return -1;
}

static void do_delete_row(int row)
{
    if (row < 0 || row >= g_count) return;
    char full[220];
    path_join(full, sizeof(full), g_path, g_names[row]);
    char nm[64];
    copy_str(nm, sizeof(nm), g_names[row]);
    char ty = g_types[row];
    int entries = 0;
    uint64_t bytes = 0;
    measure_tree(full, ty, 0, &entries, &bytes);
    progress_begin("DELETE", entries > 0 ? entries : 1);
    char det[128];
    copy_str(det, sizeof(det), "DELETE ");
    append_str(det, sizeof(det), nm);
    progress_detail(det);
    tree_count = 0;
    int rc = delete_tree_prog(full, ty, 0);
    int canceled = (rc == -5);
    printf("[FILES-GUI] delete path=%s type=%c rc=%d count=%d canceled=%d\n",
           full, ty, rc, tree_count, canceled);
    progress_end();
    load_dir(g_path);
    g_need_draw = 1;
    if (rc == 0) note_msg("DELETED");
    else if (canceled) note_msg("DELETE CANCELED");
    else if (rc == -2) note_msg("DELETE FAILED: FOLDER TOO DEEP");
    else if (rc == -3) note_msg("DELETE FAILED: MORE THAN 256 ENTRIES");
    else note_msg("DELETE FAILED");
}

static void do_delete_marked(void)
{
    int n = 0;
    char paths[MAX_ENT][220];
    char names[MAX_ENT][64];
    char types[MAX_ENT];
    for (int i = 0; i < g_count && i < MAX_ENT; i++) {
        if (!g_marked[i] || streq(g_names[i], "..")) continue;
        path_join(paths[n], sizeof(paths[n]), g_path, g_names[i]);
        copy_str(names[n], sizeof(names[n]), g_names[i]);
        types[n] = g_types[i];
        n++;
    }
    if (n <= 0) { note_msg("NO MARKED ITEMS"); return; }
    int entries = 0;
    uint64_t bytes = 0;
    for (int i = 0; i < n; i++) measure_tree(paths[i], types[i], 0, &entries, &bytes);
    progress_begin("DELETE MARKED", entries > 0 ? entries : 1);
    int ok = 0, canceled = 0, last_rc = 0;
    for (int i = 0; i < n; i++) {
        if (progress_pump(0)) { canceled = 1; break; }
        char det[128];
        copy_str(det, sizeof(det), "DELETE ");
        append_int(det, sizeof(det), i + 1);
        append_str(det, sizeof(det), "/");
        append_int(det, sizeof(det), n);
        append_str(det, sizeof(det), " ");
        append_str(det, sizeof(det), names[i]);
        progress_detail(det);
        progress_pump(1);
        tree_count = 0;
        int rc = delete_tree_prog(paths[i], types[i], 0);
        printf("[FILES-GUI] delete one path=%s rc=%d\n", paths[i], rc);
        if (rc == -5) { canceled = 1; last_rc = rc; break; }
        if (rc == 0) ok++;
        else last_rc = rc;
    }
    printf("[FILES-GUI] delete-marked n=%d ok=%d canceled=%d rc=%d\n",
           n, ok, canceled, last_rc);
    progress_end();
    load_dir(g_path);
    g_need_draw = 1;
    if (canceled) note_msg("DELETE MARKED CANCELED");
    else if (ok == n) note_msg("MARKED ITEMS DELETED");
    else if (last_rc == -3) note_msg("DELETE FAILED: MORE THAN 256 ENTRIES");
    else if (last_rc == -2) note_msg("DELETE FAILED: FOLDER TOO DEEP");
    else note_msg("DELETE FAILED");
}

static int name_valid(const char *s)
{
    if (!s || !s[0]) return 0;
    if (streq(s, ".") || streq(s, "..")) return 0;
    int n = 0;
    for (; s[n]; n++) {
        if (s[n] == '/' || (unsigned char)s[n] < 32) return 0;
        if (n >= 63) return 0;
    }
    return 1;
}

static void prompt_commit(void)
{
    if (g_prompt_kind == PR_SEARCH) {
        char q[64];
        copy_str(q, sizeof(q), g_prompt_buf);
        g_prompt_open = 0;
        run_search(q);
        return;
    }
    char newname[64];
    copy_str(newname, sizeof(newname), g_prompt_buf);
    if (!name_valid(newname)) {
        note_msg("INVALID NAME");
        g_need_draw = 1;
        return;
    }
    char full[220], dst[220];
    if (g_prompt_kind == PR_RENAME) {
        if (g_prompt_row < 0 || g_prompt_row >= g_count) { g_prompt_open = 0; return; }
        path_join(full, sizeof(full), g_path, g_names[g_prompt_row]);
        char pdir[200];
        path_dirname(full, pdir, sizeof(pdir));
        path_join(dst, sizeof(dst), pdir, newname);
        if (streq(dst, full)) { g_prompt_open = 0; g_need_draw = 1; return; }
        if (path_exists(dst)) {
            printf("[FILES-GUI] rename FAIL exists dst=%s\n", dst);
            note_msg("RENAME FAILED: NAME ALREADY EXISTS");
            g_need_draw = 1;
            return;
        }
        int rc = (int)syscall2(SYS_RENAME, (uint64_t)(uintptr_t)full,
                               (uint64_t)(uintptr_t)dst);
        printf("[FILES-GUI] rename src=%s dst=%s rc=%d\n", full, dst, rc);
        if (rc == 0) note_msg("RENAMED"); else note_msg("RENAME FAILED");
    } else if (g_prompt_kind == PR_NEWFILE) {
        path_join(dst, sizeof(dst), g_path, newname);
        if (path_exists(dst)) {
            printf("[FILES-GUI] new file FAIL exists dst=%s\n", dst);
            note_msg("NEW FILE FAILED: NAME ALREADY EXISTS");
            g_need_draw = 1;
            return;
        }
        int rc = open(dst, O_WRONLY | O_CREAT);
        if (rc >= 0) close(rc);
        printf("[FILES-GUI] new file path=%s rc=%d\n", dst, rc);
        if (rc >= 0) note_msg("FILE CREATED"); else note_msg("NEW FILE FAILED");
    } else if (g_prompt_kind == PR_NEWFOLDER) {
        path_join(dst, sizeof(dst), g_path, newname);
        if (path_exists(dst)) {
            printf("[FILES-GUI] new folder FAIL exists dst=%s\n", dst);
            note_msg("NEW FOLDER FAILED: NAME ALREADY EXISTS");
            g_need_draw = 1;
            return;
        }
        int rc = (int)syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)dst, 0755);
        printf("[FILES-GUI] new folder path=%s rc=%d\n", dst, rc);
        if (rc == 0) note_msg("FOLDER CREATED"); else note_msg("NEW FOLDER FAILED");
    }
    g_prompt_open = 0;
    load_dir(g_path);
    g_need_draw = 1;
}

static void open_props(int row)
{
    if (row < 0 || row >= g_count) return;
    g_prop_row = row;
    g_ctx_open = 0;
    g_props_open = 1;
    copy_str(g_prop_name, sizeof(g_prop_name), g_names[row]);
    path_join(g_prop_path, sizeof(g_prop_path), g_path, g_names[row]);
    g_prop_mode = g_modes[row];
    g_prop_size = g_sizes[row];
    g_prop_mtime = g_mtime[row];
    g_prop_ctime = g_ctime[row];
    g_prop_perm = (int)(g_prop_mode & 0777u);
    g_prop_isdir = (g_types[row] == 'd');
    g_prop_type[0] = 0;
    set_type_label(g_names[row], g_types[row], g_prop_type, sizeof(g_prop_type));
    g_prop_openwith = open_with_for(g_names[row], g_types[row]);
    printf("[FILES-GUI] props open name=%s mode=%03o type=%s openwith=%s\n",
           g_prop_name, g_prop_perm, g_prop_type, g_prop_openwith);
    g_need_draw = 1;
}

static void prop_apply(void)
{
    uint32_t nm = (g_prop_mode & 07000u) | (uint32_t)(g_prop_perm & 0777);
    int rc = (int)syscall2(SYS_CHMOD, (uint64_t)(uintptr_t)g_prop_path, nm);
    printf("[FILES-GUI] chmod path=%s old=%03o new=%03o rc=%d\n",
           g_prop_path, g_prop_perm, (int)(nm & 0777u), rc);
    if (rc == 0) {
        uint32_t m = 0, sz = 0, mt = 0, ct = 0;
        if (stat_raw(g_prop_path, &m, &sz, &mt, &ct, 0) == 0) {
            g_prop_mode = m; g_prop_size = sz; g_prop_mtime = mt; g_prop_ctime = ct;
            g_modes[g_prop_row] = m; g_sizes[g_prop_row] = sz;
            g_mtime[g_prop_row] = mt; g_ctime[g_prop_row] = ct;
            g_prop_perm = (int)(m & 0777u);
        }
        note_msg("PERMISSIONS UPDATED");
        printf("[FILES-GUI] chmod ok mode=%03o\n", g_prop_perm);
    } else {
        note_msg("CHMOD FAILED");
    }
    g_need_draw = 1;
}

/* ------------------------------ 菜单 ------------------------------ */

static void ctx_add(int id, const char *label)
{
    if (g_ctx_n >= 14) return;
    g_ctx_ids[g_ctx_n] = id;
    copy_str(g_ctx_labels[g_ctx_n], 28, label);
    g_ctx_n++;
}

static void ctx_build(int row)
{
    g_ctx_n = 0;
    g_ctx_row = row;
    int mc = marked_count();
    if (row >= 0 && row < g_count) {
        int isdir = (g_types[row] == 'd');
        int rowwise_marked = g_marked[row] && mc > 1;
        ctx_add(ACT_OPEN, isdir ? "OPEN FOLDER" : "OPEN");
        if (!isdir) {
            ctx_add(ACT_VIEW, "VIEW (READ-ONLY)");
            ctx_add(ACT_EDITOR, "OPEN IN EDITOR");
        }
        if (!streq(g_names[row], ".."))
            ctx_add(ACT_MARK, g_marked[row] ? "UNMARK" : "MARK");
        if (rowwise_marked) ctx_add(ACT_COPY_MARKED, "COPY MARKED");
        else ctx_add(ACT_COPY, "COPY");
        if (g_clip_count > 0 && (isdir || streq(g_names[row], "..")))
            ctx_add(ACT_PASTE, "PASTE HERE");
        if (!streq(g_names[row], "..")) {
            ctx_add(ACT_RENAME, "RENAME");
            if (rowwise_marked) ctx_add(ACT_DELETE_MARKED, "DELETE MARKED");
            else ctx_add(ACT_DELETE, "DELETE");
        }
        ctx_add(ACT_PROPS, "PROPERTIES");
        ctx_add(ACT_CANCEL, "CANCEL");
    } else {
        ctx_add(ACT_NEWFILE, "NEW FILE");
        ctx_add(ACT_NEWFOLDER, "NEW FOLDER");
        if (g_clip_count > 0) ctx_add(ACT_PASTE, "PASTE");
        if (mc > 0) {
            char lb[28];
            copy_str(lb, sizeof(lb), "COPY MARKED (");
            append_int(lb, sizeof(lb), mc);
            append_str(lb, sizeof(lb), ")");
            ctx_add(ACT_COPY_MARKED, lb);
            copy_str(lb, sizeof(lb), "DELETE MARKED (");
            append_int(lb, sizeof(lb), mc);
            append_str(lb, sizeof(lb), ")");
            ctx_add(ACT_DELETE_MARKED, lb);
            ctx_add(ACT_CLEAR_MARKS, "CLEAR MARKS");
        }
        ctx_add(ACT_REFRESH, "REFRESH");
        ctx_add(ACT_CANCEL, "CANCEL");
    }
}

static void start_delete_marked_confirm(void)
{
    int mc = marked_count();
    if (mc <= 0) { note_msg("NO MARKED ITEMS"); return; }
    g_confirm_del = 1;
    g_confirm_mode = 1;
    g_confirm_row = -1;
    g_confirm_count = mc;
    copy_str(g_confirm_name, sizeof(g_confirm_name), "MARKED ITEMS");
    printf("[FILES-GUI] confirm delete marked count=%d\n", mc);
}

static void ctx_action(int id)
{
    int row = g_ctx_row;
    g_ctx_open = 0;
    g_need_draw = 1;
    if (id == ACT_CANCEL || id == ACT_NONE) return;
    if (id == ACT_REFRESH) { load_dir(g_path); return; }
    if (id == ACT_NEWFILE || id == ACT_NEWFOLDER) {
        g_prompt_open = 1;
        g_prompt_kind = (id == ACT_NEWFILE) ? PR_NEWFILE : PR_NEWFOLDER;
        g_prompt_row = -1;
        copy_str(g_prompt_title, sizeof(g_prompt_title),
                 id == ACT_NEWFILE ? "NEW FILE NAME" : "NEW FOLDER NAME");
        g_prompt_buf[0] = 0; g_prompt_len = 0;
        printf("[FILES-GUI] prompt %s dir=%s\n", g_prompt_title, g_path);
        return;
    }
    if (id == ACT_PASTE) {
        char dest[200];
        if (row >= 0 && row < g_count && g_types[row] == 'd' && !streq(g_names[row], "..")) {
            path_join(dest, sizeof(dest), g_path, g_names[row]);
            paste_clipboard(dest);
        } else {
            paste_clipboard(g_path);
        }
        return;
    }
    if (id == ACT_COPY_MARKED) { clip_set_marked(); return; }
    if (id == ACT_DELETE_MARKED) { start_delete_marked_confirm(); return; }
    if (id == ACT_CLEAR_MARKS) {
        clear_marks();
        printf("[FILES-GUI] marks cleared\n");
        note_msg("MARKS CLEARED");
        return;
    }
    if (row < 0 || row >= g_count) return;
    if (id == ACT_MARK) { toggle_mark(row); return; }
    if (id == ACT_OPEN) {
        open_default(row);
        return;
    }
    if (id == ACT_VIEW) {
        char full[220];
        path_join(full, sizeof(full), g_path, g_names[row]);
        open_viewer(full, g_names[row], g_types[row]);
        return;
    }
    if (id == ACT_EDITOR) {
        if (g_types[row] == 'd') { note_msg("IS A FOLDER"); return; }
        char full[220];
        path_join(full, sizeof(full), g_path, g_names[row]);
        open_in_editor(full, g_names[row]);
        return;
    }
    if (id == ACT_COPY) { clip_set_row(row); return; }
    if (id == ACT_RENAME) {
        if (streq(g_names[row], "..")) { note_msg("CANNOT RENAME .."); return; }
        g_prompt_open = 1;
        g_prompt_kind = PR_RENAME;
        g_prompt_row = row;
        copy_str(g_prompt_title, sizeof(g_prompt_title), "RENAME");
        copy_str(g_prompt_buf, sizeof(g_prompt_buf), g_names[row]);
        g_prompt_len = (int)strlen(g_prompt_buf);
        printf("[FILES-GUI] prompt rename row=%d name=%s\n", row, g_prompt_buf);
        return;
    }
    if (id == ACT_DELETE) {
        if (streq(g_names[row], "..")) { note_msg("CANNOT DELETE .."); return; }
        g_confirm_del = 1;
        g_confirm_mode = 0;
        g_confirm_row = row;
        g_confirm_count = 1;
        copy_str(g_confirm_name, sizeof(g_confirm_name), g_names[row]);
        printf("[FILES-GUI] confirm delete row=%d name=%s\n", row, g_confirm_name);
        return;
    }
    if (id == ACT_PROPS) open_props(row);
}

/* ------------------------------ 绘制 ------------------------------ */

static thumb_t *thumb_lookup(const char *full)
{
    for (int i = 0; i < MAX_THUMB; i++) {
        if (g_thumbs[i].valid && streq(g_thumbs[i].key, full)) return &g_thumbs[i];
    }
    return 0;
}

static thumb_t *thumb_get(const char *full)
{
    thumb_t *hit = thumb_lookup(full);
    if (hit) return hit;
    int idx = g_thumb_next % MAX_THUMB;
    g_thumb_next++;
    thumb_t *t = &g_thumbs[idx];
    t->valid = 1;
    t->ok = 0;
    copy_str(t->key, sizeof(t->key), full);
    for (int i = 0; i < THUMB_W * THUMB_H; i++) t->px[i] = 0xFFFFFFFFu;
    unsigned char magic[8];
    int mfd = open(full, 0);
    int mn = 0;
    if (mfd >= 0) { mn = (int)read(mfd, magic, sizeof(magic)); close(mfd); }
    if (mn < 0) mn = 0;
    int kind = is_image_magic(magic, mn);
    wp_png_image_t img;
    wp_jpeg_image_t jimg;
    int rc = -1;
    if (kind == 1) rc = wp_png_decode_file(full, &img);
    else if (kind == 2) rc = wp_jpeg_decode_file(full, &jimg);
    int w = kind == 1 ? img.width : jimg.width;
    int h = kind == 1 ? img.height : jimg.height;
    if (rc != 0 || w <= 0 || h <= 0) {
        printf("[FILES-GUI] thumb fail path=%s kind=%d rc=%d\n", full, kind, rc);
        return t;
    }
    int sw = w, sh = h;
    if ((long)sw * THUMB_H > (long)sh * THUMB_W) {
        sw = THUMB_W;
        sh = (int)((long)h * THUMB_W / w);
    } else {
        sh = THUMB_H;
        sw = (int)((long)w * THUMB_H / h);
    }
    if (sw < 1) sw = 1;
    if (sh < 1) sh = 1;
    if (sw > THUMB_W) sw = THUMB_W;
    if (sh > THUMB_H) sh = THUMB_H;
    int ox = (THUMB_W - sw) / 2, oy = (THUMB_H - sh) / 2;
    for (int yy = 0; yy < sh; yy++) {
        int sy = (int)((long)yy * h / sh);
        if (sy >= h) sy = h - 1;
        for (int xx = 0; xx < sw; xx++) {
            int sx = (int)((long)xx * w / sw);
            if (sx >= w) sx = w - 1;
            t->px[(oy + yy) * THUMB_W + ox + xx] = kind == 2 ? wp_jpeg_rgb_at(&jimg, sx, sy)
                                                             : wp_png_rgb_at(&img, sx, sy);
        }
    }
    t->ok = 1;
    printf("[FILES-GUI] thumb decode path=%s fmt=%s src=%dx%d\n", full,
           kind == 2 ? "jpeg" : "png", w, h);
    return t;
}

static void draw_thumb_rect(hdesk_t *d, int x, int y, const thumb_t *t)
{
    if (!t || !t->ok) return;
    int us = d->surf.ui_scale_pct > 0 ? d->surf.ui_scale_pct : hui_ui_scale_get();
    int px0 = (int)((long long)x * us / 100);
    int py0 = (int)((long long)y * us / 100);
    int px1 = (int)(((long long)(x + THUMB_W) * us + 99) / 100);
    int py1 = (int)(((long long)(y + THUMB_H) * us + 99) / 100);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > d->surf.w) px1 = d->surf.w;
    if (py1 > d->surf.h) py1 = d->surf.h;
    if (px1 <= px0 || py1 <= py0) return;
    for (int yy = py0; yy < py1; yy++) {
        int sy = (int)((long)(yy - py0) * THUMB_H / (py1 - py0));
        if (sy < 0) sy = 0;
        if (sy >= THUMB_H) sy = THUMB_H - 1;
        uint32_t *row = d->surf.px + yy * d->surf.stride;
        for (int xx = px0; xx < px1; xx++) {
            int sx = (int)((long)(xx - px0) * THUMB_W / (px1 - px0));
            if (sx < 0) sx = 0;
            if (sx >= THUMB_W) sx = THUMB_W - 1;
            uint32_t v = t->px[sy * THUMB_W + sx];
            row[xx] = (v == 0xFFFFFFFFu) ? HUI_COLOR_INPUT : v;
        }
    }
}

static void draw_grid(hdesk_t *d)
{
    int cols, rows, top;
    grid_geom(&cols, &rows, &top);
    if (g_count == 0) {
        const char *msg = g_search_mode ? "(NO SEARCH RESULTS)" :
                          (g_filter_len > 0 ? "(NO MATCHING FILES)" : "(EMPTY DIRECTORY)");
        hui_draw_text_px(&d->surf, content_x0() + 8, top + 30, msg, 14, HUI_COLOR_MUTED);
        return;
    }
    for (int i = g_scroll; i < g_count; i++) {
        int cx, cy;
        grid_cell_rect(i, &cx, &cy);
        if (cy + GRID_CH > g_win_h - 24) break;
        if (cx + GRID_CW > g_win_w - 8) break;
        int isdir = (g_types[i] == 'd');
        uint32_t bg = (i & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW;
        hdesk_fill_rect(d, cx, cy, GRID_CW, GRID_CH, bg);
        int drop = (g_drag_state == 2 && g_drop_row == i);
        uint32_t fr = (g_marked[i] || drop) ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER;
        hdesk_draw_frame(d, cx, cy, GRID_CW, GRID_CH, (g_marked[i] || drop) ? 2 : 1, fr);
        draw_mark_box(d, cx + 6, cy + 6, g_marked[i]);

        int tx = cx + (GRID_CW - THUMB_W) / 2;
        int ty = cy + 5;
        hdesk_fill_rect(d, tx, ty, THUMB_W, THUMB_H, HUI_COLOR_INPUT);
        hdesk_draw_frame(d, tx, ty, THUMB_W, THUMB_H, 1, HUI_COLOR_BORDER);
        if (isdir) {
            hdesk_fill_rect(d, tx, ty, THUMB_W, THUMB_H, HUI_COLOR_BTN);
            hdesk_draw_frame(d, tx, ty, THUMB_W, THUMB_H, 1, HUI_COLOR_BORDER);
            hui_draw_text_center_px(&d->surf, tx, ty + 12, THUMB_W, "DIR", 12, HUI_COLOR_ACCENT);
        } else if (is_image_name(g_names[i])) {
            char full[220];
            path_join(full, sizeof(full), g_path, g_names[i]);
            thumb_t *t = thumb_lookup(full);
            if (t && t->ok) {
                draw_thumb_rect(d, tx, ty, t);
            } else {
                const char *ph = ext_is(file_ext(g_names[i]), "png") ? "PNG" : "JPG";
                hui_draw_text_center_px(&d->surf, tx, ty + 12, THUMB_W, t ? "ERR" : ph, 12, HUI_COLOR_MUTED);
                if (!t && !g_thumb_pending) {
                    g_thumb_pending = 1;
                    copy_str(g_thumb_pending_path, sizeof(g_thumb_pending_path), full);
                }
            }
        } else {
            const char *e = file_ext(g_names[i]);
            char ic[6];
            int k = 0;
            if (e[0]) {
                for (; e[k] && k < 4; k++) {
                    char c = e[k];
                    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
                    ic[k] = c;
                }
                ic[k] = 0;
            } else {
                copy_str(ic, sizeof(ic), "FILE");
            }
            hui_draw_text_center_px(&d->surf, tx, ty + 12, THUMB_W, ic, 12, HUI_COLOR_MUTED);
        }
        draw_clipped_raw(d, cx + 6, cy + 45, g_names[i], GRID_CW - 12, 12, HUI_COLOR_TEXT);
        char meta[20];
        fmt_size(g_sizes[i], isdir, meta, sizeof(meta));
        hui_draw_text_px(&d->surf, cx + 6, cy + 62, meta, 10, HUI_COLOR_MUTED);
    }
}

static void draw_ctx_menu(hdesk_t *d)
{
    if (!g_ctx_open) return;
    int w = CTX_W;
    if (w > g_win_w - 8) w = g_win_w - 8;
    int h = g_ctx_n * CTX_ITEM_H + 8;
    int x = g_ctx_x, y = g_ctx_y;
    if (x + w > g_win_w - 4) x = g_win_w - 4 - w;
    if (y + h > g_win_h - 4) y = g_win_h - 4 - h;
    if (x < 4) x = 4;
    if (y < 4) y = 4;
    g_ctx_x = x; g_ctx_y = y;
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_ACCENT);
    for (int i = 0; i < g_ctx_n; i++) {
        int iy = y + 4 + i * CTX_ITEM_H;
        if ((g_ctx_ids[i] == ACT_CANCEL || g_ctx_ids[i] == ACT_REFRESH) && i > 0)
            hdesk_fill_rect(d, x + 2, iy - 2, w - 4, 1, HUI_COLOR_BORDER);
        uint32_t col = (g_ctx_ids[i] == ACT_DELETE || g_ctx_ids[i] == ACT_DELETE_MARKED)
                       ? HUI_COLOR_ERR : HUI_COLOR_TEXT;
        if (g_ctx_ids[i] == ACT_CANCEL) col = HUI_COLOR_MUTED;
        draw_clipped(d, x + 12, iy + 7, g_ctx_labels[i], w - 20, 13, col);
    }
}

static void draw_props(hdesk_t *d)
{
    if (!g_props_open) return;
    int dw, dh, dx, dy;
    props_geom(&dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 20, dy + 14, "PROPERTIES", 15, HUI_COLOR_ACCENT);

    int ly = dy + 44;
    int lx = dx + 20, vx = dx + 116;
    char tb[40];
    hui_draw_text_px(&d->surf, lx, ly, "NAME", 13, HUI_COLOR_MUTED);
    draw_clipped_raw(d, vx, ly, g_prop_name, dw - 136, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "TYPE", 13, HUI_COLOR_MUTED);
    draw_clipped(d, vx, ly, g_prop_type, dw - 136, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "SIZE", 13, HUI_COLOR_MUTED);
    fmt_size(g_prop_size, g_prop_isdir, tb, sizeof(tb));
    hui_draw_text_px(&d->surf, vx, ly, tb, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "MODIFIED", 13, HUI_COLOR_MUTED);
    fmt_time(g_prop_mtime, tb, sizeof(tb));
    hui_draw_text_px(&d->surf, vx, ly, tb, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "CHANGED", 13, HUI_COLOR_MUTED);
    fmt_time(g_prop_ctime, tb, sizeof(tb));
    hui_draw_text_px(&d->surf, vx, ly, tb, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "CREATED", 13, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, vx, ly, "N/A (EXT2 NO BIRTH TIME)", 13, HUI_COLOR_MUTED); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "OPENS WITH", 13, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, vx, ly, hui_tr(g_prop_openwith), 13, HUI_COLOR_TEXT); ly += 26;

    char perm[48];
    copy_str(perm, sizeof(perm), "PERMISSIONS  ");
    append_str(perm, sizeof(perm), (g_prop_mode & 0100000) ? "FILE " : "DIR  ");
    append_str(perm, sizeof(perm), "OCTAL ");
    char oct[4];
    oct[0] = (char)('0' + ((g_prop_perm >> 6) & 7));
    oct[1] = (char)('0' + ((g_prop_perm >> 3) & 7));
    oct[2] = (char)('0' + (g_prop_perm & 7));
    oct[3] = 0;
    append_str(perm, sizeof(perm), oct);
    hui_draw_text_px(&d->surf, lx, ly, perm, 13, HUI_COLOR_ACCENT); ly += 22;

    static const char *const who[3] = {"OWNER", "GROUP", "OTHER"};
    static const int bits[3][3] = {
        {0400, 0200, 0100}, {0040, 0020, 0010}, {0004, 0002, 0001}
    };
    for (int r = 0; r < 3; r++) {
        int ry = ly + r * 24;
        hui_draw_text_px(&d->surf, dx + 24, ry, who[r], 12, HUI_COLOR_MUTED);
        for (int c = 0; c < 3; c++) {
            int bx = dx + 118 + c * 54;
            int on = (g_prop_perm & bits[r][c]) != 0;
            hdesk_fill_rect(d, bx, ry, 17, 17, on ? HUI_COLOR_ACCENT : HUI_COLOR_INPUT);
            hdesk_draw_frame(d, bx, ry, 17, 17, 2, HUI_COLOR_BORDER);
            if (on)
                hui_draw_text_px(&d->surf, bx + 4, ry + 1, "X", 13,
                                 hui_color_on_accent(HUI_COLOR_ACCENT));
            hui_draw_text_px(&d->surf, bx + 22, ry + 1,
                             c == 0 ? "R" : (c == 1 ? "W" : "X"), 13, HUI_COLOR_TEXT);
        }
    }
    draw_button(d, dx + dw - 240, dy + dh - 44, 100, 28, "APPLY", 1);
    draw_button(d, dx + dw - 124, dy + dh - 44, 100, 28, "CLOSE", 0);
}

static void draw_prompt(hdesk_t *d)
{
    if (!g_prompt_open) return;
    int dx, dy, dw, dh;
    dialog_geom(430, 150, &dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 18, dy + 14, g_prompt_title, 15, HUI_COLOR_ACCENT);
    int fx = dx + 18, fy = dy + 46, fw = dw - 36;
    hdesk_fill_rect(d, fx, fy, fw, 30, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, fx, fy, fw, 30, 2, HUI_COLOR_ACCENT);
    draw_clipped_raw(d, fx + 8, fy + 7, g_prompt_buf, fw - 16, 14, HUI_COLOR_TEXT);
    int cx = fx + 8 + hui_text_width_raw(g_prompt_buf, 14);
    if (cx > fx + fw - 12) cx = fx + fw - 12;
    hdesk_fill_rect(d, cx, fy + 5, 2, 20, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 18, dy + 86,
                     "TYPE A NAME - NO '/' - ENTER CONFIRM - ESC CANCEL", 11, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 220, dy + dh - 42, 92, 28, "CANCEL", 0);
    draw_button(d, dx + dw - 116, dy + dh - 42, 98, 28, "OK", 1);
}

static void draw_confirm_del(hdesk_t *d)
{
    if (!g_confirm_del) return;
    int dx, dy, dw, dh;
    dialog_geom(430, 156, &dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ERR);
    hui_draw_text_px(&d->surf, dx + 18, dy + 14, "DELETE?", 16, HUI_COLOR_ERR);
    char ttl[80];
    if (g_confirm_mode == 1) {
        append_int(ttl, sizeof(ttl), 0);
        copy_str(ttl, sizeof(ttl), "");
        append_int(ttl, sizeof(ttl), g_confirm_count);
        append_str(ttl, sizeof(ttl), " MARKED ITEMS");
    } else {
        copy_str(ttl, sizeof(ttl), g_confirm_name);
    }
    draw_clipped_raw(d, dx + 18, dy + 46, ttl, dw - 36, 15, HUI_COLOR_TEXT);
    int isdir = g_confirm_mode == 0 && g_confirm_row >= 0 && g_confirm_row < g_count &&
                g_types[g_confirm_row] == 'd';
    const char *line = g_confirm_mode == 1
        ? "All marked files/folders and their contents will be deleted permanently."
        : (isdir ? "Folder and ALL contents will be deleted permanently."
                 : "File will be deleted permanently.");
    draw_clipped(d, dx + 18, dy + 74, line, dw - 36, 12, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 228, dy + dh - 42, 100, 28, "CANCEL", 0);
    draw_button(d, dx + dw - 118, dy + dh - 42, 100, 28, "DELETE", 1);
}

static void draw_viewer(hdesk_t *d)
{
    if (!g_view_open) return;
    int dx, dy, dw, dh;
    dialog_geom(g_win_w - 20, g_win_h - 34, &dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 14, dy + 10, "VIEWER", 15, HUI_COLOR_ACCENT);
    char ttl[160];
    copy_str(ttl, sizeof(ttl), g_view_name);
    if (g_view_png) {
        int iw = g_view_png == 2 ? g_view_jpeg_img.width : g_view_img.width;
        int ih = g_view_png == 2 ? g_view_jpeg_img.height : g_view_img.height;
        append_str(ttl, sizeof(ttl), hui_lang_is_zh() ? "  （" : "  (");
        append_str(ttl, sizeof(ttl), g_view_png == 2 ? "JPEG " : "PNG ");
        append_int(ttl, sizeof(ttl), iw);
        append_str(ttl, sizeof(ttl), "x");
        append_int(ttl, sizeof(ttl), ih);
        append_str(ttl, sizeof(ttl), hui_lang_is_zh() ? "）" : ")");
    } else {
        append_str(ttl, sizeof(ttl), hui_lang_is_zh() ? "  （只读文本）" : "  (READ-ONLY TEXT)");
    }
    draw_clipped_raw(d, dx + 104, dy + 11, ttl, dw - 130, 13, HUI_COLOR_TEXT);
    hdesk_fill_rect(d, dx + 12, dy + 36, dw - 24, 1, HUI_COLOR_BORDER);

    int bx = dx + 12, by = dy + 44, bw = dw - 24, bh = dh - 92;
    if (bw < 40) bw = 40;
    if (bh < 30) bh = 30;
    hdesk_fill_rect(d, bx, by, bw, bh, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, bx, by, bw, bh, 2, HUI_COLOR_BORDER);

    if (g_view_png && (g_view_png == 2 ? (g_view_jpeg_img.pixels != 0) : (g_view_img.pixels != 0))) {
        int iw = g_view_png == 2 ? g_view_jpeg_img.width : g_view_img.width;
        int ih = g_view_png == 2 ? g_view_jpeg_img.height : g_view_img.height;
        if (iw > 0 && ih > 0) {
            int aw = bw - 8, ah = bh - 8;
            int sw = aw, sh = (int)((long)ih * aw / (long)iw);
            if (sh > ah) { sh = ah; sw = (int)((long)iw * ah / (long)ih); }
            if (sw < 1) sw = 1;
            if (sh < 1) sh = 1;
            int ox = bx + 4 + (aw - sw) / 2, oy = by + 4 + (ah - sh) / 2;
            int us = d->surf.ui_scale_pct > 0 ? d->surf.ui_scale_pct
                                              : hui_ui_scale_get();
            int px0 = (int)((long long)ox * us / 100);
            int py0 = (int)((long long)oy * us / 100);
            int px1 = (int)(((long long)(ox + sw) * us + 99) / 100);
            int py1 = (int)(((long long)(oy + sh) * us + 99) / 100);
            if (px0 < 0) px0 = 0;
            if (py0 < 0) py0 = 0;
            if (px1 > d->surf.w) px1 = d->surf.w;
            if (py1 > d->surf.h) py1 = d->surf.h;
            if (px1 <= px0) px1 = px0 + 1;
            if (py1 <= py0) py1 = py0 + 1;
            for (int yy = py0; yy < py1; yy++) {
                int sy = (int)((long)(yy - py0) * ih / (long)(py1 - py0));
                uint32_t *row = d->surf.px + yy * d->surf.stride;
                for (int xx = px0; xx < px1; xx++) {
                    int sx = (int)((long)(xx - px0) * iw / (long)(px1 - px0));
                    row[xx] = g_view_png == 2 ? wp_jpeg_rgb_at(&g_view_jpeg_img, sx, sy)
                                              : wp_png_rgb_at(&g_view_img, sx, sy);
                }
            }
        }
    } else {
        int maxw = bw - 20;
        build_vlines(maxw);
        int rows = (bh - 12) / 17;
        if (rows < 1) rows = 1;
        int maxs = g_vline_count - rows;
        if (maxs < 0) maxs = 0;
        if (g_view_scroll > maxs) g_view_scroll = maxs;
        if (g_view_scroll < 0) g_view_scroll = 0;
        for (int r = 0; r < rows; r++) {
            int li = g_view_scroll + r;
            if (li >= g_vline_count) break;
            hui_draw_text_px_raw(&d->surf, bx + 10, by + 7 + r * 17, g_vlines[li], 13,
                                 HUI_COLOR_TEXT);
        }
    }

    char st[160];
    if (g_view_png) {
        copy_str(st, sizeof(st), g_view_png == 2 ? hui_tr("JPEG IMAGE - ESC CLOSE")
                                                 : hui_tr("PNG IMAGE - ESC CLOSE"));
    } else {
        copy_str(st, sizeof(st), hui_lang_is_zh() ? "第 " : "LINE ");
        append_int(st, sizeof(st), g_view_scroll + 1);
        append_str(st, sizeof(st), " / ");
        append_int(st, sizeof(st), g_vline_count);
        append_str(st, sizeof(st), g_view_trunc
                   ? hui_tr("  -  TRUNCATED AT 4096 BYTES") : "");
    }
    draw_clipped_raw(d, dx + 16, dy + dh - 32, st, dw - 150, 11, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 112, dy + dh - 40, 96, 28, "CLOSE", 1);
}

static void draw_progress(hdesk_t *d)
{
    if (!g_prog_active) return;
    int dx, dy, dw, dh;
    progress_geom(&dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    g_prog_anim++;
    hui_draw_text_px(&d->surf, dx + 16, dy + 12, g_prog_title, 14, HUI_COLOR_ACCENT);
    draw_clipped_raw(d, dx + 16, dy + 38, g_prog_detail, dw - 32, 12, HUI_COLOR_TEXT);
    int bar_x = dx + 16, bar_y = dy + 64, bar_w = dw - 32, bar_h = 14;
    hdesk_fill_rect(d, bar_x, bar_y, bar_w, bar_h, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, bar_x, bar_y, bar_w, bar_h, 2, HUI_COLOR_BORDER);
    long long fw = 0;
    if (g_prog_total > 0) {
        fw = (long long)(bar_w - 4) * g_prog_done / g_prog_total;
        if (fw < 0) fw = 0;
        if (fw > bar_w - 4) fw = bar_w - 4;
        if (g_prog_done > 0 && fw < 2) fw = 2;
    }
    if (fw > 0) hdesk_fill_rect(d, bar_x + 2, bar_y + 2, (int)fw, bar_h - 4, HUI_COLOR_ACCENT);
    char pct[64];
    copy_str(pct, sizeof(pct), "PROGRESS ");
    if (g_prog_total > 0) {
        int p = (int)((long long)g_prog_done * 100 / g_prog_total);
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        append_int(pct, sizeof(pct), p);
        append_str(pct, sizeof(pct), "%  ");
    }
    append_int(pct, sizeof(pct), g_prog_done);
    append_str(pct, sizeof(pct), " / ");
    append_int(pct, sizeof(pct), g_prog_total);
    hui_draw_text_px(&d->surf, dx + 16, dy + 84, pct, 11, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 106, dy + dh - 40, 94, 28, "CANCEL", 0);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    files_layout();
    clamp_scroll();

    /* P2-1b：标签条（最多 4 个，+ 新建，x 关闭）。 */
    for (int i = 0; i < g_tab_count; i++) {
        int tx = 10 + i * (g_tab_w + 4);
        int active = (i == g_tab_cur);
        hdesk_fill_rect(d, tx, g_tab_y, g_tab_w, g_tab_h, active ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
        hdesk_draw_frame(d, tx, g_tab_y, g_tab_w, g_tab_h, 1,
                         active ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
        char lb[48];
        tab_label_at(i, lb, sizeof(lb));
        draw_clipped_raw(d, tx + 6, g_tab_y + (g_tab_h - 14) / 2, lb, g_tab_w - 24, 12,
                         active ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
        hui_draw_text_px(&d->surf, tx + g_tab_w - 14, g_tab_y + (g_tab_h - 14) / 2, "x", 12,
                         active ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_MUTED);
    }
    if (g_tab_count < TAB_MAX) {
        int nx = 10 + g_tab_count * (g_tab_w + 4);
        hdesk_fill_rect(d, nx, g_tab_y, 24, g_tab_h, HUI_COLOR_BTN);
        hdesk_draw_frame(d, nx, g_tab_y, 24, g_tab_h, 1, HUI_COLOR_BORDER);
        hui_draw_text_center_px(&d->surf, nx, g_tab_y + (g_tab_h - 14) / 2, 24, "+", 14, HUI_COLOR_TEXT);
    }

    for (int i = 0; i < 3; i++)
        draw_button(d, g_nav_x[i], g_nav_y, g_nav_w, g_nav_h, g_nav[i].label, 0);
    draw_button(d, g_refresh_x, g_refresh_y, g_refresh_w, g_refresh_h, "REFRESH", 0);
    draw_button(d, g_view_x, g_ctrl_y, g_ctrl_view_w, g_ctrl_h,
                g_grid_view ? "LIST" : "GRID", 0);
    char sl[24];
    copy_str(sl, sizeof(sl), "SORT:");
    append_str(sl, sizeof(sl), g_sort_mode == SORT_DATE ? "DATE" :
               (g_sort_mode == SORT_SIZE ? "SIZE" : "NAME"));
    draw_button(d, g_sort_x, g_ctrl_y, g_ctrl_sort_w, g_ctrl_h, sl, 0);
    draw_button(d, g_dir_x, g_ctrl_y, g_ctrl_dir_w, g_ctrl_h,
                g_sort_desc ? "DESC" : "ASC", 0);
    int all_on = g_count > 0 && marked_count() == g_count;
    draw_button(d, g_all_x, g_ctrl_y, g_ctrl_all_w, g_ctrl_h,
                all_on ? "NONE" : "ALL", 0);

    /* 路径栏 + 过滤输入框（同一行，用竖线分隔）。 */
    hdesk_fill_rect(d, g_path_x, g_path_y, g_path_w, g_path_h, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, g_path_x, g_path_y, g_path_w, g_path_h, 2, HUI_COLOR_BORDER);
    int fx, fy, fw, fh;
    filter_rect(&fx, &fy, &fw, &fh);
    hdesk_fill_rect(d, fx - 1, fy + 2, 1, fh - 4, HUI_COLOR_BORDER);
    int path_text_w = fx - (g_path_x + 8) - 6;
    if (path_text_w < 20) path_text_w = 20;
    char pshow[240];
    if (g_search_mode) {
        copy_str(pshow, sizeof(pshow), "SEARCH: ");
        append_str(pshow, sizeof(pshow), g_search_query);
        append_str(pshow, sizeof(pshow), "  IN ");
        append_str(pshow, sizeof(pshow), g_path);
    } else {
        copy_str(pshow, sizeof(pshow), g_path);
    }
    draw_clipped_raw(d, g_path_x + 8, g_path_y + (g_path_h - 15) / 2, pshow,
                     path_text_w, 13, HUI_COLOR_ACCENT);
    char fbuf[80];
    copy_str(fbuf, sizeof(fbuf), "FILTER:");
    if (g_filter_len > 0) {
        append_str(fbuf, sizeof(fbuf), " ");
        append_str(fbuf, sizeof(fbuf), g_filter);
    }
    draw_clipped_raw(d, fx + 8, g_path_y + (g_path_h - 14) / 2, fbuf,
                     fw - 16, 12, g_filter_len > 0 ? HUI_COLOR_TEXT : HUI_COLOR_MUTED);
    if (g_filter_focus) {
        hdesk_draw_frame(d, fx, g_path_y, fw, g_path_h, 2, HUI_COLOR_ACCENT);
        int cw = hui_text_width_raw(fbuf, 12);
        if (cw > fw - 20) cw = fw - 20;
        hdesk_fill_rect(d, fx + 8 + cw + 2, g_path_y + 4, 2, g_path_h - 8,
                        HUI_COLOR_ACCENT);
    }

    /* P2-1b：快捷目录条（用户钉选的常用位置 + 当前目录钉/取消 + SEARCH）。 */
    {
        int lx = g_quick_x + 2;
        int limit = g_search_x - 6;
        for (int i = 0; i < g_quick_n; i++) {
            char lb[24];
            quick_label(i, lb, sizeof(lb));
            int lw = hui_text_width_raw(lb, 12) + 12;
            if (lx + lw > limit) break;
            int on = streq(g_path, g_quick[i]) && !g_search_mode;
            hdesk_fill_rect(d, lx, g_quick_y, lw, g_quick_h, on ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
            hdesk_draw_frame(d, lx, g_quick_y, lw, g_quick_h, 1, on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
            draw_clipped_raw(d, lx + 6, g_quick_y + 3, lb, lw - 10, 12,
                             on ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
            lx += lw + 4;
        }
        int here = 0;
        for (int i = 0; i < g_quick_n; i++) if (streq(g_path, g_quick[i])) here = 1;
        if (lx + 18 <= limit) {
            hdesk_fill_rect(d, lx, g_quick_y, 18, g_quick_h, HUI_COLOR_BTN);
            hdesk_draw_frame(d, lx, g_quick_y, 18, g_quick_h, 1, HUI_COLOR_BORDER);
            hui_draw_text_center_px(&d->surf, lx, g_quick_y + 3, 18, here ? "-" : "+", 13,
                                    HUI_COLOR_TEXT);
        }
    }
    draw_button(d, g_search_x, g_search_y, g_search_w, g_search_h, "SEARCH", g_search_mode);

    /* P2-1b：左侧目录树（窄窗自动隐藏）。 */
    if (g_tree_visible) {
        hdesk_fill_rect(d, g_tree_x, g_tree_y, g_tree_w, g_tree_h, HUI_COLOR_FIELD);
        hdesk_draw_frame(d, g_tree_x, g_tree_y, g_tree_w, g_tree_h, 1, HUI_COLOR_BORDER);
        int trh = TREE_ROW_H;
        int tv = g_tree_h / trh;
        if (tv < 1) tv = 1;
        for (int vi = 0; vi < tv; vi++) {
            int ti = g_tree_scroll + vi;
            if (ti >= g_tree_n) break;
            int ty = g_tree_y + 2 + vi * trh;
            if (ty + trh > g_tree_y + g_tree_h) break;
            int sel = (ti == g_tree_sel);
            uint32_t tbg = sel ? HUI_COLOR_ACCENT : ((ti & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
            hdesk_fill_rect(d, g_tree_x + 1, ty, g_tree_w - 2, trh - 1, tbg);
            if (g_drag_state == 2 && g_drop_tree == ti)
                hdesk_draw_frame(d, g_tree_x + 1, ty, g_tree_w - 2, trh - 1, 2, HUI_COLOR_ACCENT);
            int ind = 5 + (int)g_tree_depth[ti] * 10;
            char ar = g_tree_exp[ti] ? 'v' : '>';
            hui_draw_text_px(&d->surf, g_tree_x + ind, ty + 2, (char[]){(char)ar, 0}, 11,
                             sel ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_ACCENT);
            draw_clipped_raw(d, g_tree_x + ind + 11, ty + 2, g_tree_label[ti],
                             g_tree_w - ind - 16, 11,
                             sel ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
        }
    }

    if (!g_grid_view) {
        int date_x, size_x, show_date;
        files_cols(&date_x, &size_x, &show_date);
        int x0 = content_x0();
        int name_max = (show_date ? date_x : size_x) - (x0 + 54) - 8;
        if (name_max < 24) name_max = 24;
        hui_draw_text_px(&d->surf, x0 + 54, g_head_y, "NAME", 12, HUI_COLOR_ACCENT);
        if (show_date)
            hui_draw_text_px(&d->surf, date_x, g_head_y, "MODIFIED", 12, HUI_COLOR_ACCENT);
        hui_draw_text_px(&d->surf, size_x, g_head_y, "SIZE", 12, HUI_COLOR_ACCENT);
        if (g_status) {
            hui_draw_text_px(&d->surf, x0 + 8, g_row_y0 + 14, g_err, 13, HUI_COLOR_ERR);
        } else if (g_count == 0) {
            const char *msg = g_search_mode ? "(NO SEARCH RESULTS)" :
                              (g_filter_len > 0 ? "(NO MATCHING FILES)" : "(EMPTY DIRECTORY)");
            hui_draw_text_px(&d->surf, x0 + 8, g_row_y0 + 14, msg, 13, HUI_COLOR_MUTED);
        } else {
            int vis = list_visible_rows();
            for (int vi = 0; vi < vis; vi++) {
                int i = g_scroll + vi;
                if (i >= g_count) break;
                int y = g_row_y0 + vi * ROW_H;
                if (y + ROW_H - 2 > g_win_h - 24) break;
                int isdir = (g_types[i] == 'd');
                hdesk_fill_rect(d, x0, y, g_win_w - 12 - x0, ROW_H - 2,
                                (i & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
                if (g_marked[i])
                    hdesk_draw_frame(d, x0, y, g_win_w - 12 - x0, ROW_H - 2, 2, HUI_COLOR_ACCENT);
                if ((g_ctx_open && g_ctx_row == i) || (g_props_open && g_prop_row == i) ||
                    (g_drag_state == 2 && g_drop_row == i))
                    hdesk_draw_frame(d, x0, y, g_win_w - 12 - x0, ROW_H - 2, 2, HUI_COLOR_ACCENT);
                draw_mark_box(d, x0 + 4, y + 4, g_marked[i]);
                hdesk_draw_text(d, x0 + 24, y + 4, isdir ? "[D]" : "[F]", 1,
                                isdir ? HUI_COLOR_ACCENT : HUI_COLOR_MUTED);
                draw_clipped_raw(d, x0 + 54, y + 4, g_names[i], name_max, 13, HUI_COLOR_TEXT);
                char tb[32];
                if (show_date) {
                    fmt_time(g_mtime[i], tb, sizeof(tb));
                    hui_draw_text_px(&d->surf, date_x, y + 4, tb, 12, HUI_COLOR_MUTED);
                }
                fmt_size(g_sizes[i], isdir, tb, sizeof(tb));
                hui_draw_text_px(&d->surf, size_x, y + 4, tb, 12, HUI_COLOR_MUTED);
            }
        }
    } else {
        draw_grid(d);
    }

    char info[260];
    info[0] = 0;
    if (hui_lang_is_zh()) {
        append_str(info, sizeof(info), "共 ");
        append_int(info, sizeof(info), g_total);
        append_str(info, sizeof(info), " 项");
    } else {
        append_str(info, sizeof(info), "ENTRIES ");
        append_int(info, sizeof(info), g_total);
    }
    if (g_raw_count < g_total) {
        append_str(info, sizeof(info), " SHOWING ");
        append_int(info, sizeof(info), g_raw_count);
    }
    if (g_search_mode) {
        append_str(info, sizeof(info), "  SEARCH(");
        append_int(info, sizeof(info), g_count);
        append_str(info, sizeof(info), g_search_trunc ? "+)  DIRS " : ")  DIRS ");
        append_int(info, sizeof(info), g_search_dirs);
    } else if (g_filter_len > 0) {
        append_str(info, sizeof(info), "  FILTER(");
        append_int(info, sizeof(info), g_count);
        append_str(info, sizeof(info), ")");
    }
    append_str(info, sizeof(info), "  TABS ");
    append_int(info, sizeof(info), g_tab_count);
    append_str(info, sizeof(info), "/4");
    if (g_grid_view) append_str(info, sizeof(info), "  GRID");
    int mc = marked_count();
    if (mc > 0) {
        append_str(info, sizeof(info), "  MARKS ");
        append_int(info, sizeof(info), mc);
    }
    if (g_clip_count > 0) {
        append_str(info, sizeof(info), "  CLIP ");
        append_int(info, sizeof(info), g_clip_count);
    }
    if (g_count > 0) {
        int cols, rows, top;
        grid_geom(&cols, &rows, &top);
        int per = g_grid_view ? cols * rows : list_visible_rows();
        if (g_count > per || g_scroll > 0) {
            append_str(info, sizeof(info), "  ITEMS ");
            append_int(info, sizeof(info), g_scroll + 1);
            append_str(info, sizeof(info), "-");
            int hi = g_scroll + per;
            if (hi > g_count) hi = g_count;
            append_int(info, sizeof(info), hi);
            append_str(info, sizeof(info), "/");
            append_int(info, sizeof(info), g_count);
        }
    }
    /* OPEN-DESK-FILES-COMPACT-01: 宽窗单行显示状态+完整提示；窄窗（<640）
     * 拆成两行，按可用宽度选择能完整显示的最长提示，避免 200% compact 被裁。 */
    if (g_win_w >= 640) {
        append_str(info, sizeof(info),
                   hui_tr("  - T NEW  X CLOSE  / SEARCH  DRAG MOVE  ESC EXIT"));
        draw_clipped_raw(d, 14, g_win_h - 21, info, g_win_w - 28, 11, HUI_COLOR_MUTED);
    } else {
        int maxw = g_win_w - 28;
        if (maxw < 40) maxw = 40;
        draw_clipped_raw(d, 14, g_win_h - 23, info, maxw, 11, HUI_COLOR_MUTED);
        static const char *const hints[] = {
            "T NEW  X CLOSE  / SEARCH  DRAG MOVE  ESC EXIT",
            "T NEW X CLOSE /SEARCH ESC EXIT",
            "/ SEARCH  ESC EXIT",
            "/ SEARCH"
        };
        const char *hint = hints[3];
        for (int hi = 0; hi < 4; hi++) {
            const char *tr = hui_tr(hints[hi]);
            if (hui_text_width_raw(tr, 11) <= maxw) { hint = tr; break; }
        }
        draw_clipped_raw(d, 14, g_win_h - 11, hint, maxw, 11, HUI_COLOR_MUTED);
    }

    if (g_ticks - g_msg_ticks < 360 && g_msg[0]) {
        int mw = 260;
        if (mw > g_win_w - 20) mw = g_win_w - 20;
        int mx = g_win_w - 10 - mw;
        if (mx < 10) mx = 10;
        int my = g_win_h - 48;
        hdesk_fill_rect(d, mx, my, mw, 24, HUI_COLOR_ROW);
        hdesk_draw_frame(d, mx, my, mw, 24, 2, HUI_COLOR_ACCENT);
        draw_clipped(d, mx + 8, my + 5, g_msg, mw - 16, 12, HUI_COLOR_ACCENT);
    }

    if (g_drag_state == 2 && g_drag_row >= 0 && g_drag_row < g_count) {
        char gl[80];
        copy_str(gl, sizeof(gl), "MOVE ");
        append_str(gl, sizeof(gl), g_names[g_drag_row]);
        int gw = hui_text_width_raw(gl, 12) + 16;
        if (gw > 230) gw = 230;
        int gx = g_drag_x + 10, gy = g_drag_y + 10;
        if (gx + gw > g_win_w - 4) gx = g_win_w - 4 - gw;
        if (gy + 24 > g_win_h - 4) gy = g_win_h - 28;
        if (gx < 4) gx = 4;
        if (gy < 4) gy = 4;
        hdesk_fill_rect(d, gx, gy, gw, 24, HUI_COLOR_ROW);
        hdesk_draw_frame(d, gx, gy, gw, 24, 2, HUI_COLOR_ACCENT);
        draw_clipped(d, gx + 8, gy + 5, gl, gw - 16, 12, HUI_COLOR_ACCENT);
    }

    draw_ctx_menu(d);
    draw_props(d);
    draw_prompt(d);
    draw_confirm_del(d);
    draw_viewer(d);
    draw_progress(d);
}

/* ------------------------------ 事件 ------------------------------ */

static void prompt_key(int code)
{
    if (code == 27) { g_prompt_open = 0; g_need_draw = 1; return; }
    if (code == '\n' || code == '\r' || code == 0x1C) { prompt_commit(); return; }
    if (code == 8 || code == 127 || code == 0x0E) {
        if (g_prompt_len > 0) g_prompt_buf[--g_prompt_len] = 0;
        g_need_draw = 1;
        return;
    }
    if (code >= 32 && code <= 126 && g_prompt_len < 62) {
        g_prompt_buf[g_prompt_len++] = (char)code;
        g_prompt_buf[g_prompt_len] = 0;
        g_need_draw = 1;
    }
}

static void viewer_scroll(int d)
{
    g_view_scroll += d;
    if (g_view_scroll < 0) g_view_scroll = 0;
    g_need_draw = 1;
}

static void log_filter(const char *why)
{
    printf("[FILES-GUI] filter why=%s text=%s matches=%d raw=%d\n",
           why, g_filter, g_count, g_raw_count);
}

static void toggle_grid_view(void)
{
    g_grid_view = !g_grid_view;
    g_scroll = 0;
    g_ctx_open = 0;
    g_props_open = 0;
    printf("[FILES-GUI] view mode=%s count=%d\n", g_grid_view ? "grid" : "list", g_count);
    g_need_draw = 1;
}

static void cycle_sort(void)
{
    g_sort_mode = (g_sort_mode + 1) % 3;
    rebuild_view();
    printf("[FILES-GUI] sort mode=%s desc=%d count=%d\n",
           g_sort_mode == SORT_DATE ? "date" : (g_sort_mode == SORT_SIZE ? "size" : "name"),
           g_sort_desc, g_count);
    g_need_draw = 1;
}

static void toggle_sort_dir(void)
{
    g_sort_desc = !g_sort_desc;
    rebuild_view();
    printf("[FILES-GUI] sort mode=%s desc=%d count=%d\n",
           g_sort_mode == SORT_DATE ? "date" : (g_sort_mode == SORT_SIZE ? "size" : "name"),
           g_sort_desc, g_count);
    g_need_draw = 1;
}

static void toggle_mark_all(void)
{
    int all_on = g_count > 0 && marked_count() == g_count;
    int n = 0;
    for (int i = 0; i < g_count && i < MAX_ENT; i++) {
        if (streq(g_names[i], "..")) { g_marked[i] = 0; continue; }
        g_marked[i] = all_on ? 0 : 1;
        if (g_marked[i]) n++;
    }
    printf("[FILES-GUI] mark-all marked=%d count=%d\n", n, g_count);
    note_msg(all_on ? "MARKS CLEARED" : "ALL MARKED");
    g_need_draw = 1;
}

static void filter_log_commit(const char *why)
{
    log_filter(why);
}

static void filter_rebuild_log(const char *why)
{
    rebuild_view();
    log_filter(why);
    g_need_draw = 1;
}

static void filter_key(int code)
{
    if (code == 27) {
        if (g_filter_len > 0) {
            g_filter[0] = 0;
            g_filter_len = 0;
            filter_rebuild_log("esc-clear");
        }
        g_filter_focus = 0;
        g_need_draw = 1;
        return;
    }
    if (code == '\r' || code == '\n' || code == 0x1C) {
        g_filter_focus = 0;
        filter_log_commit("commit");
        if (g_filter_len > 0) {
            char q[48];
            copy_str(q, sizeof(q), g_filter);
            run_search(q);
        } else {
            g_need_draw = 1;
        }
        return;
    }
    if (code == 8 || code == 127 || code == 0x0E) {
        if (g_filter_len > 0) {
            int j = g_filter_len - 1;
            while (j > 0 && ((unsigned char)g_filter[j] & 0xC0) == 0x80) j--;
            g_filter_len = j;
            g_filter[j] = 0;
            filter_rebuild_log("backspace");
        }
        g_need_draw = 1;
        return;
    }
    if (code >= 32 && code <= 126 && g_filter_len < (int)sizeof(g_filter) - 1) {
        g_filter[g_filter_len++] = (char)code;
        g_filter[g_filter_len] = 0;
        filter_rebuild_log("type");
    }
}

static void filter_append_text(const char *text)
{
    if (!text || !text[0]) return;
    int n = (int)strlen(text);
    if (g_filter_len + n > (int)sizeof(g_filter) - 1) {
        n = (int)sizeof(g_filter) - 1 - g_filter_len;
        while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
    }
    if (n <= 0) return;
    for (int i = 0; i < n; i++) g_filter[g_filter_len + i] = text[i];
    g_filter_len += n;
    g_filter[g_filter_len] = 0;
    filter_rebuild_log("ime");
}

static void drag_begin_pending(int row, int x, int y)
{
    g_drag_state = 1;
    g_drag_row = row;
    g_drag_x0 = g_drag_x = x;
    g_drag_y0 = g_drag_y = y;
    g_drop_tree = -1;
    g_drop_row = -1;
}

static int drag_update_target(void)
{
    g_drop_tree = -1;
    g_drop_row = -1;
    int tr = tree_row_at(g_drag_x, g_drag_y);
    if (tr >= 0) { g_drop_tree = tr; return 1; }
    if (g_grid_view) {
        int idx = grid_item_at(g_drag_x, g_drag_y);
        if (idx >= 0 && idx != g_drag_row && g_types[idx] == 'd' && !streq(g_names[idx], "..")) {
            g_drop_row = idx;
            return 1;
        }
    } else {
        int row = list_row_at(g_drag_x, g_drag_y);
        if (row >= 0 && row != g_drag_row && g_types[row] == 'd' && !streq(g_names[row], "..")) {
            g_drop_row = row;
            return 1;
        }
    }
    return 0;
}

static void drag_update_xy(int x, int y)
{
    g_drag_x = x;
    g_drag_y = y;
    if (g_drag_state == 1) {
        int dx = x - g_drag_x0, dy = y - g_drag_y0;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (dx + dy >= DRAG_THRESH) {
            g_drag_state = 2;
            printf("[FILES-GUI] drag begin row=%d name=%s from=%d,%d\n",
                   g_drag_row, g_names[g_drag_row], g_drag_x0, g_drag_y0);
            note_msg("DROP ON A FOLDER TO MOVE");
        }
    }
    if (g_drag_state == 2) {
        drag_update_target();
        g_need_draw = 1;
    }
}

static void drag_release(void)
{
    if (g_drag_state == 1) {
        int row = g_drag_row;
        g_drag_state = 0;
        if (row >= 0 && row < g_count) {
            open_default(row);
            g_need_draw = 1;
        }
        return;
    }
    if (g_drag_state == 2) {
        int row = g_drag_row;
        char dst[200];
        int has = 0;
        const char *via = "list";
        if (g_drop_tree >= 0 && g_drop_tree < g_tree_n) {
            copy_str(dst, sizeof(dst), g_tree_path[g_drop_tree]);
            has = 1; via = "tree";
        } else if (g_drop_row >= 0 && g_drop_row < g_count && g_types[g_drop_row] == 'd') {
            path_join(dst, sizeof(dst), g_path, g_names[g_drop_row]);
            has = 1; via = g_grid_view ? "grid" : "list";
        }
        g_drag_state = 0;
        g_drop_tree = -1;
        g_drop_row = -1;
        if (has) {
            move_item_to(row, dst, via);
        } else {
            printf("[FILES-GUI] drag cancel row=%d name=%s\n", row, (row >= 0 && row < g_count) ? g_names[row] : "?");
            note_msg("MOVE CANCELED");
            g_need_draw = 1;
        }
        return;
    }
}

static void normal_key(int code, int *quit)
{
    if (code == 27) {
        if (g_search_mode) { search_exit(); return; }
        *quit = 1; return;
    }
    if (code == 't' || code == 'T') { tab_new(); return; }
    if (code == 'x' || code == 'X') { tab_close(); return; }
    if (code >= '1' && code <= '4') {
        int idx = code - '1';
        if (idx < g_tab_count) { tabs_store(); tabs_restore(idx); }
        return;
    }
    if (code == '/') {
        g_prompt_open = 1; g_prompt_kind = PR_SEARCH; g_prompt_row = -1;
        copy_str(g_prompt_title, sizeof(g_prompt_title), "SEARCH (RECURSIVE)");
        copy_str(g_prompt_buf, sizeof(g_prompt_buf), g_filter);
        g_prompt_len = (int)strlen(g_prompt_buf);
        printf("[FILES-GUI] prompt search dir=%s\n", g_path);
        g_need_draw = 1;
        return;
    }
    if (code == 'r' || code == 'R') { load_dir(g_path); g_need_draw = 1; return; }
    if (code == 'g' || code == 'G' || code == 'v' || code == 'V') { toggle_grid_view(); return; }
    if (code == 's' || code == 'S') { cycle_sort(); return; }
    if (code == 'o' || code == 'O') { toggle_sort_dir(); return; }
    if (code == 'a' || code == 'A') { toggle_mark_all(); return; }
    if (code == 'f' || code == 'F') {
        g_filter_focus = 1;
        g_ctx_open = 0;
        printf("[FILES-GUI] filter focus\n");
        g_need_draw = 1;
        return;
    }
    if (g_tree_visible && g_last_mx >= g_tree_x && g_last_mx < g_tree_x + g_tree_w &&
        g_last_my >= g_tree_y && g_last_my < g_tree_y + g_tree_h &&
        (code == 0x90 || code == 0x48 || code == 0x91 || code == 0x50 ||
         code == 0x94 || code == 0x99 || code == 0x95 || code == 0x9A ||
         code == 0x96 || code == 0x97)) {
        int vis = g_tree_h / TREE_ROW_H; if (vis < 1) vis = 1;
        if (code == 0x96) g_tree_scroll = 0;
        else if (code == 0x97) g_tree_scroll = g_tree_n - vis;
        else if (code == 0x90 || code == 0x48) g_tree_scroll -= 1;
        else if (code == 0x91 || code == 0x50) g_tree_scroll += 1;
        else if (code == 0x94 || code == 0x99) g_tree_scroll -= vis;
        else g_tree_scroll += vis;
        if (g_tree_scroll < 0) g_tree_scroll = 0;
        if (g_tree_scroll > g_tree_n - vis) g_tree_scroll = g_tree_n - vis;
        if (g_tree_scroll < 0) g_tree_scroll = 0;
        printf("[FILES-GUI] tree scroll=%d n=%d vis=%d\n", g_tree_scroll, g_tree_n, vis);
        g_need_draw = 1;
        return;
    }
    if (code == 0x90 || code == 0x48) { scroll_by(-1); return; }
    if (code == 0x91 || code == 0x50) { scroll_by(1); return; }
    if (code == 0x94 || code == 0x99) { scroll_by(-2); return; }
    if (code == 0x95 || code == 0x9A) { scroll_by(2); return; }
    if (code == 0x96) { g_scroll = 0; clamp_scroll(); g_need_draw = 1; return; }
    if (code == 0x97) { g_scroll = g_count; clamp_scroll(); g_need_draw = 1; return; }
}

int main(void)
{
    printf("[FILES-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "FILES") != 0) {
        printf("[FILES-GUI] FAIL connect\n");
        return 1;
    }
    g_desk = &d;
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    files_layout();
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    quick_load();
    load_dir(g_path);
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[FILES-GUI] READY pid=%d raw=%d total=%d visible=%d view=list sort=name desc=0 filter=\n",
           getpid(), g_raw_count, g_total, g_count);

    int quit = 0;
    g_prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        char evtext[48];
        while (hdesk_poll_event_ex(&d, &kind, &code, &x, &y, &buttons,
                                   evtext, (int)sizeof(evtext))) {
            if (kind == HDESK_EV_TEXT) {
                if (g_filter_focus) filter_append_text(evtext);
                continue;
            }
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                files_layout();
                g_ctx_open = 0;
                g_drag_state = 0;
                g_drop_tree = -1;
                g_drop_row = -1;
                g_scroll = 0;
                printf("[FILES-GUI] resize %dx%d reflow rows=%d\n",
                       g_win_w, g_win_h, list_visible_rows());
                g_need_draw = 1;
                continue;
            }
            if (kind == HDESK_EV_KEY) {
                if (g_prompt_open) { prompt_key(code); continue; }
                if (g_confirm_del) {
                    if (code == 27) {
                        g_confirm_del = 0; note_msg("DELETE CANCELLED"); g_need_draw = 1;
                    } else if (code == '\n' || code == '\r' || code == 0x1C) {
                        int mode = g_confirm_mode, row = g_confirm_row;
                        g_confirm_del = 0;
                        if (mode == 1) do_delete_marked(); else do_delete_row(row);
                    }
                    continue;
                }
                if (g_view_open) {
                    if (code == 27) { g_view_open = 0; g_need_draw = 1; }
                    else if (code == 0x90 || code == 0x48) viewer_scroll(-1);
                    else if (code == 0x91 || code == 0x50) viewer_scroll(1);
                    else if (code == 0x94) viewer_scroll(-8);
                    else if (code == 0x95) viewer_scroll(8);
                    else if (code == 0x96) { g_view_scroll = 0; g_need_draw = 1; }
                    else if (code == 0x97) { g_view_scroll = 9999; g_need_draw = 1; }
                    continue;
                }
                if (g_props_open) {
                    if (code == 27) { g_props_open = 0; g_need_draw = 1; }
                    else if (code == '\n' || code == '\r' || code == 0x1C) prop_apply();
                    continue;
                }
                if (g_filter_focus) { filter_key(code); continue; }
                if (g_ctx_open) {
                    if (code == 27) { g_ctx_open = 0; g_need_draw = 1; }
                    continue;
                }
                normal_key(code, &quit);
                continue;
            }
            if (kind == HDESK_EV_MOUSE) {
                g_last_mx = x; g_last_my = y;
                /* P2-2: signed 滚轮增量放在 code（正=上滚）；目录树/列表/网格/查看器。 */
                int wheel = code;
                if (wheel != 0) {
                    if (g_view_open) {
                        int steps = wheel > 0 ? wheel : -wheel;
                        if (steps > 3) steps = 3;
                        for (int k = 0; k < steps; k++) viewer_scroll(wheel > 0 ? -3 : 3);
                        printf("[FILES-GUI] wheel viewer delta=%d scroll=%d\n", wheel, g_view_scroll);
                        g_need_draw = 1;
                        continue;
                    }
                    if (g_prompt_open || g_confirm_del || g_props_open) continue;
                    if (g_ctx_open) { g_need_draw = 1; continue; }
                    if (g_tree_visible && x >= g_tree_x && x < g_tree_x + g_tree_w &&
                        y >= g_tree_y && y < g_tree_y + g_tree_h) {
                        int vis = g_tree_h / TREE_ROW_H; if (vis < 1) vis = 1;
                        int old = g_tree_scroll;
                        g_tree_scroll -= wheel;
                        if (g_tree_scroll > g_tree_n - vis) g_tree_scroll = g_tree_n - vis;
                        if (g_tree_scroll < 0) g_tree_scroll = 0;
                        printf("[FILES-GUI] tree wheel delta=%d scroll=%d/%d\n",
                               wheel, g_tree_scroll, g_tree_n - vis > 0 ? g_tree_n - vis : 0);
                        if (old != g_tree_scroll) g_need_draw = 1;
                        continue;
                    }
                    int steps = wheel > 0 ? wheel : -wheel;
                    if (steps > 3) steps = 3;
                    for (int k = 0; k < steps; k++)
                        scroll_by(wheel > 0 ? -1 : 1);
                    printf("[FILES-GUI] wheel delta=%d top=%d view=%s\n",
                           wheel, g_scroll, g_grid_view ? "grid" : "list");
                    continue;
                }
                int lbtn = (buttons & 1) != 0;
                int rbtn = (buttons & 2) != 0;
                int lp = lbtn && !(g_prev_buttons & 1);
                int rp = rbtn && !(g_prev_buttons & 2);
                if (g_drag_state) {
                    g_prev_buttons = buttons;
                    if (lbtn) drag_update_xy(x, y);
                    else drag_release();
                    continue;
                }
                g_prev_buttons = buttons;
                if (!lp && !rp) continue;

                if (g_prompt_open) {
                    if (!lp) continue;
                    int dx, dy, dw, dh;
                    dialog_geom(430, 150, &dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 116, dy + dh - 42, 98, 28)) prompt_commit();
                    else if (hdesk_hit(x, y, dx + dw - 220, dy + dh - 42, 92, 28)) {
                        g_prompt_open = 0; g_need_draw = 1;
                    }
                    continue;
                }
                if (g_confirm_del) {
                    if (!lp) continue;
                    int dx, dy, dw, dh;
                    dialog_geom(430, 156, &dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 118, dy + dh - 42, 100, 28)) {
                        int mode = g_confirm_mode, row = g_confirm_row;
                        g_confirm_del = 0;
                        if (mode == 1) do_delete_marked(); else do_delete_row(row);
                    } else if (hdesk_hit(x, y, dx + dw - 228, dy + dh - 42, 100, 28)) {
                        g_confirm_del = 0; note_msg("DELETE CANCELLED"); g_need_draw = 1;
                    }
                    continue;
                }
                if (g_view_open) {
                    if (!lp) continue;
                    int dx, dy, dw, dh;
                    dialog_geom(g_win_w - 20, g_win_h - 34, &dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 112, dy + dh - 40, 96, 28)) {
                        g_view_open = 0; g_need_draw = 1;
                    }
                    continue;
                }
                if (g_props_open) {
                    if (!lp) continue;
                    int dw, dh, dx, dy;
                    props_geom(&dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 240, dy + dh - 44, 100, 28)) {
                        prop_apply();
                    } else if (hdesk_hit(x, y, dx + dw - 124, dy + dh - 44, 100, 28)) {
                        g_props_open = 0; g_need_draw = 1;
                    } else {
                        int ly = dy + 44 + 6 * 23 + 26 + 22;
                        int gy = y - ly;
                        int gr = gy >= 0 ? gy / 24 : -1;
                        if (gr >= 0 && gr < 3 && gy % 24 < 21) {
                            int gx = x - (dx + 118);
                            int gc = gx >= 0 ? gx / 54 : -1;
                            int off = gx >= 0 ? gx % 54 : 99;
                            if (gc >= 0 && gc < 3 && off < 21) {
                                static const int bits[3][3] = {
                                    {0400, 0200, 0100}, {0040, 0020, 0010},
                                    {0004, 0002, 0001}
                                };
                                g_prop_perm ^= bits[gr][gc];
                                printf("[FILES-GUI] perm toggle %s %03o\n",
                                       g_prop_name, g_prop_perm);
                                g_need_draw = 1;
                            }
                        }
                    }
                    continue;
                }

                if (g_ctx_open) {
                    int mx = g_ctx_x, my = g_ctx_y;
                    int mw = CTX_W;
                    if (mw > g_win_w - 8) mw = g_win_w - 8;
                    int mh = g_ctx_n * CTX_ITEM_H + 8;
                    if (lp && x >= mx && x < mx + mw && y >= my && y < my + mh) {
                        int item = (y - my - 4) / CTX_ITEM_H;
                        printf("[FILES-GUI] ctx click x=%d y=%d my=%d item=%d id=%d\n",
                               x, y, my, item,
                               (item >= 0 && item < g_ctx_n) ? g_ctx_ids[item] : -1);
                        if (item >= 0 && item < g_ctx_n) ctx_action(g_ctx_ids[item]);
                        else { g_ctx_open = 0; g_need_draw = 1; }
                        continue;
                    }
                    g_ctx_open = 0;
                    g_need_draw = 1;
                    if (!rp) continue;
                }

                if (rp) {
                    if (g_filter_focus) g_filter_focus = 0;
                    if (g_grid_view) {
                        int cols, rows, top;
                        grid_geom(&cols, &rows, &top);
                        int idx = grid_item_at(x, y);
                        if (idx >= 0) {
                            ctx_build(idx);
                            g_ctx_x = x; g_ctx_y = y; g_ctx_open = 1;
                            printf("[FILES-GUI] ctx open row=%d name=%s items=%d at=%d,%d\n",
                                   idx, g_names[idx], g_ctx_n, x, y);
                            g_need_draw = 1;
                        } else if (x >= content_x0() && x < g_win_w - 12 &&
                                   y >= top && y < g_win_h - 24) {
                            ctx_build(-1);
                            g_ctx_x = x; g_ctx_y = y; g_ctx_open = 1;
                            printf("[FILES-GUI] ctx open blank items=%d at=%d,%d\n",
                                   g_ctx_n, x, y);
                            g_need_draw = 1;
                        }
                    } else if (x >= content_x0() && x < g_win_w - 12 &&
                               y >= g_row_y0 && y < files_list_bottom()) {
                        int vi = (y - g_row_y0) / ROW_H;
                        int row = g_scroll + vi;
                        if (row >= 0 && row < g_count && vi < list_visible_rows()) {
                            ctx_build(row);
                            g_ctx_x = x; g_ctx_y = y; g_ctx_open = 1;
                            printf("[FILES-GUI] ctx open row=%d name=%s items=%d at=%d,%d\n",
                                   row, g_names[row], g_ctx_n, x, y);
                            g_need_draw = 1;
                        } else {
                            ctx_build(-1);
                            g_ctx_x = x; g_ctx_y = y; g_ctx_open = 1;
                            printf("[FILES-GUI] ctx open blank items=%d at=%d,%d\n",
                                   g_ctx_n, x, y);
                            g_need_draw = 1;
                        }
                    }
                    continue;
                }

                /* 左键：标签条 → 快捷条/搜索 → 过滤框 → 工具栏 → 目录树 → 列表/网格。 */
                if (y >= g_tab_y && y < g_tab_y + g_tab_h) {
                    int close_x = 0;
                    int ti = tab_hit_test(x, y, &close_x);
                    if (ti == -2) {
                        tab_new();
                    } else if (ti >= 0) {
                        if (close_x) {
                            if (ti != g_tab_cur) { tabs_store(); tabs_restore(ti); }
                            tab_close();
                        } else if (ti != g_tab_cur) {
                            tabs_store();
                            tabs_restore(ti);
                        } else {
                            printf("[FILES-GUI] tab click current idx=%d\n", ti + 1);
                        }
                    }
                    g_need_draw = 1;
                    continue;
                }
                if (y >= g_quick_y && y < g_quick_y + g_quick_h) {
                    if (hdesk_hit(x, y, g_search_x, g_search_y, g_search_w, g_search_h)) {
                        g_prompt_open = 1; g_prompt_kind = PR_SEARCH; g_prompt_row = -1;
                        copy_str(g_prompt_title, sizeof(g_prompt_title), "SEARCH (RECURSIVE)");
                        copy_str(g_prompt_buf, sizeof(g_prompt_buf), g_filter);
                        g_prompt_len = (int)strlen(g_prompt_buf);
                        printf("[FILES-GUI] prompt search dir=%s\n", g_path);
                        g_need_draw = 1;
                        continue;
                    }
                    int qh = quick_hit_test(x, y);
                    if (qh >= 0 && qh < g_quick_n) {
                        printf("[FILES-GUI] quick click idx=%d path=%s\n", qh, g_quick[qh]);
                        navigate_to(g_quick[qh]);
                    } else if (qh == QUICK_MAX) {
                        quick_toggle_here();
                        g_need_draw = 1;
                    }
                    continue;
                }
                int fx, fy, fw, fh;
                filter_rect(&fx, &fy, &fw, &fh);
                if (hdesk_hit(x, y, fx, fy, fw, fh)) {
                    g_filter_focus = 1;
                    g_ctx_open = 0;
                    printf("[FILES-GUI] filter focus\n");
                    g_need_draw = 1;
                    continue;
                }
                if (g_filter_focus) {
                    g_filter_focus = 0;
                    g_need_draw = 1;
                }

                int handled = 0;
                if (hdesk_hit(x, y, g_refresh_x, g_refresh_y, g_refresh_w, g_refresh_h)) {
                    load_dir(g_path); handled = 1;
                    printf("[FILES-GUI] refresh dir=%s count=%d\n", g_path, g_count);
                } else {
                    for (int i = 0; i < 3; i++) {
                        if (hdesk_hit(x, y, g_nav_x[i], g_nav_y, g_nav_w, g_nav_h)) {
                            navigate_to(g_nav[i].path);
                            handled = 1;
                            break;
                        }
                    }
                }
                if (!handled && hdesk_hit(x, y, g_view_x, g_ctrl_y, g_ctrl_view_w, g_ctrl_h)) {
                    toggle_grid_view(); handled = 1;
                } else if (!handled && hdesk_hit(x, y, g_sort_x, g_ctrl_y, g_ctrl_sort_w, g_ctrl_h)) {
                    cycle_sort(); handled = 1;
                } else if (!handled && hdesk_hit(x, y, g_dir_x, g_ctrl_y, g_ctrl_dir_w, g_ctrl_h)) {
                    toggle_sort_dir(); handled = 1;
                } else if (!handled && hdesk_hit(x, y, g_all_x, g_ctrl_y, g_ctrl_all_w, g_ctrl_h)) {
                    toggle_mark_all(); handled = 1;
                }
                if (handled) { g_need_draw = 1; continue; }

                int tr = tree_row_at(x, y);
                if (tr >= 0) {
                    int ind = 5 + (int)g_tree_depth[tr] * 10;
                    if (x >= g_tree_x + ind - 2 && x < g_tree_x + ind + 13) {
                        if (g_tree_exp[tr]) {
                            tree_collapse_node(tr);
                            int vis = g_tree_h / TREE_ROW_H; if (vis < 1) vis = 1;
                            if (g_tree_scroll > g_tree_n - vis) g_tree_scroll = g_tree_n - vis;
                            if (g_tree_scroll < 0) g_tree_scroll = 0;
                        } else {
                            tree_expand_node(tr);
                            int end = tr + 1, vis = g_tree_h / TREE_ROW_H;
                            while (end < g_tree_n && g_tree_depth[end] > g_tree_depth[tr]) end++;
                            if (vis < 1) vis = 1;
                            if (end - 1 >= g_tree_scroll + vis) g_tree_scroll = end - vis;
                            if (g_tree_scroll > tr) g_tree_scroll = tr;
                            if (g_tree_scroll < 0) g_tree_scroll = 0;
                        }
                        printf("[FILES-GUI] tree toggle row=%d path=%s exp=%d\n",
                               tr, g_tree_path[tr], (int)g_tree_exp[tr]);
                    } else {
                        printf("[FILES-GUI] tree click row=%d path=%s\n", tr, g_tree_path[tr]);
                        navigate_to(g_tree_path[tr]);
                    }
                    g_need_draw = 1;
                    continue;
                }

                if (g_grid_view) {
                    int idx = grid_item_at(x, y);
                    if (idx >= 0) {
                        int cx, cy;
                        grid_cell_rect(idx, &cx, &cy);
                        if (x >= cx + 4 && x < cx + 24 && y >= cy + 4 && y < cy + 24) {
                            toggle_mark(idx);
                        } else {
                            drag_begin_pending(idx, x, y);
                        }
                        g_need_draw = 1;
                    } else if (x >= content_x0() && x < g_win_w - 12 &&
                               y >= g_grid_top && y < g_win_h - 24) {
                        g_need_draw = 1;
                    }
                } else {
                    int row = list_row_at(x, y);
                    if (row >= 0) {
                        int x0 = content_x0();
                        int vi = row - g_scroll;
                        int ry = g_row_y0 + vi * ROW_H;
                        if (x >= x0 + 2 && x < x0 + 24 && y >= ry + 2 && y < ry + 22) {
                            toggle_mark(row);
                        } else {
                            drag_begin_pending(row, x, y);
                        }
                        g_need_draw = 1;
                    } else if (x >= content_x0() && x < g_win_w - 12 &&
                               y >= g_row_y0 && y < files_list_bottom()) {
                        g_need_draw = 1;
                    }
                }
            }
        }
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        if (g_thumb_pending && !g_prog_active && !g_need_draw && !g_view_open &&
            !g_prompt_open && !g_confirm_del && !g_props_open && !g_drag_state) {
            g_thumb_pending = 0;
            thumb_get(g_thumb_pending_path);
            g_need_draw = 1;
        }
        g_ticks++;
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[FILES-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
