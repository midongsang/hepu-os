/* ============================================================================
 * HepuOS S3c-2a — 高级配色后端（/data/k2_colors.conf + /data/k2_colors.auto）
 *
 * 桌面合成器、Settings 与所有内置应用共用本文件：
 *   - 8 组强调色预设（沿用 hpdesk 的 Lavender/Red/Orange/Yellow/Teal/Blue/
 *     Purple/Pink 色相族，按浅暖与深青底色的字对比度调校）
 *   - 9 组桌面背景色板（与 hpdesk g_color_presets 同值）
 *   - AUTO：壁纸 6x4 网格取最高饱和度像素，旋转主题强调色相；
 *     desk_shell 写 /data/k2_colors.auto，内置应用只读该解析结果
 *   - 强调色填充上的深/浅前景自动选择
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define COLOR_CFG_O_WRONLY 1
#define COLOR_CFG_O_CREAT  0x40

const uint32_t hui_accent_presets[HUI_ACCENT_PRESET_COUNT] = {
    0x007059C6u, /* Lavender */
    0x00BB443Cu, /* Red */
    0x00AD6118u, /* Orange */
    0x008A7100u, /* Yellow */
    0x00207F7Fu, /* Teal */
    0x002F6FAEu, /* Blue */
    0x008352B0u, /* Purple */
    0x00AD4380u  /* Pink */
};

const uint32_t hui_bg_presets[HUI_BG_PRESET_COUNT] = {
    0x00F7F3EAu, 0x00FAF6EEu, 0x00E8DFD0u, /* 暖白系 */
    0x001C1B1Fu, 0x00243447u, 0x002E3440u, /* 深灰系 */
    0x000B3B4Fu, 0x001B3A2Fu, 0x003A1F2Bu  /* 冷蓝 / 松绿 / 酒红 */
};

static int color_hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void hui_color_cfg_defaults(hui_color_cfg_t *out)
{
    if (!out) return;
    out->accent = HUI_COLOR_ACCENT_THEME;
    out->bg = HUI_COLOR_BG_THEME;
}

int hui_color_cfg_equal(const hui_color_cfg_t *a, const hui_color_cfg_t *b)
{
    if (!a || !b) return 0;
    return a->accent == b->accent && a->bg == b->bg;
}

int hui_color_cfg_load(hui_color_cfg_t *out)
{
    hui_color_cfg_t c;
    hui_color_cfg_defaults(&c);
    char buf[64];
    int fd = open(HUI_COLOR_CFG_PATH, 0);
    if (fd < 0) {
        if (out) *out = c;
        return 0;
    }
    int n = read(fd, buf, (int)sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        if (out) *out = c;
        return 0;
    }
    buf[n] = 0;
    int i = 0;
    while (i < n) {
        int j = i;
        while (j < n && buf[j] != '\n' && buf[j] != '\r') j++;
        int len = j - i;
        const char *line = buf + i;
        if (len >= 9 && line[0] == 'a' && line[1] == 'c' && line[2] == 'c' &&
            line[3] == 'e' && line[4] == 'n' && line[5] == 't' && line[6] == '=') {
            int hi = color_hex_val(line[7]);
            int lo = color_hex_val(line[8]);
            if (hi >= 0 && lo >= 0) {
                int v = hi * 10 + lo;
                if (v >= 0 && v <= 9) c.accent = v;
            }
        } else if (len >= 5 && line[0] == 'b' && line[1] == 'g' && line[2] == '=') {
            int hi = color_hex_val(line[3]);
            int lo = color_hex_val(line[4]);
            if (hi >= 0 && lo >= 0) {
                int v = hi * 10 + lo;
                if (v >= 0 && v <= 9) c.bg = v;
            }
        }
        i = (j < n) ? j + 1 : n;
    }
    if (out) *out = c;
    return 1;
}

