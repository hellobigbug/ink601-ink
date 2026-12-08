/* svc_layout_style.c —— 排版样式：默认值、几何换算、钳位与缓存指纹（ADR-05 + ADR-20）
 *
 * 单独成文件而不是塞进 svc_layout.c：这一组函数全是「参数 → 参数」的纯函数，
 * 没有一个字形、没有一行断行；而 svc_layout.c 是断行/分页算法本体。
 * 混在一起时「改一个字距吸附规则」要在 500 行算法里翻，改算法时又要小心别碰吸附表。
 */
#include "ink601/svc/ink_svc_layout.h"
#include "ink601/svc/ink_svc_crc.h"

/* ADR-20 的 11 个段距档位。表驱动而不是 if 链：吸附规则「找最近档」在表上
 * 是一次线性扫描，规则本身也一目了然，改档位时不会漏掉分支。 */
static const uint8_t k_para_pct[INK_PARA_SPACING_STEPS] = {0u,  5u,  10u, 15u, 20u, 25u,
                                                           30u, 40u, 50u, 75u, 100u};

uint8_t ink_layout_snap_para_spacing_pct(uint8_t want)
{
    uint8_t best = k_para_pct[0];
    uint16_t best_d = 0xFFFFu;
    uint8_t i;

    for (i = 0u; i < (uint8_t)INK_PARA_SPACING_STEPS; ++i) {
        uint16_t d = (uint16_t)((want > k_para_pct[i]) ? (want - k_para_pct[i])
                                                       : (k_para_pct[i] - want));
        /* 严格小于：平局时保留先遇到的（较小）档位。 */
        if (d < best_d) {
            best_d = d;
            best = k_para_pct[i];
        }
    }
    return best;
}

int16_t ink_layout_para_gap_px(const ink_layout_style_t *st)
{
    int32_t v;

    if ((st == NULL) || (st->line_height <= 0)) {
        return 0;
    }
    v = ((int32_t)st->para_spacing_pct * (int32_t)st->line_height) / 100;
    if (v > 32767) {
        v = 32767;
    }
    return (int16_t)v;
}

int16_t ink_layout_margin_snap8(int16_t want)
{
    int32_t v = want;

    if (v < INK_MARGIN_MIN_PX) {
        v = INK_MARGIN_MIN_PX;
    }
    if (v > INK_MARGIN_MAX_PX) {
        v = INK_MARGIN_MAX_PX;
    }
    /* 四舍五入到 8 px 网格；+4 让 4 落向 8（偏大），与 UI 滑条的步进方向一致。 */
    v = ((v + (INK_MARGIN_STEP_PX / 2)) / INK_MARGIN_STEP_PX) * INK_MARGIN_STEP_PX;
    if (v > INK_MARGIN_MAX_PX) {
        v = INK_MARGIN_MAX_PX;
    }
    return (int16_t)v;
}

int16_t ink_layout_clamp_weight_adj16(int16_t want)
{
    return (int16_t)INK_CLAMP(want, INK_WEIGHT_ADJ16_MIN, INK_WEIGHT_ADJ16_MAX);
}

int8_t ink_layout_clamp_letter_spacing(int8_t want)
{
    return (int8_t)INK_CLAMP(want, INK_LETTER_SPACING_MIN, INK_LETTER_SPACING_MAX);
}

uint8_t ink_layout_clamp_indent_chars(uint8_t want)
{
    return (want > INK_INDENT_CHARS_MAX) ? (uint8_t)INK_INDENT_CHARS_MAX : want;
}

int16_t ink_layout_clamp_indent_adj(int16_t want)
{
    return (int16_t)INK_CLAMP(want, INK_INDENT_ADJ_MIN, INK_INDENT_ADJ_MAX);
}

int16_t ink_layout_first_line_indent_px(const ink_layout_style_t *st)
{
    int32_t v;
    int32_t max_w;

    if (st == NULL) {
        return 0;
    }
    v = ((int32_t)ink_layout_clamp_indent_chars(st->indent_chars) * (int32_t)st->font_size) +
        (int32_t)ink_layout_clamp_indent_adj(st->indent_adj_px);
    if (v < 0) {
        v = 0; /* 负缩进会把行首推到版心外，比不缩进更糟 */
    }
    /* 留出至少 1 px 的行宽，否则这一行一个字符都放不下。 */
    max_w = (int32_t)ink_layout_content_width(st) - 1;
    if ((max_w > 0) && (v > max_w)) {
        v = max_w;
    }
    return (int16_t)v;
}

bool ink_layout_body_antialias(const ink_layout_style_t *st)
{
    return (st != NULL) && st->aa_body;
}

bool ink_layout_panel_antialias(void)
{
    /* 设置面板文字恒为 1-bit：面板是「读参数」的地方，
     * 它的可读性不能跟着正文开关漂移（ADR-20）。 */
    return false;
}

