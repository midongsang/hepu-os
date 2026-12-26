/* ============================================================================
 * HepuOS S3c-1 — ring3 内置 Modern 光标箭头（/data/k2_display.conf cursor=1）
 * 与内核 hpdesk 同一组 128px Modern 线稿源图，按 24px 名义尺寸重新生成
 * （ui_cursor_modern_data.c；内核仍用 48px 素材给高缩放档）。24px 与 Classic
 * 24px Xcursor 名义尺寸一致，合成器在自己的窗口表面/framebuffer 上做 alpha 混合。
 * 目前 ring3 桌面只迁移箭头形态；Classic 仍走 /usr/share/cursors/default.xcur。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "cursor_modern.h"

static uint32_t blend_modern_rgb(uint32_t dst, uint32_t src, int a)
{
    if (a <= 0) return dst;
    if (a >= 255) return src & 0x00FFFFFFu;
    int sr = (int)((src >> 16) & 0xFF), sg = (int)((src >> 8) & 0xFF),
        sb = (int)(src & 0xFF);
    int dr = (int)((dst >> 16) & 0xFF), dg = (int)((dst >> 8) & 0xFF),
        db = (int)(dst & 0xFF);
    int r = (sr * a + dr * (255 - a)) / 255;
    int g = (sg * a + dg * (255 - a)) / 255;
    int b = (sb * a + db * (255 - a)) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void hui_cursor_modern_draw(hui_surf_t *s, int x, int y, int scale_pct)
{
    if (!s || !s->px || s->w <= 0 || s->h <= 0) return;
    if (scale_pct < 100) scale_pct = 100;
    if (scale_pct > 250) scale_pct = 250;
    const cur_modern_t *b = 0;
    for (int i = 0; i < g_cur_modern_count; i++) {
        if (g_cur_modern[i].id == 0) { b = &g_cur_modern[i]; break; }
    }
    if (!b || b->w <= 0 || b->h <= 0 || !b->alpha || !b->bits) return;

    int tw = b->w * scale_pct / 100;
    int th = b->h * scale_pct / 100;
    if (tw < 8) tw = 8;
    if (th < 8) th = 8;
    if (tw > 128) tw = 128;
    if (th > 128) th = 128;
    int hx = b->hx * scale_pct / 100;
    int hy = b->hy * scale_pct / 100;
    int ox = x - hx, oy = y - hy;

    for (int j = 0; j < th; j++) {
        int dy = oy + j;
        if (dy < 0 || dy >= s->h) continue;
        int sj = j * b->h / th;
        const uint8_t *arow = b->alpha + sj * b->w;
        int bit_base = sj * b->w;   /* 与内核 cur_modern_draw 同序：逐行连续位流 */
        for (int i = 0; i < tw; i++) {
            int dx = ox + i;
            if (dx < 0 || dx >= s->w) continue;
            int si = i * b->w / tw;
            int a = arow[si];
            if (!a) continue;
            int off = bit_base + si;
            uint32_t c = ((b->bits[off >> 3] >> (off & 7)) & 1) ? b->fill : b->stroke;
            uint32_t *d = &s->px[(uint32_t)dy * (uint32_t)s->stride + (uint32_t)dx];
            *d = blend_modern_rgb(*d, c, a);
        }
    }
}