int hui_color_cfg_save(const hui_color_cfg_t *in)
{
    hui_color_cfg_t c;
    if (in) c = *in; else hui_color_cfg_defaults(&c);
    if (c.accent < 0 || c.accent > 9) c.accent = HUI_COLOR_ACCENT_THEME;
    if (c.bg < 0 || c.bg > 9) c.bg = HUI_COLOR_BG_THEME;

    char out[24];
    int p = 0;
    const char *a = "accent=";
    for (int i = 0; a[i]; i++) out[p++] = a[i];
    out[p++] = (char)('0' + (c.accent / 10));
    out[p++] = (char)('0' + (c.accent % 10));
    out[p++] = '\n';
    out[p++] = 'b'; out[p++] = 'g'; out[p++] = '=';
    out[p++] = (char)('0' + (c.bg / 10));
    out[p++] = (char)('0' + (c.bg % 10));
    out[p++] = '\n';

    (void)syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)"/data", 0755);
    /* 定长 16 字节覆盖写：不先 unlink，避免读取方撞到空文件回落默认。 */
    int fd = open(HUI_COLOR_CFG_PATH, COLOR_CFG_O_WRONLY | COLOR_CFG_O_CREAT);
    if (fd < 0) {
        printf("[COLOR-CFG] open FAIL rc=%d path=%s\n", fd, HUI_COLOR_CFG_PATH);
        return -1;
    }
    int n = write(fd, out, 16);
    close(fd);
    if (n != 16) {
        printf("[COLOR-CFG] write %d/16 FAIL fd=%d\n", n, fd);
        return -1;
    }
    return 0;
}

uint32_t hui_color_theme_accent(int theme)
{
    if (theme == 2) return 0x00C9A96Eu;
    if (theme == 3) return 0x00A56830u;
    return 0x00A87F42u;
}

uint32_t hui_color_theme_bg(int theme)
{
    if (theme == 2) return 0x00161B20u;
    if (theme == 3) return 0x00523A2Au;
    return 0x001B3D46u;
}

uint32_t hui_color_resolve_accent(const hui_color_cfg_t *cfg, int theme, uint32_t auto_rgb)
{
    int a = cfg ? cfg->accent : HUI_COLOR_ACCENT_THEME;
    if (a >= 0 && a < HUI_ACCENT_PRESET_COUNT) return hui_accent_presets[a];
    if (a == HUI_COLOR_ACCENT_AUTO && auto_rgb) return auto_rgb & 0x00FFFFFFu;
    return hui_color_theme_accent(theme);
}

uint32_t hui_color_resolve_bg(const hui_color_cfg_t *cfg, int theme)
{
    int b = cfg ? cfg->bg : HUI_COLOR_BG_THEME;
    if (b >= 0 && b < HUI_BG_PRESET_COUNT) return hui_bg_presets[b];
    return hui_color_theme_bg(theme);
}

uint32_t hui_color_read_auto(void)
{
    char buf[32];
    int fd = open(HUI_COLOR_AUTO_PATH, 0);
    if (fd < 0) return 0;
    int n = read(fd, buf, (int)sizeof(buf) - 1);
    close(fd);
    if (n < 13) return 0;
    buf[n] = 0;
    if (buf[0] != 'a' || buf[1] != 'c' || buf[2] != 'c' || buf[3] != 'e' ||
        buf[4] != 'n' || buf[5] != 't' || buf[6] != '=')
        return 0;
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) {
        int d = color_hex_val(buf[7 + i]);
        if (d < 0) return 0;
        v = (v << 4) | (uint32_t)d;
    }
    return v & 0x00FFFFFFu;
}

int hui_color_write_auto(uint32_t rgb)
{
    static const char hx[] = "0123456789ABCDEF";
    rgb &= 0x00FFFFFFu;
    char out[16];
    out[0] = 'a'; out[1] = 'c'; out[2] = 'c'; out[3] = 'e';
    out[4] = 'n'; out[5] = 't'; out[6] = '=';
    out[7] = hx[(rgb >> 20) & 0xF];
    out[8] = hx[(rgb >> 16) & 0xF];
    out[9] = hx[(rgb >> 12) & 0xF];
    out[10] = hx[(rgb >> 8) & 0xF];
    out[11] = hx[(rgb >> 4) & 0xF];
    out[12] = hx[rgb & 0xF];
    out[13] = '\n';

    (void)syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)"/data", 0755);
    int fd = open(HUI_COLOR_AUTO_PATH, COLOR_CFG_O_WRONLY | COLOR_CFG_O_CREAT);
    if (fd < 0) return -1;
    int n = write(fd, out, 14);
    close(fd);
    return n == 14 ? 0 : -1;
}