void ink_layout_style_default(ink_layout_style_t *st)
{
    if (st == NULL) {
        return;
    }
    st->viewport_w = INK_HW_PANEL_VISIBLE_W;
    st->viewport_h = INK_HW_PANEL_VISIBLE_H;
    st->margin_x = INK_UI_MARGIN_DEFAULT;
    st->margin_y = INK_UI_MARGIN_DEFAULT;
    st->line_height = 36;
    st->justify = 1;
    st->kinsoku = 1;
    st->orphan_ctrl = 1;
    st->tolerance_px = INK_KINSOKU_TOLERANCE_PX;

    /* ADR-20 默认：字重 0、字间距 0、段距 25%、四边 32、缩进 2 字、微调 0、抗锯齿开。 */
    st->font_size = 24;
    st->weight_adj_16 = 0;
    st->letter_spacing_px = 0;
    st->para_spacing_pct = INK_PARA_SPACING_DEFAULT_PCT;
    st->margin_top = INK_UI_MARGIN_DEFAULT;
    st->margin_bottom = INK_UI_MARGIN_DEFAULT;
    st->margin_left = INK_UI_MARGIN_DEFAULT;
    st->margin_right = INK_UI_MARGIN_DEFAULT;
    st->indent_chars = 2u;
    st->indent_adj_px = 0;
    st->aa_body = true;
    st->para_spacing = ink_layout_para_gap_px(st); /* 派生镜像：25% × 36 = 9 px */
}

int16_t ink_layout_content_width(const ink_layout_style_t *st)
{
    int32_t w;

    if (st == NULL) {
        return 0;
    }
    /* ADR-20：行宽由左 + 右两条边距决定，不再是单一 margin_x。
     * margin_x 仍留在结构里做派生镜像，但不再参与计算 ——
     * 否则「左右独立」就只是 UI 上的假象。 */
    w = (int32_t)st->viewport_w - ((int32_t)st->margin_left + (int32_t)st->margin_right);
    return (w > 0) ? (int16_t)w : 0;
}

int16_t ink_layout_lines_per_page(const ink_layout_style_t *st)
{
    int32_t h;

    if ((st == NULL) || (st->line_height <= 0)) {
        return 0;
    }
    h = (int32_t)st->viewport_h - ((int32_t)st->margin_top + (int32_t)st->margin_bottom);
    if (h <= 0) {
        return 0;
    }
    return (int16_t)(h / st->line_height);
}

static void put_u16(uint8_t *buf, size_t *n, uint16_t v)
{
    buf[(*n)++] = (uint8_t)(v & 0xFFu);
    buf[(*n)++] = (uint8_t)((v >> 8) & 0xFFu);
}

uint32_t ink_layout_style_hash(const ink_layout_style_t *st, const char *font_path,
                               uint16_t font_size, uint8_t hyphenation)
{
    uint8_t buf[64];
    size_t n = 0;
    uint32_t crc;

    if (st == NULL) {
        return 0;
    }
    /* 参与哈希的参数必须与契约逐项对应：font_path、font_size、line_height、
     * 四边边距、justify、hyphenation、kinsoku、viewport_w、viewport_h，
     * 以及 ADR-20 的字重微调 / 字间距 / 段距档 / 首行缩进 / 缩进微调 / 正文抗锯齿。
     * 少一项就会出现「改了参数却不重排」这类最难复现的 bug。
     * margin_x / margin_y 也一起进哈希：既有调用方可能只改旧字段，
     * 把它们算进去能让「改旧字段也重排」继续成立。 */
    put_u16(buf, &n, (uint16_t)st->viewport_w);
    put_u16(buf, &n, (uint16_t)st->viewport_h);
    put_u16(buf, &n, (uint16_t)st->margin_x);
    put_u16(buf, &n, (uint16_t)st->margin_y);
    put_u16(buf, &n, (uint16_t)st->line_height);
    put_u16(buf, &n, (uint16_t)st->para_spacing);
    put_u16(buf, &n, (uint16_t)st->tolerance_px);
    buf[n++] = st->justify;
    buf[n++] = st->kinsoku;
    buf[n++] = st->orphan_ctrl;
    buf[n++] = hyphenation;
    put_u16(buf, &n, font_size);

    /* ---- ADR-20 ---- */
    put_u16(buf, &n, (uint16_t)st->font_size);
    put_u16(buf, &n, (uint16_t)st->weight_adj_16);
    buf[n++] = (uint8_t)st->letter_spacing_px;
    buf[n++] = st->para_spacing_pct;
    put_u16(buf, &n, (uint16_t)st->margin_top);
    put_u16(buf, &n, (uint16_t)st->margin_bottom);
    put_u16(buf, &n, (uint16_t)st->margin_left);
    put_u16(buf, &n, (uint16_t)st->margin_right);
    buf[n++] = st->indent_chars;
    put_u16(buf, &n, (uint16_t)st->indent_adj_px);
    buf[n++] = st->aa_body ? 1u : 0u;

    crc = ink_crc32_update(INK_CRC32_INIT, buf, n);
    if (font_path != NULL) {
        crc = ink_crc32_update(crc, font_path, ink_str_len(font_path));
    }
    return crc;
}
