/* test_layout.c —— 禁则、断行、分页、进度锚点与排版缓存指纹（ADR-05）
 *
 * 排版输入刻意做成「字符序列 + 固定 advance」：这样禁则、孤行、双锚点这些
 * 最容易出错的逻辑可以脱离真实字体被完整单测。
 */
#include "test_framework.h"
#include "ink601/svc/ink_svc_layout.h"
#include "ink601/svc/ink_svc_text.h"
/* ---- 禁则与断行 ---- */

static void mk_chars(ink_layout_char_t *c, const uint32_t *cps, uint16_t n, int16_t adv)
{
    uint16_t i;

    for (i = 0; i < n; ++i) {
        c[i].cp = cps[i];
        c[i].advance = adv;
        c[i].font_id = 0u;
        c[i].glyph_id = cps[i];
        c[i].flags = 0u;
    }
}

void ink_test_run_kinsoku(void)
{
    /* 6 个汉字 + 1 个句号：句号是行首禁则字符。 */
    static const uint32_t k_tail_punct[7] = {0x4E2Du, 0x4E2Du, 0x4E2Du, 0x4E2Du,
                                             0x4E2Du, 0x4E2Du, 0x3002u};
    /* 书名号《 + 6 个汉字：《是行尾禁则字符。 */
    static const uint32_t k_head_punct[7] = {0x300Au, 0x4E2Du, 0x4E2Du, 0x4E2Du,
                                             0x4E2Du, 0x4E2Du, 0x4E2Du};
    ink_layout_char_t chars[8];
    ink_layout_line_t lines[8];
    ink_layout_style_t st;
    uint16_t n_lines = 0u;

    INK_TEST_BEGIN("kinsoku: 禁则字符集判定（稀疏掩码，不是整段区间）");
    INK_CHECK(ink_kinsoku_no_line_start(0x3002u));  /* 。 */
    INK_CHECK(ink_kinsoku_no_line_start(0x3011u));  /* 】 */
    INK_CHECK(ink_kinsoku_no_line_start(']'));
    INK_CHECK(ink_kinsoku_no_line_start(0x201Du));  /* ” */
    INK_CHECK(ink_kinsoku_no_line_start('!'));
    INK_CHECK(ink_kinsoku_no_line_start(0xFF0Cu));  /* ， */
    INK_CHECK(!ink_kinsoku_no_line_start('A'));
    /* 关键回归：ASCII 区间 0x21..0x3F 里只有标点命中禁则，数字与符号不命中。
     * 早期按整段区间实现会把数字判成行首禁则。 */
    INK_CHECK(!ink_kinsoku_no_line_start('0'));
    INK_CHECK(!ink_kinsoku_no_line_start('9'));
    INK_CHECK(!ink_kinsoku_no_line_start('#'));
    INK_CHECK(!ink_kinsoku_no_line_start('('));
    INK_CHECK(ink_kinsoku_no_line_end(0x300Au));    /* 《 */
    INK_CHECK(ink_kinsoku_no_line_end(0x3010u));    /* 【 */
    INK_CHECK(ink_kinsoku_no_line_end('['));
    INK_CHECK(ink_kinsoku_no_line_end(0xFF08u));    /* （ */
    INK_CHECK(!ink_kinsoku_no_line_end('A'));
    /* 收尾括号属于行首禁则，不属于行尾禁则 —— 放行尾是正确排版。 */
    INK_CHECK(!ink_kinsoku_no_line_end(0x300Bu));   /* 》 */
    INK_CHECK(!ink_kinsoku_no_line_end(0x300Du));   /* 」 */
    INK_TEST_END();

    INK_TEST_BEGIN("kinsoku: 超宽容差 20 px 生效");
    ink_layout_style_default(&st);
    st.viewport_w = 758; /* content = 694 */
    mk_chars(chars, k_tail_punct, 7u, 100);
    INK_CHECK_EQ(ink_layout_content_width(&st), 694);
    /* 7 × 100 = 700 > 694，但 <= 694 + 20 → 允许行尾标点悬挂，整行不断。 */
    INK_CHECK_EQ(ink_layout_break_lines(chars, 7u, &st, lines, 8u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 1);
    INK_CHECK_EQ(lines[0].width, 700);
    st.tolerance_px = 0;
    INK_CHECK_EQ(ink_layout_break_lines(chars, 7u, &st, lines, 8u, &n_lines), INK_OK);
    INK_CHECK(n_lines > 1);
    INK_TEST_END();

    INK_TEST_BEGIN("kinsoku: 行首禁则字符不出现在行首");
    ink_layout_style_default(&st);
    st.viewport_w = 700; /* content = 636，容差 20 → 656 */
    mk_chars(chars, k_tail_punct, 7u, 100);
    INK_CHECK_EQ(ink_layout_break_lines(chars, 7u, &st, lines, 8u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 2);
    INK_CHECK(lines[1].first > 0u);
    INK_CHECK(chars[lines[1].first].cp != 0x3002u);
    INK_TEST_END();

    INK_TEST_BEGIN("kinsoku: 行尾禁则字符不出现在行尾");
    mk_chars(chars, k_head_punct, 7u, 100);
    INK_CHECK_EQ(ink_layout_break_lines(chars, 7u, &st, lines, 8u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 2);
    INK_CHECK(chars[lines[0].first + lines[0].count - 1u].cp != 0x300Au);
    INK_TEST_END();
}

/* ---- 分页 ---- */

void ink_test_run_layout(void)
{
    static ink_layout_char_t chars[230];
    ink_layout_line_t lines[64];
    ink_layout_page_t pages[16];
    ink_layout_style_t st;
    uint16_t n_lines = 0u;
    uint16_t n_pages = 0u;
    uint16_t pg = 0u;
    uint16_t ln = 0u;
    uint16_t col = 0u;
    uint16_t i;

    INK_TEST_BEGIN("layout: 断行行数与页数");
    ink_layout_style_default(&st);
    for (i = 0; i < 230u; ++i) {
        chars[i].cp = 0x4E2Du;
        chars[i].advance = 30;
        chars[i].font_id = 0u;
        chars[i].glyph_id = i;
        chars[i].flags = 0u;
    }
    INK_CHECK_EQ(ink_layout_content_width(&st), 694);
    INK_CHECK_EQ(ink_layout_lines_per_page(&st), 26);
    INK_CHECK_EQ(ink_layout_break_lines(chars, 230u, &st, lines, 64u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 10); /* 694 / 30 = 23 字每行，230 / 23 = 10 行 */
    INK_CHECK_EQ(ink_layout_paginate(lines, n_lines, &st, pages, 16u, &n_pages), INK_OK);
    INK_CHECK_EQ(n_pages, 1);
    INK_CHECK_EQ(pages[0].line_count, 10);
    INK_TEST_END();

    INK_TEST_BEGIN("layout: 孤行控制与进度双锚点");
    ink_layout_style_default(&st);
    st.viewport_h = 200; /* usable = 136 → 3 行/页 */
    st.margin_y = 32;
    st.line_height = 36;
    st.para_spacing = 0;
    st.orphan_ctrl = 0u;
    for (i = 0; i < 4u; ++i) {
        lines[i].first = i;
        lines[i].count = 1u;
        lines[i].width = 30;
        lines[i].y = (int16_t)(32 + ((int16_t)i * 36));
        lines[i].flags = 0u;
    }
    lines[0].flags = (uint8_t)(INK_LINE_FLAG_PARA_FIRST | INK_LINE_FLAG_PARA_LAST);
    lines[2].flags = INK_LINE_FLAG_PARA_FIRST;
    lines[3].flags = INK_LINE_FLAG_PARA_LAST;
    INK_CHECK_EQ(ink_layout_lines_per_page(&st), 3);
    INK_CHECK_EQ(ink_layout_paginate(lines, 4u, &st, pages, 16u, &n_pages), INK_OK);
    INK_CHECK_EQ(n_pages, 2);
    INK_CHECK_EQ(pages[0].line_count, 3); /* 关掉孤行控制：满页 3 行 */
    st.orphan_ctrl = 1u;
    INK_CHECK_EQ(ink_layout_paginate(lines, 4u, &st, pages, 16u, &n_pages), INK_OK);
    INK_CHECK_EQ(n_pages, 2);
    INK_CHECK_EQ(pages[0].line_count, 2); /* 段落首行被推到下一页 */
    INK_CHECK_EQ(pages[1].line_first, 2);
    INK_CHECK_EQ(ink_layout_locate(lines, 4u, pages, n_pages, 0u, &pg, &ln, &col), INK_OK);
    INK_CHECK_EQ(pg, 0);
    INK_CHECK_EQ(ln, 0);
    INK_CHECK_EQ(col, 0);
    /* 锚点落在行范围外（页码漂移后的典型情况）→ 钳到最后一个非空行。 */
    INK_CHECK_EQ(ink_layout_locate(lines, 4u, pages, n_pages, 100u, &pg, &ln, &col), INK_OK);
    INK_CHECK_EQ(ln, 3);
    INK_CHECK_EQ(pg, 1);
    INK_CHECK_EQ(col, 1);
    INK_CHECK_EQ(ink_layout_locate(lines, 0u, pages, n_pages, 0u, &pg, &ln, &col), INK_ERR_EMPTY);
    INK_TEST_END();

    INK_TEST_BEGIN("layout: style_hash 覆盖全部排版参数");
    {
        ink_layout_style_t a;
        ink_layout_style_t b;
        uint32_t h0;
        uint32_t h1;

        ink_layout_style_default(&a);
        ink_layout_style_default(&b);
        h0 = ink_layout_style_hash(&a, "f.ttf", 24u, 0u);
        INK_CHECK_EQ(ink_layout_style_hash(&b, "f.ttf", 24u, 0u), h0);
        h1 = ink_layout_style_hash(&a, "f.ttf", 26u, 0u);
        INK_CHECK(h1 != h0); /* 字号变 → hash 变 → 自动重排 */
        h1 = ink_layout_style_hash(&a, "g.ttf", 24u, 0u);
        INK_CHECK(h1 != h0); /* 字体路径变 */
        b = a;
        b.line_height = 40;
        INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
        b = a;
        b.margin_x = 40;
        INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
        b = a;
        b.kinsoku = 0u;
        INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
        b = a;
        b.viewport_w = 600;
        INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    }
    INK_TEST_END();
}
