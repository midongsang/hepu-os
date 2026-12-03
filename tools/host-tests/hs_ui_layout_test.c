/* ============================================================================
 * hs_ui 布局基类主机端回归
 *
 * 覆盖: 竖向 fixed+flex、横向 fixed+flex、min/max、measure、折叠、
 *       滚动偏移、命中测试、DIP 尺寸分级。
 * 编译: gcc -fsanitize=address,undefined hs_ui_layout_test.c hs_ui.c
 * ========================================================================== */
#include <stdio.h>
#include "hs_ui.h"

static int g_fail;
static int g_checks;

static void ck(int cond, const char *what, int line)
{
    g_checks++;
    if (!cond) {
        g_fail++;
        printf("FAIL line %d: %s\n", line, what);
    }
}

#define CK(cond) ck((cond), #cond, __LINE__)

static int measure_50(hs_ui_box_t *self, int avail_w)
{
    (void)self;
    (void)avail_w;
    return 50;
}

static void test_col_fixed_flex(void)
{
    hs_ui_box_t root, hdr, body, ftr;
    hs_ui_init_box(&root, HS_UI_COL, 10, 5);
    hs_ui_init_box(&hdr, HS_UI_COL, 0, 0);
    hs_ui_init_box(&body, HS_UI_COL, 0, 0);
    hs_ui_init_box(&ftr, HS_UI_COL, 0, 0);
    hdr.fixed_h = 40;
    body.flex_h = 1;
    ftr.fixed_h = 30;
    hs_ui_add(&root, &hdr);
    hs_ui_add(&root, &body);
    hs_ui_add(&root, &ftr);

    hs_ui_arrange(&root, 100, 50, 400, 300);
    CK(root.x == 100 && root.y == 50 && root.w == 400 && root.h == 300);
    CK(hdr.x == 110 && hdr.y == 60 && hdr.w == 380 && hdr.h == 40);
    CK(body.x == 110 && body.y == 105 && body.w == 380 && body.h == 200);
    CK(ftr.x == 110 && ftr.y == 310 && ftr.w == 380 && ftr.h == 30);
    CK(root.content_w == 380 && root.content_h == 280);
    CK(hdr.h + body.h + ftr.h + 2 * 5 == root.content_h);
}

static void test_row_fixed_flex(void)
{
    hs_ui_box_t root, side, main, aux;
    hs_ui_init_box(&root, HS_UI_ROW, 0, 10);
    hs_ui_init_box(&side, HS_UI_COL, 0, 0);
    hs_ui_init_box(&main, HS_UI_COL, 0, 0);
    hs_ui_init_box(&aux, HS_UI_COL, 0, 0);
    side.fixed_w = 140;
    main.flex = 1;
    aux.flex = 2;
    hs_ui_add(&root, &side);
    hs_ui_add(&root, &main);
    hs_ui_add(&root, &aux);

    hs_ui_arrange(&root, 0, 0, 900, 200);
    CK(side.w == 140 && side.h == 200);
    CK(main.w == 246 && main.h == 200);
    CK(aux.w == 494 && aux.h == 200);
    CK(main.x == 150 && aux.x == 406);
    CK(side.w + main.w + aux.w + 2 * 10 == 900);
    CK(aux.x + aux.w == 900);
}

static void test_min_max_measure(void)
{
    hs_ui_box_t root, a, b, c;
    hs_ui_init_box(&root, HS_UI_ROW, 0, 0);
    hs_ui_init_box(&a, HS_UI_COL, 0, 0);
    hs_ui_init_box(&b, HS_UI_COL, 0, 0);
    hs_ui_init_box(&c, HS_UI_COL, 0, 0);
    a.fixed_w = 200;
    a.max_w = 120;
    b.flex = 1;
    b.min_w = 300;
    c.measure = measure_50;
    hs_ui_add(&root, &a);
    hs_ui_add(&root, &b);
    hs_ui_add(&root, &c);

    hs_ui_arrange(&root, 0, 0, 600, 100);
    CK(a.w == 120);
    CK(b.w == 300);
    CK(c.h == 50);
    CK(c.w > 0);
}

static void test_collapse(void)
{
    hs_ui_box_t root, a, b;
    hs_ui_init_box(&root, HS_UI_COL, 0, 4);
    hs_ui_init_box(&a, HS_UI_COL, 0, 0);
    hs_ui_init_box(&b, HS_UI_COL, 0, 0);
    a.fixed_h = 30;
    b.fixed_h = 40;
    b.collapse_below = HS_UI_SIZE_REGULAR;
    hs_ui_add(&root, &a);
    hs_ui_add(&root, &b);

    root.size_class = HS_UI_SIZE_COMPACT;
    hs_ui_arrange(&root, 0, 0, 500, 100);
    CK(a.visible == 1 && b.visible == 0);
    CK(root.content_h == 30);

    root.size_class = HS_UI_SIZE_REGULAR;
    hs_ui_arrange(&root, 0, 0, 700, 100);
    CK(b.visible == 1);
    CK(root.content_h == 74);
}

static void test_scroll_hit(void)
{
    hs_ui_box_t root, child;
    hs_ui_init_box(&root, HS_UI_COL, 0, 0);
    hs_ui_init_box(&child, HS_UI_COL, 0, 0);
    child.fixed_h = 300;
    hs_ui_add(&root, &child);

    hs_ui_set_scroll(&root, 0, 50);
    hs_ui_arrange(&root, 10, 20, 200, 100);
    CK(child.y == -30);
    CK(root.content_h == 300);
    CK(hs_ui_hit(&root, 20, 21) == &child);
    CK(hs_ui_hit(&root, 20, 19) == 0);
    CK(hs_ui_hit(&root, 20, 120) == 0);
}

static void test_hidden(void)
{
    hs_ui_box_t root, child;
    hs_ui_init_box(&root, HS_UI_COL, 0, 0);
    hs_ui_init_box(&child, HS_UI_COL, 0, 0);
    child.fixed_h = 100;
    hs_ui_add(&root, &child);
    hs_ui_arrange(&root, 0, 0, 100, 100);
    CK(hs_ui_hit(&root, 50, 50) == &child);

    child.hidden = 1;
    hs_ui_arrange(&root, 0, 0, 100, 100);
    CK(child.visible == 0);
    CK(root.content_h == 0);
    CK(hs_ui_hit(&root, 50, 50) == &root);
}

static void test_classify(void)
{
    CK(hs_ui_classify_width(599) == HS_UI_SIZE_COMPACT);
    CK(hs_ui_classify_width(600) == HS_UI_SIZE_REGULAR);
    CK(hs_ui_classify_width(900) == HS_UI_SIZE_WIDE);
    CK(hs_ui_classify_width(1280) == HS_UI_SIZE_EXPANDED);
    CK(hs_ui_classify_height(479) == HS_UI_HEIGHT_SHORT);
    CK(hs_ui_classify_height(480) == HS_UI_HEIGHT_REGULAR);
    CK(hs_ui_classify_height(720) == HS_UI_HEIGHT_TALL);
    CK(hs_ui_classify_width_px(1200, 200) == HS_UI_SIZE_REGULAR);
    CK(hs_ui_classify_height_px(960, 200) == HS_UI_HEIGHT_REGULAR);
}

int main(void)
{
    test_col_fixed_flex();
    test_row_fixed_flex();
    test_min_max_measure();
    test_collapse();
    test_scroll_hit();
    test_hidden();
    test_classify();
    printf("checks=%d fail=%d\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
