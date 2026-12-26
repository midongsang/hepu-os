/* ============================================================================
 * HepuOS libhepuui — 无依赖像素绘制原语（compositor 与 GUI 应用共用）
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

static const uint8_t g_font[96][7] = {
    [' ' - 32] = {0,0,0,0,0,0,0},
    ['0' - 32] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    ['1' - 32] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    ['2' - 32] = {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
    ['3' - 32] = {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    ['4' - 32] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    ['5' - 32] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    ['6' - 32] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    ['7' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    ['8' - 32] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    ['9' - 32] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    ['A' - 32] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['B' - 32] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    ['C' - 32] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    ['D' - 32] = {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    ['E' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    ['F' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    ['G' - 32] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    ['H' - 32] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['I' - 32] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['J' - 32] = {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    ['K' - 32] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    ['L' - 32] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    ['M' - 32] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    ['N' - 32] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    ['O' - 32] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['P' - 32] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    ['Q' - 32] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    ['R' - 32] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    ['S' - 32] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    ['T' - 32] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    ['U' - 32] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['V' - 32] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    ['W' - 32] = {0x11,0x11,0x11,0x15,0x15,0x15,0x0A},
    ['X' - 32] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    ['Y' - 32] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    ['Z' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
    ['-' - 32] = {0,0,0,0x1F,0,0,0},
    ['!' - 32] = {0x04,0x04,0x04,0x04,0x04,0,0x04},
    ['%' - 32] = {0x18,0x19,0x02,0x04,0x08,0x13,0x03},
    ['(' - 32] = {0x02,0x04,0x08,0x08,0x08,0x04,0x02},
    [')' - 32] = {0x08,0x04,0x02,0x02,0x02,0x04,0x08},
    ['*' - 32] = {0,0x15,0x0E,0x1F,0x0E,0x15,0},
    ['+' - 32] = {0,0x04,0x04,0x1F,0x04,0x04,0},
    ['.' - 32] = {0,0,0,0,0,0x06,0x06},
    ['/' - 32] = {0x01,0x02,0x02,0x04,0x08,0x08,0x10},
    [':' - 32] = {0,0x06,0x06,0,0x06,0x06,0},
    ['<' - 32] = {0x02,0x04,0x08,0x10,0x08,0x04,0x02},
    ['=' - 32] = {0,0,0x1F,0,0x1F,0,0},
    ['>' - 32] = {0x08,0x04,0x02,0x01,0x02,0x04,0x08},
    ['?' - 32] = {0x0E,0x11,0x01,0x02,0x04,0,0x04},
    ['_' - 32] = {0,0,0,0,0,0,0x1F},
    ['[' - 32] = {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
    [']' - 32] = {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E},
};

void hui_fill_rect(hui_surf_t *s, int x, int y, int w, int h, uint32_t color)
{
    if (!s || !s->px || w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x >= s->w || y >= s->h) return;
    if (w > s->w - x) w = s->w - x;
    if (h > s->h - y) h = s->h - y;
    for (int yy = y; yy < y + h; yy++) {
        uint32_t *row = s->px + (uint32_t)yy * (uint32_t)s->stride;
        for (int xx = x; xx < x + w; xx++) row[xx] = color;
    }
}

void hui_draw_frame(hui_surf_t *s, int x, int y, int w, int h, int t, uint32_t color)
{
    if (t <= 0) return;
    hui_fill_rect(s, x, y, w, t, color);
    hui_fill_rect(s, x, y + h - t, w, t, color);
    hui_fill_rect(s, x, y, t, h, color);
    hui_fill_rect(s, x + w - t, y, t, h, color);
}

static void draw_char(hui_surf_t *s, int x, int y, char c, int scale, uint32_t color)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c < 32 || c > 126) return;
    const uint8_t *g = g_font[(int)c - 32];
    for (int row = 0; row < 7; row++) {
        for (int col = 0; col < 5; col++) {
            if (g[row] & (1u << (4 - col)))
                hui_fill_rect(s, x + col * scale, y + row * scale, scale, scale, color);
        }
    }
}

static void hui_draw_text_bitmap(hui_surf_t *s, int x, int y, const char *text,
                                 int scale, uint32_t color)
{
    if (!s || !text || scale <= 0) return;
    int cx = x;
    for (int n = 0; *text && n < 180; n++, text++) {
        if (*text == ' ') { cx += 6 * scale; continue; }
        if (*text == '\n') { cx = x; y += 9 * scale; continue; }
        draw_char(s, cx, y, *text, scale, color);
        cx += 6 * scale;
    }
}

/* ============================================================================
 * S2b-3: hpdesk 同源 TrueType 字体迁移（ring3 用户态，无内核调用）
 *
 * 从 /fonts/DejaVuSans-Subset.ttf 读取与 hpdesk 相同的 ASCII 字体，复用
 * hpdesk/kernel ttf64 的 head/hhea/maxp/cmap/glyf/loca/hmtx 解析与 2x2
 * 超采样扫描线光栅化算法；仅保留 ring3 UI 需要的 ASCII 子集和 fxsave 已启用
 * 的浮点路径。字体文件缺失时所有接口回落到旧 5x7 点阵，不影响桌面启动。
 * ========================================================================== */
