/* hs_ui.c —— 最小布局基类实现。见 hs_ui.h 顶部的设计说明。
 *
 * 布局规则(刻意保持简单):
 *   竖向: 子项宽度 = 内容区宽; 高度取 flex_h / measure / fixed_h / 原高度, 依次下排
 *   横向: fixed_w 先占, flex + auto 按权重分剩余宽
 *   最小/最大尺寸在分配后夹取; 折叠项不占空间、不绘制、不参与命中
 * 越界不裁: 桌面各面板都在屏幕内, 裁切属于"渲染原语"那层(Surface), 不在这里做。
 * 唯一例外是滚动: scroll_x/y 只偏移子项位置, 内容超出视口时由绘制方设置 clip。
 */

#include "hs_ui.h"

static int hs_ui_max_int(int a, int b) { return a > b ? a : b; }
static int hs_ui_min_int(int a, int b) { return a < b ? a : b; }

static int hs_ui_clamp_size(int v, int min_v, int max_v)
{
    if (min_v > 0 && max_v > 0 && max_v < min_v) max_v = min_v;
    if (min_v > 0 && v < min_v) v = min_v;
    if (max_v > 0 && v > max_v) v = max_v;
    return v;
}

hs_ui_size_class_t hs_ui_classify_width(int width_dip)
{
    if (width_dip < 600) return HS_UI_SIZE_COMPACT;
    if (width_dip < 900) return HS_UI_SIZE_REGULAR;
    if (width_dip < 1280) return HS_UI_SIZE_WIDE;
    return HS_UI_SIZE_EXPANDED;
}

hs_ui_height_class_t hs_ui_classify_height(int height_dip)
{
    if (height_dip < 480) return HS_UI_HEIGHT_SHORT;
    if (height_dip < 720) return HS_UI_HEIGHT_REGULAR;
    return HS_UI_HEIGHT_TALL;
}

hs_ui_size_class_t hs_ui_classify_width_px(int width_px, int scale_pct)
{
    if (scale_pct <= 0) scale_pct = 100;
    return hs_ui_classify_width(width_px * 100 / scale_pct);
}

hs_ui_height_class_t hs_ui_classify_height_px(int height_px, int scale_pct)
{
    if (scale_pct <= 0) scale_pct = 100;
    return hs_ui_classify_height(height_px * 100 / scale_pct);
}

void hs_ui_init_box(hs_ui_box_t *box, int dir, int pad, int gap)
{
    if (!box) return;
    box->x = box->y = box->w = box->h = 0;
    box->pad = pad;
    box->gap = gap;
    box->dir = dir;
    box->fixed_h = 0;
    box->fixed_w = 0;
    box->flex = 0;
    box->flex_h = 0;
    box->min_w = box->min_h = 0;
    box->max_w = box->max_h = 0;
    box->collapse_below = HS_UI_NO_COLLAPSE;
    box->scroll_x = box->scroll_y = 0;
    box->content_w = box->content_h = 0;
    box->size_class = HS_UI_SIZE_COMPACT;
    box->hidden = 0;
    box->visible = 1;
    box->measure = 0;
    box->paint = 0;
    box->tag = 0;
    box->first = box->last = box->next = 0;
}

void hs_ui_add(hs_ui_box_t *parent, hs_ui_box_t *child)
{
    if (!parent || !child) return;
    child->next = 0;
    if (!parent->first) {
        parent->first = parent->last = child;
    } else {
        parent->last->next = child;
        parent->last = child;
    }
}

void hs_ui_set_scroll(hs_ui_box_t *box, int scroll_x, int scroll_y)
{
    if (!box) return;
    box->scroll_x = hs_ui_max_int(0, scroll_x);
    box->scroll_y = hs_ui_max_int(0, scroll_y);
}

static int hs_ui_active(hs_ui_box_t *b, hs_ui_size_class_t parent_class)
{
    if (!b || b->hidden) return 0;
    if (b->collapse_below != HS_UI_NO_COLLAPSE &&
        parent_class < (hs_ui_size_class_t)b->collapse_below) return 0;
    return 1;
}

/* 子项需要的高度 */
static int hs_ui_child_h(hs_ui_box_t *c, int avail_w)
{
    if (c->measure) {
        int h = c->measure(c, avail_w);
        if (h > 0) return h;
    }
    if (c->fixed_h > 0) return c->fixed_h;
    return c->h;
}

static int hs_ui_visible_count(hs_ui_box_t *root)
{
    int n = 0;
    for (hs_ui_box_t *c = root->first; c; c = c->next)
        if (hs_ui_active(c, root->size_class)) n++;
    return n;
}