/* RGB → HSL（H:0-360, S:0-256, L:0-255，定点整数，与 hpdesk 同式）。 */
static void rgb_to_hsl(uint32_t rgb, int *h, int *s, int *l)
{
    int r = (int)((rgb >> 16) & 0xFF);
    int g = (int)((rgb >> 8) & 0xFF);
    int b = (int)(rgb & 0xFF);
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    *l = (mx + mn) / 2;
    if (mx == mn) { *h = 0; *s = 0; return; }
    int d = mx - mn;
    if (*l <= 127) *s = (d * 256) / (mx + mn + 1);
    else *s = (d * 256) / (510 - mx - mn + 1);
    if (*s > 256) *s = 256;
    if (mx == r) *h = ((g - b) * 60) / (d + 1) + (g < b ? 360 : 0);
    else if (mx == g) *h = ((b - r) * 60) / (d + 1) + 120;
    else *h = ((r - g) * 60) / (d + 1) + 240;
    if (*h < 0) *h += 360;
    if (*h >= 360) *h -= 360;
}

static int hsl_comp(int p, int q, int t)
{
    t = ((t % 360) + 360) % 360;
    if (t < 60) return p + ((q - p) * t) / 60;
    if (t < 180) return q;
    if (t < 240) return p + ((q - p) * (240 - t)) / 60;
    return p;
}

/* HSL → RGB（H:0-360, S:0-256, L:0-255）。 */
static uint32_t hsl_to_rgb(int h, int s, int l)
{
    if (s == 0) {
        int v = l < 0 ? 0 : (l > 255 ? 255 : l);
        return ((uint32_t)v << 16) | ((uint32_t)v << 8) | (uint32_t)v;
    }
    if (s > 256) s = 256;
    if (l < 0) l = 0;
    if (l > 255) l = 255;
    int q = (l < 128) ? (l * (256 + s)) >> 8 : l + s - ((l * s) >> 8);
    int p = 2 * l - q;
    if (p < 0) p = 0;
    if (p > 255) p = 255;
    if (q > 255) q = 255;
    h = ((h % 360) + 360) % 360;
    int r = hsl_comp(p, q, h + 120);
    int g = hsl_comp(p, q, h);
    int b = hsl_comp(p, q, h + 240);
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static uint32_t rotate_hue(uint32_t target, int src_h)
{
    int h, s, l;
    rgb_to_hsl(target, &h, &s, &l);
    return hsl_to_rgb(src_h, s, l);
}

uint32_t hui_color_sample_wallpaper(const uint32_t *px, int w, int h, int stride)
{
    if (!px || w < 8 || h < 8 || stride < w) return 0;
    uint32_t best = 0;
    int best_s = 40; /* 饱和度门槛：近中性色不取 */
    for (int gy = 0; gy < 4; gy++) {
        for (int gx = 0; gx < 6; gx++) {
            int x = w / 8 + (w * gx) / 8 + w / 16;
            int y = h / 8 + (3 * h * gy) / 16 + (3 * h) / 32;
            if (x < 0) x = 0;
            if (x >= w) x = w - 1;
            if (y < 0) y = 0;
            if (y >= h) y = h - 1;
            uint32_t p = px[(long)y * stride + x] & 0x00FFFFFFu;
            int hh, ss, ll;
            rgb_to_hsl(p, &hh, &ss, &ll);
            if (ss > best_s) {
                best_s = ss;
                best = p;
            }
        }
    }
    return best;
}

uint32_t hui_color_auto_from_sample(int theme, uint32_t sampled_rgb)
{
    if (!sampled_rgb) return 0;
    int h, s, l;
    rgb_to_hsl(sampled_rgb & 0x00FFFFFFu, &h, &s, &l);
    return rotate_hue(hui_color_theme_accent(theme), h);
}

/* 感知亮度（0..255）；亮底选深字，暗底选亮字。 */
uint32_t hui_color_on_accent(uint32_t accent)
{
    int r = (int)((accent >> 16) & 0xFF);
    int g = (int)((accent >> 8) & 0xFF);
    int b = (int)(accent & 0xFF);
    int lum = (r * 77 + g * 151 + b * 28) >> 8;
    return lum > 140 ? 0x001B1D20u : 0x00FFF8ECu;
}

void hui_color_apply_palette(hui_palette_t *pal, int theme)
{
    if (!pal) return;
    hui_color_cfg_t cfg;
    hui_color_cfg_load(&cfg);
    uint32_t auto_rgb = hui_color_read_auto();
    if (cfg.accent != HUI_COLOR_ACCENT_THEME)
        pal->accent = hui_color_resolve_accent(&cfg, theme, auto_rgb);
    if (cfg.bg != HUI_COLOR_BG_THEME)
        pal->bg = hui_color_resolve_bg(&cfg, theme);
}