#define HUI_FONT_PATH "/fonts/DejaVuSans-Subset.ttf"
#define HUI_TT_BUF_SIZE (64 * 1024)
#define HUI_TT_BM_W 128
#define HUI_TT_BM_H 128

#define HUI_TT_HEAD 0x68656164u
#define HUI_TT_HHEA 0x68686561u
#define HUI_TT_MAXP 0x6D617870u
#define HUI_TT_CMAP 0x636D6170u
#define HUI_TT_GLYF 0x676C7966u
#define HUI_TT_LOCA 0x6C6F6361u
#define HUI_TT_HMTX 0x686D7478u

typedef struct {
    uint32_t tag;
    uint32_t offset;
    uint32_t length;
} hui_tt_table_t;

typedef struct {
    const uint8_t *data;
    uint32_t data_size;
    hui_tt_table_t tables[32];
    int num_tables;
    uint16_t units_per_em;
    int16_t index_to_loc_format;
    int16_t ascent, descent, line_gap;
    uint16_t num_hmtx, num_glyphs;
    const uint8_t *head, *hhea, *maxp, *cmap, *glyf, *loca, *hmtx;
    int loaded;
} hui_tt_font_t;

static uint8_t g_hui_tt_buf[HUI_TT_BUF_SIZE];
static uint8_t g_hui_alt_buf[HUI_TT_BUF_SIZE];
static hui_tt_font_t g_hui_tt;
static int g_hui_font_tried;
static uint8_t g_hui_glyph_bm[HUI_TT_BM_W * HUI_TT_BM_H];

static uint16_t hui_tt_u16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t hui_tt_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static int16_t hui_tt_s16(const uint8_t *p) { return (int16_t)hui_tt_u16(p); }

static const hui_tt_table_t *hui_tt_find_table(hui_tt_font_t *f, uint32_t tag)
{
    for (int i = 0; i < f->num_tables; i++)
        if (f->tables[i].tag == tag) return &f->tables[i];
    return 0;
}