/* 只定位, 不绘制 */
void hs_ui_arrange(hs_ui_box_t *root, int x, int y, int w, int h)
{
    if (!root) return;
    root->x = x;
    root->y = y;
    root->w = hs_ui_clamp_size(w, root->min_w, root->max_w);
    root->h = hs_ui_clamp_size(h, root->min_h, root->max_h);
    root->visible = 1;

    int cx = root->x + root->pad;
    int cy = root->y + root->pad;
    int cw = hs_ui_max_int(0, root->w - root->pad * 2);
    int ch = hs_ui_max_int(0, root->h - root->pad * 2);
    root->content_w = cw;
    root->content_h = ch;

    int n = hs_ui_visible_count(root);
    int gaps = (n > 1 && root->gap > 0) ? (n - 1) * root->gap : 0;

    if (root->dir == HS_UI_COL) {
        int fixed_total = 0, flex_total = 0;
        for (hs_ui_box_t *c = root->first; c; c = c->next) {
            if (!hs_ui_active(c, root->size_class)) continue;
            if (c->flex_h > 0) flex_total += c->flex_h;
            else fixed_total += hs_ui_child_h(c, cw);
        }
        int remain = hs_ui_max_int(0, ch - fixed_total - gaps);

        int used = 0;
        int active_i = 0;
        int flex_used = 0;
        for (hs_ui_box_t *c = root->first; c; c = c->next) {
            if (!hs_ui_active(c, root->size_class)) {
                c->visible = 0;
                continue;
            }
            c->visible = 1;
            int hh;
            if (c->flex_h > 0 && flex_total > 0) {
                /* 按累计权重取整，余数落到最后一个 flex 项，保证总高不短 1px。 */
                int before = remain * flex_used / flex_total;
                flex_used += c->flex_h;
                int after = remain * flex_used / flex_total;
                hh = after - before;
            } else {
                hh = hs_ui_child_h(c, cw);
            }
            hh = hs_ui_clamp_size(hh, c->min_h, c->max_h);

            int bw = hs_ui_clamp_size(cw, c->min_w, c->max_w);
            c->size_class = root->size_class;
            int pos = used + (active_i > 0 ? root->gap : 0);
            hs_ui_arrange(c, cx, cy + pos - root->scroll_y, bw, hh);

            used = pos + hh;
            active_i++;
        }
        root->content_w = cw;
        root->content_h = used;
    } else {
        int fixed_total = 0, flex_total = 0, auto_count = 0;
        for (hs_ui_box_t *c = root->first; c; c = c->next) {
            if (!hs_ui_active(c, root->size_class)) continue;
            if (c->fixed_w > 0) fixed_total += c->fixed_w;
            else if (c->flex > 0) flex_total += c->flex;
            else auto_count++;
        }
        int remain = hs_ui_max_int(0, cw - fixed_total - gaps);
        int weights = flex_total + auto_count;

        int used = 0;
        int active_i = 0;
        int weight_used = 0;
        for (hs_ui_box_t *c = root->first; c; c = c->next) {
            if (!hs_ui_active(c, root->size_class)) {
                c->visible = 0;
                continue;
            }
            c->visible = 1;
            int bw;
            if (c->fixed_w > 0) {
                bw = c->fixed_w;
            } else if (c->flex > 0 && weights > 0) {
                /* 累计取整，最后一个弹性项吃掉余数，右边界不会留 1px 缝。 */
                int before = remain * weight_used / weights;
                weight_used += c->flex;
                int after = remain * weight_used / weights;
                bw = after - before;
            } else if (weights > 0) {
                int before = remain * weight_used / weights;
                weight_used++;
                int after = remain * weight_used / weights;
                bw = after - before;
            } else {
                bw = c->w;
            }
            bw = hs_ui_clamp_size(bw, c->min_w, c->max_w);

            int bh = hs_ui_child_h(c, bw);
            if (bh <= 0) bh = ch;
            bh = hs_ui_min_int(ch, hs_ui_clamp_size(bh, c->min_h, c->max_h));
            c->size_class = root->size_class;
            int pos = used + (active_i > 0 ? root->gap : 0);
            hs_ui_arrange(c, cx + pos - root->scroll_x, cy, bw, bh);

            used = pos + bw;
            active_i++;
        }
        root->content_w = used;
        root->content_h = ch;
    }
}

static void hs_ui_paint_rec(hs_ui_box_t *b)
{
    if (!b || !b->visible) return;
    if (b->paint) b->paint(b);
    for (hs_ui_box_t *c = b->first; c; c = c->next) hs_ui_paint_rec(c);
}

void hs_ui_layout(hs_ui_box_t *root, int x, int y, int w, int h)
{
    hs_ui_arrange(root, x, y, w, h);
    hs_ui_paint_rec(root);
}

/* 深度优先找最深的命中项(子项在父项之上) */
hs_ui_box_t *hs_ui_hit(hs_ui_box_t *root, int px, int py)
{
    if (!root || !root->visible) return 0;
    if (px < root->x || px >= root->x + root->w) return 0;
    if (py < root->y || py >= root->y + root->h) return 0;
    /* 逆序(后面的子项画在上层) */
    hs_ui_box_t *stack[64];
    int n = 0;
    for (hs_ui_box_t *c = root->first; c && n < 64; c = c->next) {
        if (c->visible) stack[n++] = c;
    }
    for (int i = n - 1; i >= 0; i--) {
        hs_ui_box_t *r = hs_ui_hit(stack[i], px, py);
        if (r) return r;
    }
    return root;
}
