/* test_adr20.c —— ADR-20 排版参数扩展的单元测试
 *
 * 覆盖：段距 11 档吸附、字重 / 字间距 / 缩进钳位、四边独立边距、
 * 首行缩进（仅段落首行）、字间距进入 advance、段间距插在段落之间、
 * style_hash 覆盖全部新增参数、reader 设置 → 样式映射。
 *
 * 这一组全是纯函数：吸附、钳位、判定都能脱离硬件与字体钉住行为。
 */
#include "test_framework.h"
#include "ink601/app/ink_app_reader.h"
#include "ink601/svc/ink_svc_layout.h"

/* 造「段落序列」：每段 para_len 个字，段与段之间插一个换行字符。
 * 换行必须是一个**独立的 HARD_BREAK 字符**：排版引擎按宽度断行，
 * 段落边界只有靠 HARD_BREAK 才会真的断开，光打 PARA_START/PARA_END 标记不会。 */
static uint16_t mk_paragraphs(ink_layout_char_t *c, uint16_t n_paras, uint16_t para_len,
                              int16_t adv)
{
    uint16_t i = 0u;
    uint16_t p;
    uint16_t k;

    for (p = 0u; p < n_paras; ++p) {
        for (k = 0u; k < para_len; ++k) {
            c[i].cp = 0x4E2Du;
            c[i].advance = adv;
            c[i].font_id = 0u;
            c[i].glyph_id = i;
            c[i].flags = 0u;
            if (k == 0u) {
                c[i].flags |= INK_CHAR_FLAG_PARA_START;
            }
            if (k == (uint16_t)(para_len - 1u)) {
                c[i].flags |= INK_CHAR_FLAG_PARA_END;
            }
            ++i;
        }
        if ((uint16_t)(p + 1u) < n_paras) {
            c[i].cp = 0x0Au;
            c[i].advance = 0;
            c[i].font_id = 0u;
            c[i].glyph_id = 0u;
            c[i].flags = INK_CHAR_FLAG_HARD_BREAK;
            ++i;
        }
    }
    return i;
}