static uint16_t hui_tt_char_to_glyph(hui_tt_font_t *f, uint32_t ch)
{
    if (!f->cmap) return 0;
    const uint8_t *cmap = f->cmap;
    uint16_t n = hui_tt_u16(cmap + 2);
    for (int i = 0; i < n; i++) {
        const uint8_t *sub = cmap + 4 + i * 8;
        uint16_t platform = hui_tt_u16(sub);
        uint16_t encoding = hui_tt_u16(sub + 2);
        uint32_t offset = hui_tt_u32(sub + 4);
        const uint8_t *table = cmap + offset;
        uint16_t format = hui_tt_u16(table);
        if (platform != 0 && platform != 3) continue;
        if (platform == 3 && encoding != 1 && encoding != 10) continue;
        if (format == 4) {
            uint16_t seg_count = hui_tt_u16(table + 6) / 2;
            const uint8_t *end_codes = table + 14;
            const uint8_t *start_codes = end_codes + seg_count * 2 + 2;
            const uint8_t *id_deltas = start_codes + seg_count * 2;
            const uint8_t *id_range_offsets = id_deltas + seg_count * 2;
            for (int s = 0; s < seg_count; s++) {
                uint16_t end = hui_tt_u16(end_codes + s * 2);
                uint16_t start = hui_tt_u16(start_codes + s * 2);
                if (ch < start || ch > end) continue;
                uint16_t delta = hui_tt_u16(id_deltas + s * 2);
                uint16_t range_off = hui_tt_u16(id_range_offsets + s * 2);
                if (range_off == 0) return (uint16_t)((ch + delta) & 0xFFFF);
                const uint8_t *gp = id_range_offsets + s * 2 + range_off +
                                    (ch - start) * 2;
                uint16_t g = hui_tt_u16(gp);
                return g ? (uint16_t)((g + delta) & 0xFFFF) : 0;
            }
            return 0;
        }
        if (format == 0 && ch < 256) return table[6 + ch];
    }
    return 0;
}

static uint32_t hui_tt_glyph_offset(hui_tt_font_t *f, uint16_t glyph)
{
    if (!f->loca || !f->glyf || glyph >= f->num_glyphs) return 0;
    if (f->index_to_loc_format == 0)
        return (uint32_t)hui_tt_u16(f->loca + glyph * 2) * 2u;
    return hui_tt_u32(f->loca + glyph * 4);
}

static uint16_t hui_tt_glyph_width(hui_tt_font_t *f, uint16_t glyph)
{
    if (!f->hmtx || f->num_hmtx == 0) return (uint16_t)(f->units_per_em / 2);
    if (glyph < f->num_hmtx) return hui_tt_u16(f->hmtx + glyph * 4);
    return hui_tt_u16(f->hmtx + (f->num_hmtx - 1) * 4);
}

