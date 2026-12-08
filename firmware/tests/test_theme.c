/* test_theme.c —— ADR-11 修订版色板 token 的单元测试
 *
 * 这次改动的核心不是「数值变了」，而是**旧实现有一个静默的查表 bug**：
 * k_gray[] 按枚举声明顺序填 5 项，查表时却用枚举值当下标，
 * 于是 INK_GRAY_INK_3(8) / INK_GRAY_INK_4(12) / INK_GRAY_PAPER(15)
 * 三个 token 全部落到未初始化槽位返回 0（纯黑）。
 * 所以这里逐个 token 断言返回值，而不是只断言「表里有几项」。
 */
#include "test_framework.h"
#include "ink601/svc/ink_svc_canvas.h"
#include "ink601/ui/ink_ui_theme.h"
#include "ink601/ui/ink_ui_widget.h"

void ink_test_run_theme(void)
{
    const ink_theme_t *def;
    const ink_theme_t *night;
    const ink_text_style_t *ts;
    static uint8_t fb[2048]; /* 128×32，行步进 128 px → 2048 B */
    ink_canvas_t c;
    ink_widget_list_t ui;
    ink_widget_t *w;
    ink_rect_t r;

    INK_TEST_BEGIN("theme: 8 个 token 与 ADR-11 修订版逐项对齐");
    /* --ink G0 / --ink-2 G4 / --ink-3 G9 / --ink-4 G11 /
     * --card G12 / --surface G13 / --paper G15 */
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_INK), 0);
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_INK_2), 4);
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_INK_3), 9);
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_INK_4), 11);
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_CARD), 12);
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_SURFACE), 13);
    INK_CHECK_EQ(ink_theme_gray(INK_GRAY_PAPER), 15);
    /* 旧实现的 bug 就在这里：这三个 token 当时返回 0。 */
    INK_CHECK(ink_theme_gray(INK_GRAY_INK_3) != 0u);
    INK_CHECK(ink_theme_gray(INK_GRAY_INK_4) != 0u);
    INK_CHECK(ink_theme_gray(INK_GRAY_PAPER) != 0u);
    /* 值域外的野 token 返回 0（黑），不越界读。 */
    INK_CHECK_EQ(ink_theme_gray((ink_gray_token_t)-1), 0);
    INK_CHECK_EQ(ink_theme_gray((ink_gray_token_t)16), 0);
    INK_CHECK_EQ(ink_theme_gray((ink_gray_token_t)200), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("theme: CARD=12 与旧 INK_4 同值不同义，迁移不复用旧枚举名");
    INK_CHECK_EQ((int)INK_GRAY_CARD, 12);
    /* 旧 --ink-4 是 12；修订版把它改成 11，把 12 让给 --card。
     * 两个名字现在数值不同，语义也不同：11 = 浅分隔/占位，12 = 卡片底。 */
    INK_CHECK_EQ((int)INK_GRAY_INK_4, 11);
    INK_CHECK((int)INK_GRAY_INK_4 != (int)INK_GRAY_CARD);
    /* 灰度值本身仍然只属于 token 表：非 token 值不许出现在画布上。 */
    INK_CHECK(ink_theme_gray_is_token(0u));
    INK_CHECK(ink_theme_gray_is_token(4u));
    INK_CHECK(ink_theme_gray_is_token(9u));
    INK_CHECK(ink_theme_gray_is_token(11u));
    INK_CHECK(ink_theme_gray_is_token(12u));
    INK_CHECK(ink_theme_gray_is_token(13u));
    INK_CHECK(ink_theme_gray_is_token(15u));
    INK_CHECK(!ink_theme_gray_is_token(1u));
    INK_CHECK(!ink_theme_gray_is_token(8u)); /* 旧 --ink-3 的值，已经让位给 G9 */
    INK_CHECK(!ink_theme_gray_is_token(14u));
    INK_CHECK(!ink_theme_gray_is_token(16u));
    INK_CHECK(!ink_theme_gray_is_token(255u));
    INK_TEST_END();

    INK_TEST_BEGIN("theme: 默认主题带 card / surface，夜间是逐项反白");
    def = ink_theme_default();
    night = ink_theme_night();
    INK_CHECK_EQ(def->paper, 15);
    INK_CHECK_EQ(def->surface, 13);
    INK_CHECK_EQ(def->card, 12);
    INK_CHECK_EQ(def->ink, 0);
    INK_CHECK_EQ(def->ink2, 4);
    INK_CHECK_EQ(def->ink3, 9);
    INK_CHECK_EQ(def->ink4, 11);
    INK_CHECK(!def->inverse);
    /* 夜间不是手写的另一套数，而是 15 - g：改默认主题时夜间自动跟着走。 */
    INK_CHECK(night->inverse);
    INK_CHECK_EQ(night->paper, ink_theme_inverse_gray(def->paper));
    INK_CHECK_EQ(night->surface, ink_theme_inverse_gray(def->surface));
    INK_CHECK_EQ(night->card, ink_theme_inverse_gray(def->card));
    INK_CHECK_EQ(night->ink, ink_theme_inverse_gray(def->ink));
    INK_CHECK_EQ(night->ink2, ink_theme_inverse_gray(def->ink2));
    INK_CHECK_EQ(night->ink3, ink_theme_inverse_gray(def->ink3));
    INK_CHECK_EQ(night->ink4, ink_theme_inverse_gray(def->ink4));
    INK_CHECK_EQ(night->ink, 15);
    INK_CHECK_EQ(night->surface, 2);
    INK_CHECK_EQ(night->card, 3);
    /* 反白是纯函数且钳位：越界灰度不产生负数。 */
    INK_CHECK_EQ(ink_theme_inverse_gray(0u), 15);
    INK_CHECK_EQ(ink_theme_inverse_gray(15u), 0);
    INK_CHECK_EQ(ink_theme_inverse_gray(200u), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("theme: 文字角色灰度（注释 = --ink-3 = 9）");
    ts = ink_theme_text(INK_TEXT_TITLE);
    INK_CHECK_EQ(ts->size_px, 32);
    INK_CHECK_EQ(ts->gray, 0);
    INK_CHECK(ts->antialias);
    ts = ink_theme_text(INK_TEXT_BODY);
    INK_CHECK_EQ(ts->size_px, 24);
    INK_CHECK_EQ(ts->gray, 0);
    ts = ink_theme_text(INK_TEXT_CAPTION);
    INK_CHECK_EQ(ts->size_px, 20);
    INK_CHECK_EQ(ts->gray, 4);
    INK_CHECK(ts->antialias);
    ts = ink_theme_text(INK_TEXT_NOTE);
    INK_CHECK_EQ(ts->size_px, 16);
    INK_CHECK_EQ(ts->gray, 9); /* 旧值 8 已改成与 --ink-3 一致 */
    INK_CHECK(!ts->antialias); /* < 20 px 用 1-bit 保锐度 */
    /* 野角色回落到正文，而不是越界读。 */
    INK_CHECK_EQ(ink_theme_text(INK_TEXT_ROLE_COUNT)->size_px, 24);
    INK_CHECK_EQ(ink_theme_text((ink_text_role_t)99)->size_px, 24);
    /* 网格 / 边距 / 触控尺寸不受色板改动影响。 */
    INK_CHECK_EQ(ink_theme_grid(), 8);
    INK_CHECK_EQ(ink_theme_margin(), 32);
    INK_CHECK_EQ(ink_theme_touch_min(), 56);
    INK_CHECK_EQ(ink_theme_margin_snap(30), 32);
    INK_CHECK_EQ(ink_theme_margin_snap(0), 24);
    INK_CHECK_EQ(ink_theme_margin_snap(1000), 48);
    INK_TEST_END();

    INK_TEST_BEGIN("theme: 组件不再把 --ink-4 当轨道用（轨道 = --ink-3，占位 = --ink-4）");
    INK_CHECK_EQ(ink_canvas_init(&c, fb, 128, 32, 128), INK_OK);

    /* 滑块轨道：ADR-11 把「滑块轨道、禁用态」归在 --ink-3。 */
    ink_widget_list_init(&ui);
    r = ink_rect_make(0, 0, 100, 20);
    w = ink_widget_add(&ui, INK_W_SLIDER, &r, 1u);
    INK_CHECK(w != NULL);
    w->min = 0u;
    w->max = 100u;
    w->value = 0u; /* 填充宽度 0 → 整条轨道露出来 */
    ink_canvas_clear(&c, INK_GRAY_PAPER);
    ink_widget_draw_one(&c, w, def);
    /* track = (x, y + h/2 - 2, w, 4) = (0, 8, 100, 4) */
    INK_CHECK_EQ(ink_canvas_get_px(&c, 50, 8), def->ink3);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 50, 11), def->ink3);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 50, 7), INK_GRAY_PAPER); /* 轨道外没被涂 */

    /* 开关关闭态：整条轨道用 --ink-3，旋钮用 --paper。 */
    ink_widget_list_init(&ui);
    r = ink_rect_make(0, 0, 40, 20);
    w = ink_widget_add(&ui, INK_W_SWITCH, &r, 2u);
    INK_CHECK(w != NULL);
    w->value = 0u;
    ink_canvas_clear(&c, INK_GRAY_PAPER);
    ink_widget_draw_one(&c, w, def);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 38, 10), def->ink3); /* 右半边是轨道 */
    INK_CHECK_EQ(ink_canvas_get_px(&c, 10, 10), def->paper); /* 左半边是旋钮 */

    /* 封面占位仍然是 --ink-4：占位 ≠ 卡片底，两者必须能区分开。 */
    ink_widget_list_init(&ui);
    r = ink_rect_make(0, 0, 100, 60);
    w = ink_widget_add(&ui, INK_W_GRID_ITEM, &r, 3u);
    INK_CHECK(w != NULL);
    ink_canvas_clear(&c, INK_GRAY_PAPER);
    ink_widget_draw_one(&c, w, def);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 50, 30), def->ink4);
    INK_CHECK(def->ink4 != def->card);
    INK_TEST_END();
}