void ink_test_run_adr20(void)
{
    ink_layout_style_t st;
    ink_layout_style_t b;
    ink_layout_char_t chars[64];
    ink_layout_line_t lines[32];
    int16_t xs[32];
    uint16_t n_chars = 0u;
    uint16_t n_lines = 0u;
    uint32_t h0;
    uint32_t h1;
    uint8_t i;

    INK_TEST_BEGIN("adr20: 段距 11 档吸附（非法值吸附到最近档）");
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(0u), 0);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(25u), 25); /* 中间档 */
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(100u), 100);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(7u), 5);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(12u), 10);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(18u), 20);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(22u), 20);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(28u), 30);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(45u), 40);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(60u), 50);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(90u), 100);
    INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(255u), 100);
    /* 11 档必须全在表里：遍历一遍确认没有第 12 个档。 */
    {
        static const uint8_t k_want[11] = {0u, 5u, 10u, 15u, 20u, 25u, 30u, 40u, 50u, 75u, 100u};
        for (i = 0u; i < 11u; ++i) {
            INK_CHECK_EQ(ink_layout_snap_para_spacing_pct(k_want[i]), k_want[i]);
        }
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: 字重 / 字间距 / 缩进钳位与 1/16 px 语义");
    INK_CHECK_EQ(ink_layout_clamp_weight_adj16(0), 0); /* 0 = 字体原始笔画 */
    INK_CHECK_EQ(ink_layout_clamp_weight_adj16(32), 32);   /* +2 px */
    INK_CHECK_EQ(ink_layout_clamp_weight_adj16(-32), -32); /* −2 px */
    INK_CHECK_EQ(ink_layout_clamp_weight_adj16(33), 32);
    INK_CHECK_EQ(ink_layout_clamp_weight_adj16(-33), -32);
    INK_CHECK_EQ(ink_layout_clamp_weight_adj16(1000), 32);
    INK_CHECK_EQ(INK_WEIGHT_ADJ16_PER_PX, 16); /* 1/16 px 单位 */
    INK_CHECK_EQ(ink_layout_clamp_letter_spacing(0), 0);
    INK_CHECK_EQ(ink_layout_clamp_letter_spacing(15), 15);
    INK_CHECK_EQ(ink_layout_clamp_letter_spacing(-15), -15);
    INK_CHECK_EQ(ink_layout_clamp_letter_spacing(16), 15);
    INK_CHECK_EQ(ink_layout_clamp_letter_spacing(-16), -15);
    INK_CHECK_EQ(ink_layout_clamp_indent_chars(0u), 0);
    INK_CHECK_EQ(ink_layout_clamp_indent_chars(3u), 3);
    INK_CHECK_EQ(ink_layout_clamp_indent_chars(9u), 3);
    INK_CHECK_EQ(ink_layout_clamp_indent_adj(0), 0);
    INK_CHECK_EQ(ink_layout_clamp_indent_adj(100), 100);
    INK_CHECK_EQ(ink_layout_clamp_indent_adj(-100), -100);
    INK_CHECK_EQ(ink_layout_clamp_indent_adj(101), 100);
    INK_CHECK_EQ(ink_layout_clamp_indent_adj(-101), -100);
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: 默认样式（字重 0 / 字距 0 / 段距 25% / 四边 32 / 缩进 2 字 / aa 开）");
    ink_layout_style_default(&st);
    INK_CHECK_EQ(st.weight_adj_16, 0);
    INK_CHECK_EQ(st.letter_spacing_px, 0);
    INK_CHECK_EQ(st.para_spacing_pct, 25);
    INK_CHECK_EQ(st.margin_top, 32);
    INK_CHECK_EQ(st.margin_bottom, 32);
    INK_CHECK_EQ(st.margin_left, 32);
    INK_CHECK_EQ(st.margin_right, 32);
    INK_CHECK_EQ(st.indent_chars, 2);
    INK_CHECK_EQ(st.indent_adj_px, 0);
    INK_CHECK(st.aa_body);
    INK_CHECK_EQ(ink_layout_para_gap_px(&st), 9); /* 25% × 36 / 100 */
    INK_CHECK_EQ(st.para_spacing, 9);              /* 派生镜像与真源一致 */
    /* 抗锯齿只管正文；设置面板恒为 1-bit。 */
    INK_CHECK(ink_layout_body_antialias(&st));
    INK_CHECK(!ink_layout_panel_antialias());
    st.aa_body = false;
    INK_CHECK(!ink_layout_body_antialias(&st));
    INK_CHECK(!ink_layout_panel_antialias()); /* 关掉正文开关，面板也不变 */
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: 四边边距独立（content_width 用 left + right）");
    ink_layout_style_default(&st);
    INK_CHECK_EQ(ink_layout_content_width(&st), 694); /* 758 − 32 − 32 */
    st.margin_left = 64;
    st.margin_right = 16;
    INK_CHECK_EQ(ink_layout_content_width(&st), 678); /* 758 − 64 − 16 */
    /* margin_x 不再参与计算：改它不该改变行宽。 */
    st.margin_x = 200;
    INK_CHECK_EQ(ink_layout_content_width(&st), 678);
    st.margin_top = 64;
    st.margin_bottom = 16;
    INK_CHECK_EQ(ink_layout_lines_per_page(&st), 26); /* (1024 − 80) / 36 */
    /* 8 px 网格吸附。 */
    INK_CHECK_EQ(ink_layout_margin_snap8(0), 0);
    INK_CHECK_EQ(ink_layout_margin_snap8(3), 0);
    INK_CHECK_EQ(ink_layout_margin_snap8(4), 8);
    INK_CHECK_EQ(ink_layout_margin_snap8(30), 32);
    INK_CHECK_EQ(ink_layout_margin_snap8(999), INK_MARGIN_MAX_PX);
    INK_CHECK_EQ(ink_layout_margin_snap8(-20), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: 首行缩进 = indent_chars × font_size + indent_adj_px（仅段落首行）");
    ink_layout_style_default(&st);
    st.font_size = 24;
    st.indent_chars = 2u;
    st.indent_adj_px = 0;
    INK_CHECK_EQ(ink_layout_first_line_indent_px(&st), 48);
    st.indent_chars = 0u;
    INK_CHECK_EQ(ink_layout_first_line_indent_px(&st), 0);
    st.indent_chars = 3u;
    st.indent_adj_px = -12;
    INK_CHECK_EQ(ink_layout_first_line_indent_px(&st), 60); /* 72 − 12 */
    /* 负结果钳到 0：缩进不能把行首推到版心外。 */
    st.indent_chars = 0u;
    st.indent_adj_px = -100;
    INK_CHECK_EQ(ink_layout_first_line_indent_px(&st), 0);
    /* 缩进不能吃掉整行：钳到 content_width − 1。视口收窄到 300 → 版心 236。 */
    st.viewport_w = 300;
    st.indent_chars = 3u;
    st.indent_adj_px = 100;
    st.font_size = 128;
    INK_CHECK_EQ(ink_layout_first_line_indent_px(&st), 235); /* 484 → 235 */

    /* 断行时只有段落首行带缩进。 */
    ink_layout_style_default(&st);
    st.viewport_w = 400; /* content = 336 */
    st.indent_chars = 2u;
    st.font_size = 24;
    n_chars = mk_paragraphs(chars, 5u, 8u, 24); /* 5 段 × 8 字 + 4 个换行 */
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 5);
    for (i = 0u; i < n_lines; ++i) {
        /* 每段只有一行，所以每一行都是段落首行，都带缩进。 */
        INK_CHECK_EQ(lines[i].x, 48);
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: 字间距进入 advance 计算（行宽含字距，末字字距不计入）");
    ink_layout_style_default(&st);
    st.indent_chars = 0u; /* 排除缩进干扰 */
    n_chars = mk_paragraphs(chars, 1u, 10u, 20); /* 单段 10 字，无换行 */
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 1);
    INK_CHECK_EQ(lines[0].width, 200); /* 10 × 20，字距 0 */
    st.letter_spacing_px = 5;
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    /* 10 字 × 20 + 9 个间隙 × 5 = 245；末字后面没有下一个字，字距不计。 */
    INK_CHECK_EQ(lines[0].width, 245);
    st.letter_spacing_px = -5;
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    INK_CHECK_EQ(lines[0].width, 155); /* 200 − 45 */
    /* 两端对齐也认字间距：out_x 步进 = advance + 字距 + 拉伸量。 */
    st.letter_spacing_px = 5;
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    lines[0].flags = 0u; /* 非段落末行才拉伸 */
    INK_CHECK_EQ(ink_layout_justify_spaced(chars, &lines[0], 300, 5, xs, 32u), INK_OK);
    /* extra = 300 − 245 = 55；9 个间隙 → per = 6，rem = 1（先给最前面的间隙）。 */
    INK_CHECK_EQ(xs[1] - xs[0], 20 + 5 + 6 + 1);
    INK_CHECK_EQ(ink_layout_justify_spaced(chars, &lines[0], 300, 5, xs, 4u), INK_ERR_OVERFLOW);
    /* 字间距 0 时与旧 justify 逐像素一致。 */
    INK_CHECK_EQ(ink_layout_justify(chars, &lines[0], 300, xs, 32u), INK_OK);
    INK_CHECK_EQ(xs[1] - xs[0], 20 + ((300 - 200) / 9) + 1);
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: 段间距 = pct × line_height / 100，插在段落之间");
    ink_layout_style_default(&st);
    st.viewport_w = 400;
    st.line_height = 40;
    st.para_spacing_pct = 50u;
    st.indent_chars = 0u;
    INK_CHECK_EQ(ink_layout_para_gap_px(&st), 20);
    n_chars = mk_paragraphs(chars, 4u, 4u, 24); /* 4 段 × 4 字 + 3 个换行 */
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    INK_CHECK_EQ(n_lines, 4);
    INK_CHECK_EQ(lines[0].y, 32);  /* margin_top */
    INK_CHECK_EQ(lines[1].y, 92);  /* 32 + 40 + 20（第一段之后插一个段距） */
    INK_CHECK_EQ(lines[2].y, 152);
    INK_CHECK_EQ(lines[3].y, 212);
    st.para_spacing_pct = 0u;
    INK_CHECK_EQ(ink_layout_break_lines(chars, n_chars, &st, lines, 32u, &n_lines), INK_OK);
    INK_CHECK_EQ(lines[1].y, 72); /* 段距 0 → 行紧挨着 */
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: style_hash 覆盖全部新增参数（任一变化触发重排）");
    ink_layout_style_default(&st);
    h0 = ink_layout_style_hash(&st, "f.ttf", 24u, 0u);
    b = st;
    INK_CHECK_EQ(ink_layout_style_hash(&b, "f.ttf", 24u, 0u), h0);
    b = st;
    b.weight_adj_16 = 8;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.letter_spacing_px = 2;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.para_spacing_pct = 40u;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.margin_top = 48;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.margin_bottom = 48;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.margin_left = 48;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.margin_right = 48;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.indent_chars = 0u;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.indent_adj_px = 5;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    b = st;
    b.aa_body = false;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    /* 旧字段仍然进哈希：只改 margin_x 的既有调用方也必须触发重排。 */
    b = st;
    b.margin_x = 40;
    INK_CHECK(ink_layout_style_hash(&b, "f.ttf", 24u, 0u) != h0);
    h1 = ink_layout_style_hash(&st, "f.ttf", 26u, 0u);
    INK_CHECK(h1 != h0);
    INK_TEST_END();

    INK_TEST_BEGIN("adr20: reader 设置钳位 + build_style 映射");
    {
        ink_reader_settings_t set;
        ink_layout_style_t s;

        INK_CHECK_EQ(ink_reader_clamp_weight_adj16(999), 32);
        INK_CHECK_EQ(ink_reader_clamp_weight_adj16(-999), -32);
        INK_CHECK_EQ(ink_reader_clamp_letter_spacing(99), 15);
        INK_CHECK_EQ(ink_reader_clamp_letter_spacing(-99), -15);
        INK_CHECK_EQ(ink_reader_snap_para_spacing(33u), 30);
        INK_CHECK_EQ(ink_reader_clamp_indent_adj(500), 100);
        INK_CHECK_EQ(ink_reader_clamp_indent_adj(-500), -100);
        INK_CHECK_EQ(ink_reader_clamp_indent_chars(7u), 3);

        ink_mem_set(&set, 0, sizeof(set));
        set.font_size = 24u;
        set.line_height = 40u;
        set.margin_x = 32u;
        set.margin_y = 32u;
        set.weight_adj_16 = 999;    /* 越界 → 32 */
        set.letter_spacing_px = 99; /* 越界 → 15 */
        set.para_spacing_pct = 33u; /* 吸附 → 30 */
        set.indent_chars = 7u;      /* 越界 → 3 */
        set.indent_adj_px = 500;    /* 越界 → 100 */
        set.aa_body = true;
        ink_reader_build_style(&set, 758, 1024, &s);
        INK_CHECK_EQ(s.weight_adj_16, 32);
        INK_CHECK_EQ(s.letter_spacing_px, 15);
        INK_CHECK_EQ(s.para_spacing_pct, 30);
        INK_CHECK_EQ(s.indent_chars, 3);
        INK_CHECK_EQ(s.indent_adj_px, 100);
        INK_CHECK(s.aa_body);
        INK_CHECK_EQ(s.font_size, 24);
        INK_CHECK_EQ(s.para_spacing, 12); /* 30% × 40 */
        /* 独立边距优先于旧字段，且走 ADR-20 的 8 px 网格。 */
        set.margin_left = 64u;
        set.margin_right = 16u;
        ink_reader_build_style(&set, 758, 1024, &s);
        INK_CHECK_EQ(s.margin_left, 64);
        INK_CHECK_EQ(s.margin_right, 16);
        INK_CHECK_EQ(ink_layout_content_width(&s), 678);
        /* 为 0 时回落旧字段（走 ADR-11 的 24/32/40/48 四档）。 */
        set.margin_left = 0u;
        set.margin_right = 0u;
        ink_reader_build_style(&set, 758, 1024, &s);
        INK_CHECK_EQ(s.margin_left, 32);
        INK_CHECK_EQ(s.margin_right, 32);
        /* NULL 设置 = 纯默认。 */
        ink_reader_build_style(NULL, 758, 1024, &s);
        INK_CHECK_EQ(s.weight_adj_16, 0);
        INK_CHECK_EQ(s.para_spacing_pct, 25);
    }
    INK_TEST_END();
}