static int hui_tt_render_glyph(hui_tt_font_t *f, const uint8_t *gd, int px,
                               uint8_t *bm, int *out_w, int *out_h,
                               int *out_x, int *out_y)
{
    int16_t nc = hui_tt_s16(gd);
    if (nc <= 0 || nc > 64) return -1;
    int16_t x_min = hui_tt_s16(gd + 2);
    int16_t y_min = hui_tt_s16(gd + 4);
    int16_t x_max = hui_tt_s16(gd + 6);
    int16_t y_max = hui_tt_s16(gd + 8);
    (void)y_min;
    if (f->units_per_em == 0) return -1;
    float scale = (float)px / (float)f->units_per_em;
    int gw = (int)((x_max - x_min) * scale) + 1;
    int gh = (int)((y_max - y_min) * scale) + 1;
    if (gw <= 0 || gh <= 0 || gw > HUI_TT_BM_W || gh > HUI_TT_BM_H) return -1;
    *out_w = gw; *out_h = gh;
    *out_x = (int)(x_min * scale);
    *out_y = (int)(y_max * scale);
    for (int i = 0; i < gw * gh; i++) bm[i] = 0;

    const uint8_t *end_pts = gd + 10;
    int total_points = hui_tt_u16(end_pts + (nc - 1) * 2) + 1;
    if (total_points <= 0 || total_points > 512) return -1;
    uint16_t ilen = hui_tt_u16(end_pts + nc * 2);
    if (ilen > 2048) return -1;
    const uint8_t *fp = end_pts + nc * 2 + 2 + ilen;

    static uint8_t flags[512];
    static int16_t xs[512], ys[512];
    int pos = 0;
    for (int i = 0; i < total_points; i++) {
        if (pos > 4096) return -1;
        flags[i] = fp[pos++];
        if (flags[i] & 0x08) {
            if (pos > 4096) return -1;
            int rep = fp[pos++];
            if (rep > total_points) rep = total_points;
            for (int j = 1; j <= rep && i + j < total_points; j++)
                flags[i + j] = flags[i];
            i += rep;
        }
    }
    int xp = 0;
    const uint8_t *xptr = fp + pos;
    for (int i = 0; i < total_points; i++) {
        if (flags[i] & 0x02) {
            if (xp > 8192) return -1;
            uint8_t v = xptr[xp++];
            xs[i] = (int16_t)((i > 0 ? xs[i - 1] : 0) +
                              ((flags[i] & 0x10) ? v : -v));
        } else if (!(flags[i] & 0x10)) {
            if (xp > 8192) return -1;
            int16_t d = hui_tt_s16(xptr + xp); xp += 2;
            xs[i] = (int16_t)((i > 0 ? xs[i - 1] : 0) + d);
        } else {
            xs[i] = i > 0 ? xs[i - 1] : 0;
        }
    }
    int yp = 0;
    const uint8_t *yptr = xptr + xp;
    for (int i = 0; i < total_points; i++) {
        if (flags[i] & 0x04) {
            if (yp > 8192) return -1;
            uint8_t v = yptr[yp++];
            ys[i] = (int16_t)((i > 0 ? ys[i - 1] : 0) +
                              ((flags[i] & 0x20) ? v : -v));
        } else if (!(flags[i] & 0x20)) {
            if (yp > 8192) return -1;
            int16_t d = hui_tt_s16(yptr + yp); yp += 2;
            ys[i] = (int16_t)((i > 0 ? ys[i - 1] : 0) + d);
        } else {
            ys[i] = i > 0 ? ys[i - 1] : 0;
        }
    }

    static const float sub[4][2] = {
        {0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}
    };
    for (int py = 0; py < gh; py++) {
        for (int pxi = 0; pxi < gw; pxi++) {
            int cov = 0;
            for (int k = 0; k < 4; k++) {
                float fy = (float)y_max - ((float)py + sub[k][1]) / scale;
                float fx = (float)x_min + ((float)pxi + sub[k][0]) / scale;
                int inside = 0, cs = 0;
                for (int c = 0; c < nc; c++) {
                    int ce = hui_tt_u16(end_pts + c * 2);
                    if (ce >= total_points) ce = total_points - 1;
                    for (int i = cs; i <= ce; i++) {
                        int j = (i == ce) ? cs : i + 1;
                        float yi = (float)ys[i], yj = (float)ys[j];
                        float xi = (float)xs[i], xj = (float)xs[j];
                        float dy = yj - yi;
                        if (((yi > fy) != (yj > fy)) &&
                            (dy > 0.001f || dy < -0.001f) &&
                            (fx < (xj - xi) * (fy - yi) / dy + xi))
                            inside = !inside;
                    }
                    cs = ce + 1;
                }
                if (inside) cov++;
            }
            bm[py * gw + pxi] = (uint8_t)(cov * 255 / 4);
        }
    }
    return 0;
}

