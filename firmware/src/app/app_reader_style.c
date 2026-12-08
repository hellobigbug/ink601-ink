/* app_reader_style.c —— 阅读设置 → 排版样式的映射与钳位（ADR-05 + ADR-20）
 *
 * 单独成文件：这一组全是「设置值 → 合法值 → 样式字段」的纯函数，
 * 没有场景状态、不碰 .inkmeta。app_reader.c 里剩下的翻页/书签/场景逻辑
 * 与排版参数的合法化规则互不相干，混在一起时两边都难读。
 */
#include "ink601/app/ink_app_reader.h"
#include "ink601/ui/ink_ui_theme.h"

uint16_t ink_reader_clamp_font_size(uint16_t want)
{
    if (want < INK_FONT_SIZE_MIN) {
        return INK_FONT_SIZE_MIN;
    }
    if (want > INK_FONT_SIZE_MAX) {
        return INK_FONT_SIZE_MAX;
    }
    return want; /* 8..128 任意整数，不吸附档位（ADR-05） */
}

uint16_t ink_reader_clamp_line_height(uint16_t want, uint16_t font_size)
{
    uint16_t lo;
    uint16_t hi;

    font_size = ink_reader_clamp_font_size(font_size);
    lo = font_size;                  /* 行盒至少要装得下字形本身 */
    hi = (uint16_t)(font_size * 2u); /* 再高就只剩几行字，页面利用率不可接受 */
    if (want == 0u) {
        return (uint16_t)(font_size + (font_size / 2u)); /* 1.5 倍是中文正文的舒适值 */
    }
    if (want < lo) {
        return lo;
    }
    if (want > hi) {
        return hi;
    }
    return want;
}

/* ---- ADR-20 钳位 ----
 * 这五个函数是 UI 滑条与排版引擎之间的唯一边界：滑条给什么值都从这里过一遍，
 * 排版引擎就可以假设「拿到的值一定在契约范围内」。 */
int16_t ink_reader_clamp_weight_adj16(int16_t want)
{
    return ink_layout_clamp_weight_adj16(want);
}

int8_t ink_reader_clamp_letter_spacing(int8_t want)
{
    return ink_layout_clamp_letter_spacing(want);
}

uint8_t ink_reader_snap_para_spacing(uint8_t want)
{
    return ink_layout_snap_para_spacing_pct(want);
}

int16_t ink_reader_clamp_indent_adj(int16_t want)
{
    return ink_layout_clamp_indent_adj(want);
}

uint8_t ink_reader_clamp_indent_chars(uint8_t want)
{
    return ink_layout_clamp_indent_chars(want);
}

/* 四边边距：独立字段优先，为 0 时回落到旧的 margin_x / margin_y。
 * 两条路径的吸附规则不同，这是刻意的：
 *   - 独立边距走 ADR-20 的 8 px 网格（连续可调，四边真的能不一样）；
 *   - 旧字段走 ADR-11 的 24/32/40/48 四档，保持既有行为与既有测试不变。
 * 用一种吸附覆盖两者，要么丢掉「四边独立」，要么把既有调用方的档位语义改掉。 */
static int16_t pick_margin(uint16_t specific, uint16_t legacy)
{
    if (specific != 0u) {
        return ink_layout_margin_snap8((int16_t)specific);
    }
    return ink_theme_margin_snap((int16_t)legacy);
}

void ink_reader_build_style(const ink_reader_settings_t *set, int16_t view_w, int16_t view_h,
                            ink_layout_style_t *out_style)
{
    if (out_style == NULL) {
        return;
    }
    ink_layout_style_default(out_style);
    if (set == NULL) {
        return;
    }
    out_style->viewport_w = view_w;
    out_style->viewport_h = view_h;
    out_style->margin_left = pick_margin(set->margin_left, set->margin_x);
    out_style->margin_right = pick_margin(set->margin_right, set->margin_x);
    out_style->margin_top = pick_margin(set->margin_top, set->margin_y);
    out_style->margin_bottom = pick_margin(set->margin_bottom, set->margin_y);
    /* 派生镜像：让只读旧字段的调用方看到与四边一致的值。 */
    out_style->margin_x =
        (int16_t)(((int32_t)out_style->margin_left + out_style->margin_right) / 2);
    out_style->margin_y =
        (int16_t)(((int32_t)out_style->margin_top + out_style->margin_bottom) / 2);
    out_style->line_height =
        (int16_t)ink_reader_clamp_line_height(set->line_height, set->font_size);
    out_style->justify = set->justify ? 1u : 0u;
    out_style->kinsoku = set->kinsoku ? 1u : 0u;
    out_style->tolerance_px = INK_KINSOKU_TOLERANCE_PX;

    /* ---- ADR-20 ---- */
    out_style->font_size = (int16_t)ink_reader_clamp_font_size(set->font_size);
    out_style->weight_adj_16 = ink_reader_clamp_weight_adj16(set->weight_adj_16);
    out_style->letter_spacing_px = ink_reader_clamp_letter_spacing(set->letter_spacing_px);
    out_style->para_spacing_pct = ink_reader_snap_para_spacing(set->para_spacing_pct);
    out_style->indent_chars = ink_reader_clamp_indent_chars(set->indent_chars);
    out_style->indent_adj_px = ink_reader_clamp_indent_adj(set->indent_adj_px);
    out_style->aa_body = set->aa_body;
    /* 段距像素值跟着 line_height 走：先定行高再算段距，顺序不能反。 */
    out_style->para_spacing = ink_layout_para_gap_px(out_style);
}