static int hui_tt_parse(const uint8_t *data, uint32_t size)
{
    if (!data || size < 12) return -1;
    uint32_t sfnt = hui_tt_u32(data);
    if (sfnt != 0x00010000u && sfnt != 0x74727565u) return -1;
    hui_tt_font_t f;
    uint8_t *zero = (uint8_t *)&f;
    for (unsigned i = 0; i < sizeof(f); i++) zero[i] = 0;
    f.data = data; f.data_size = size;
    uint16_t nt = hui_tt_u16(data + 4);
    if (nt > 32) nt = 32;
    f.num_tables = nt;
    const uint8_t *dir = data + 12;
    for (int i = 0; i < nt; i++) {
        f.tables[i].tag = hui_tt_u32(dir + i * 16);
        f.tables[i].offset = hui_tt_u32(dir + i * 16 + 8);
        f.tables[i].length = hui_tt_u32(dir + i * 16 + 12);
    }
    #define HUI_GETTAB(tag, field) do {         const hui_tt_table_t *t = hui_tt_find_table(&f, tag);         f.field = t ? data + t->offset : 0;     } while (0)
    HUI_GETTAB(HUI_TT_HEAD, head);
    HUI_GETTAB(HUI_TT_HHEA, hhea);
    HUI_GETTAB(HUI_TT_MAXP, maxp);
    HUI_GETTAB(HUI_TT_CMAP, cmap);
    HUI_GETTAB(HUI_TT_GLYF, glyf);
    HUI_GETTAB(HUI_TT_LOCA, loca);
    HUI_GETTAB(HUI_TT_HMTX, hmtx);
    #undef HUI_GETTAB
    if (!f.head || !f.hhea || !f.maxp || !f.cmap || !f.glyf || !f.loca || !f.hmtx)
        return -1;
    f.units_per_em = hui_tt_u16(f.head + 18);
    if (f.units_per_em == 0) return -1;
    f.index_to_loc_format = hui_tt_s16(f.head + 50);
    f.ascent = hui_tt_s16(f.hhea + 4);
    f.descent = hui_tt_s16(f.hhea + 6);
    f.line_gap = hui_tt_s16(f.hhea + 8);
    f.num_hmtx = hui_tt_u16(f.hhea + 34);
    f.num_glyphs = hui_tt_u16(f.maxp + 4);
    f.loaded = 1;
    g_hui_tt = f;
    return 0;
}

int hui_font_init(void)
{
    if (g_hui_font_tried) return g_hui_tt.loaded ? 0 : -1;
    g_hui_font_tried = 1;
    int fd = open(HUI_FONT_PATH, 0);
    if (fd < 0) {
        printf("[HEPUUI] font missing %s, fallback 5x7\n", HUI_FONT_PATH);
        return -1;
    }
    int total = 0;
    for (;;) {
        if (total >= HUI_TT_BUF_SIZE) break;
        int n = read(fd, g_hui_tt_buf + total, (size_t)(HUI_TT_BUF_SIZE - total));
        if (n <= 0) break;
        total += n;
    }
    close(fd);
    if (hui_tt_parse(g_hui_tt_buf, (uint32_t)total) != 0) {
        printf("[HEPUUI] font parse failed %s bytes=%d, fallback 5x7\n",
               HUI_FONT_PATH, total);
        return -1;
    }
    printf("[HEPUUI] font TTF %s glyphs=%u upm=%u\n",
           HUI_FONT_PATH, (unsigned)g_hui_tt.num_glyphs,
           (unsigned)g_hui_tt.units_per_em);
    return 0;
}

int hui_font_init_path(const char *path)
{
    if (!path || !path[0]) return -1;
    int fd = open(path, 0);
    if (fd < 0) {
        printf("[HEPUUI] font missing %s, keep previous\n", path);
        return -1;
    }
    int total = 0;
    for (;;) {
        if (total >= HUI_TT_BUF_SIZE) break;
        int n = read(fd, g_hui_alt_buf + total, (size_t)(HUI_TT_BUF_SIZE - total));
        if (n <= 0) break;
        total += n;
    }
    close(fd);
    if (hui_tt_parse(g_hui_alt_buf, (uint32_t)total) != 0) {
        printf("[HEPUUI] font parse failed %s bytes=%d, keep previous\n", path, total);
        return -1;
    }
    printf("[HEPUUI] font TTF %s glyphs=%u upm=%u\n", path,
           (unsigned)g_hui_tt.num_glyphs, (unsigned)g_hui_tt.units_per_em);
    return 0;
}

int hui_font_ready(void) { return g_hui_tt.loaded; }

static int hui_tt_metrics(int px, int *asc, int *desc, int *gap)
{
    if (!g_hui_tt.loaded || g_hui_tt.units_per_em == 0) {
        if (asc) *asc = px;
        if (desc) *desc = 0;
        if (gap) *gap = 0;
        return 0;
    }
    float s = (float)px / (float)g_hui_tt.units_per_em;
    if (asc) *asc = (int)((float)g_hui_tt.ascent * s);
    if (desc) *desc = (int)(-(float)g_hui_tt.descent * s);
    if (gap) *gap = (int)((float)g_hui_tt.line_gap * s);
    return g_hui_tt.units_per_em;
}

static int hui_tt_char_advance(uint32_t ch, int px, int with_edge)
{
    if (!g_hui_tt.loaded) return px * 6 / 10 + 1;
    if (ch == ' ' || ch < 32 || ch > 126) return px / 2;
    uint16_t g = hui_tt_char_to_glyph(&g_hui_tt, ch);
    if (g == 0) return px / 2;
    uint16_t aw = hui_tt_glyph_width(&g_hui_tt, g);
    int adv = ((int)aw * px + (int)g_hui_tt.units_per_em / 2) /
              (int)g_hui_tt.units_per_em;
    if (adv < 2) adv = 2;
    if (with_edge) {
        uint32_t off = hui_tt_glyph_offset(&g_hui_tt, g);
        if (off) {
            const uint8_t *gd = g_hui_tt.glyf + off;
            int16_t nc = hui_tt_s16(gd);
            if (nc > 0) {
                int16_t xmin = hui_tt_s16(gd + 2);
                int16_t xmax = hui_tt_s16(gd + 6);
                float sc = (float)px / (float)g_hui_tt.units_per_em;
                int bx = (int)((float)xmin * sc);
                int w = (int)((float)(xmax - xmin) * sc) + 1;
                int right = bx + w + 1;
                if (adv < right) adv = right;
            }
        }
    }
    return adv;
}

int hui_text_width(const char *text, int px)
{
    if (!text || px <= 0) return 0;
    if (!g_hui_tt.loaded) {
        int sc = (px + 3) / 7;
        if (sc < 1) sc = 1;
        int n = 0;
        while (text[n] && text[n] != '\n') n++;
        return n > 0 ? n * 6 * sc - sc : 0;
    }
    int w = 0;
    for (const char *p = text; *p && *p != '\n'; p++) {
        uint32_t cp = (unsigned char)*p;
        w += hui_tt_char_advance(cp, px, 1);  /* 与绘制一致：计入边缘 1px 安全宽，避免右对齐/居中溢出 */
    }
    return w;
}

static void hui_blend_px(hui_surf_t *s, int x, int y, uint32_t color, int a)
{
    if (!s || !s->px || x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    if (a <= 0) return;
    if (a > 255) a = 255;
    uint32_t *dst = &s->px[(uint32_t)y * (uint32_t)s->stride + (uint32_t)x];
    if (a >= 255) { *dst = color; return; }
    uint32_t bg = *dst;
    int fr = (color >> 16) & 0xFF, fg = (color >> 8) & 0xFF, fb = color & 0xFF;
    int br = (bg >> 16) & 0xFF, bgg = (bg >> 8) & 0xFF, bb = bg & 0xFF;
    int r = (fr * a + br * (255 - a)) / 255;
    int g = (fg * a + bgg * (255 - a)) / 255;
    int b = (fb * a + bb * (255 - a)) / 255;
    *dst = (uint32_t)((r << 16) | (g << 8) | b);
}

static int hui_tt_draw_glyph(hui_surf_t *s, int x, int y, uint32_t cp, int px,
                             uint32_t color)
{
    uint16_t g = hui_tt_char_to_glyph(&g_hui_tt, cp);
    if (g == 0) return 0;
    uint32_t off = hui_tt_glyph_offset(&g_hui_tt, g);
    if (off == 0) return 0;
    const uint8_t *gd = g_hui_tt.glyf + off;
    if (hui_tt_s16(gd) <= 0) return 0;
    int w = 0, h = 0, bx = 0, by = 0;
    if (hui_tt_render_glyph(&g_hui_tt, gd, px, g_hui_glyph_bm,
                            &w, &h, &bx, &by) != 0) return 0;
    int asc = 0, desc = 0, gap = 0;
    hui_tt_metrics(px, &asc, &desc, &gap);
    (void)desc; (void)gap;
    int baseline = y + asc;
    for (int row = 0; row < h; row++) {
        for (int col = 0; col < w; col++) {
            uint8_t a = g_hui_glyph_bm[row * w + col];
            if (a <= 64) a = (uint8_t)(a * 3 / 4);
            else if (a >= 192) a = 255;
            else a = (uint8_t)(128 + (a - 64) * 127 / 128);
            if (a) hui_blend_px(s, x + bx + col, baseline - by + row, color, a);
        }
    }
    return 1;
}

void hui_draw_text_px(hui_surf_t *s, int x, int y, const char *text, int px, uint32_t color)
{
    if (!s || !text || px <= 0) return;
    if (!g_hui_tt.loaded) {
        int sc = (px + 3) / 7;
        if (sc < 1) sc = 1;
        hui_draw_text_bitmap(s, x, y, text, sc, color);
        return;
    }
    int cx = x, line_h = px + 2;
    for (const char *p = text; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n') { cx = x; y += line_h; continue; }
        if (c == ' ') { cx += px / 2; continue; }
        if (c < 32 || c > 126) continue;
        hui_tt_draw_glyph(s, cx, y, c, px, color);
        cx += hui_tt_char_advance(c, px, 1);
    }
}

void hui_draw_text_center_px(hui_surf_t *s, int x, int y, int w, const char *text,
                             int px, uint32_t color)
{
    if (!s || !text || px <= 0) return;
    int tw = hui_text_width(text, px);
    int cx = x + (w - tw) / 2;
    if (cx < x) cx = x;
    hui_draw_text_px(s, cx, y, text, px, color);
}

void hui_draw_text_mono_px(hui_surf_t *s, int x, int y, const char *text,
                           int px, int cell, uint32_t color)
{
    if (!s || !text || px <= 0 || cell <= 0) return;
    if (!g_hui_tt.loaded) {
        int sc = (px + 3) / 7;
        if (sc < 1) sc = 1;
        hui_draw_text_bitmap(s, x, y, text, sc, color);
        return;
    }
    int cx = x, line_h = px + 4;
    for (const char *p = text; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n') { cx = x; y += line_h; continue; }
        if (c == ' ') { cx += cell; continue; }
        if (c < 32 || c > 126) continue;
        hui_tt_draw_glyph(s, cx, y, c, px, color);
        cx += cell;
    }
}

static int hui_scale_to_px(int scale)
{
    static const int map[6] = {0, 12, 16, 24, 32, 48};
    if (scale <= 0) return 0;
    if (scale <= 5) return map[scale];
    return scale * 10;
}

void hui_draw_text(hui_surf_t *s, int x, int y, const char *text, int scale, uint32_t color)
{
    if (!s || !text || scale <= 0) return;
    if (g_hui_tt.loaded) {
        hui_draw_text_px(s, x, y, text, hui_scale_to_px(scale), color);
        return;
    }
    hui_draw_text_bitmap(s, x, y, text, scale, color);
}

void hui_draw_text_center(hui_surf_t *s, int x, int y, int w, const char *text,
                          int scale, uint32_t color)
{
    if (!text || !s || scale <= 0) return;
    if (g_hui_tt.loaded) {
        hui_draw_text_center_px(s, x, y, w, text, hui_scale_to_px(scale), color);
        return;
    }
    int n = 0;
    while (text[n] && n < 180) n++;
    int tw = n * 6 * scale - scale;
    int cx = x + (w - tw) / 2;
    if (cx < x) cx = x;
    hui_draw_text_bitmap(s, cx, y, text, scale, color);
}

/* ============================================================================
 * S2b-3: hpdesk 同源图标位图渲染（hs_icon_bmp / hs_icon_bmp64 算法移植）
 * 32x32 1-bit 图标等比例或缩放绘制，颜色由调用方传入，适配浅/深主题。
 * ========================================================================== */
void hui_icon_bmp(hui_surf_t *s, int x, int y, int size, uint32_t color,
                  const uint32_t *bits)
{
    if (!s || !bits || size <= 0) return;
    if (size < 32) {
        for (int ty = 0; ty < size; ty++) {
            int sy0 = ty * 32 / size, sy1 = (ty + 1) * 32 / size;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            for (int tx = 0; tx < size; tx++) {
                int sx0 = tx * 32 / size, sx1 = (tx + 1) * 32 / size;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                int ink = 0, tot = 0;
                for (int py = sy0; py < sy1; py++)
                    for (int pxi = sx0; pxi < sx1; pxi++) {
                        tot++;
                        if ((bits[py] >> (31 - pxi)) & 1u) ink++;
                    }
                int a = tot > 0 ? ink * 255 / tot : 0;
                if (a > 0) hui_blend_px(s, x + tx, y + ty, color, a);
            }
        }
        return;
    }
    for (int ty = 0; ty < size; ty++) {
        long u = (long)(2 * ty + 1) * 32 * 256 / (2 * size) - 128;
        int y0, fy;
        if (u <= 0) { y0 = 0; fy = 0; }
        else if (u >= 31 * 256) { y0 = 31; fy = 0; }
        else { y0 = (int)(u >> 8); fy = (int)(u & 255); }
        int y1 = y0 < 31 ? y0 + 1 : 31;
        for (int tx = 0; tx < size; tx++) {
            long v = (long)(2 * tx + 1) * 32 * 256 / (2 * size) - 128;
            int x0, fx;
            if (v <= 0) { x0 = 0; fx = 0; }
            else if (v >= 31 * 256) { x0 = 31; fx = 0; }
            else { x0 = (int)(v >> 8); fx = (int)(v & 255); }
            int x1 = x0 < 31 ? x0 + 1 : 31;
            int b00 = (int)((bits[y0] >> (31 - x0)) & 1u);
            int b10 = (int)((bits[y0] >> (31 - x1)) & 1u);
            int b01 = (int)((bits[y1] >> (31 - x0)) & 1u);
            int b11 = (int)((bits[y1] >> (31 - x1)) & 1u);
            int top = b00 * (256 - fx) + b10 * fx;
            int bot = b01 * (256 - fx) + b11 * fx;
            int a = (top * (256 - fy) + bot * fy) >> 8;
            if (a > 255) a = 255;
            if (a > 0) hui_blend_px(s, x + tx, y + ty, color, a);
        }
    }
}

static uint32_t hui_mix_color(uint32_t a, uint32_t b, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    int r = (ar * (100 - pct) + br * pct) / 100;
    int g = (ag * (100 - pct) + bg * pct) / 100;
    int bl = (ab * (100 - pct) + bb * pct) / 100;
    return (uint32_t)((r << 16) | (g << 8) | bl);
}

void hui_icon_bmp64(hui_surf_t *s, int x, int y, int size, uint32_t color,
                    uint32_t bg, const uint64_t *bits)
{
    if (!s || !bits || size <= 0) return;
    for (int ty = 0; ty < size; ty++) {
        int sy0 = ty * 64 / size, sy1 = (ty + 1) * 64 / size;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        int run = -1, run_level = 0;
        for (int tx = 0; tx <= size; tx++) {
            int level = 0;
            if (tx < size) {
                int sx0 = tx * 64 / size, sx1 = (tx + 1) * 64 / size;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                int ink = 0, tot = 0;
                for (int sy = sy0; sy < sy1; sy++)
                    for (int sx = sx0; sx < sx1; sx++) {
                        tot++;
                        if ((bits[sy] >> (63 - sx)) & 1u) ink++;
                    }
                if (ink * 4 >= tot * 3) level = 3;
                else if (ink * 2 >= tot) level = 2;
                else if (ink > 0) level = 1;
            }
            if (level != run_level || (level && run < 0)) {
                if (run >= 0) {
                    uint32_t c = (run_level >= 3) ? color
                               : (run_level == 2) ? hui_mix_color(bg, color, 62)
                               : hui_mix_color(bg, color, 30);
                    hui_fill_rect(s, x + run, y + ty, tx - run, 1, c);
                }
                run = level ? tx : -1;
                run_level = level;
            }
        }
    }
}
