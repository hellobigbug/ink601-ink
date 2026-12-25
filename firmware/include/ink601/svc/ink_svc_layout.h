/* ink_svc_layout.h —— 断行、对齐、分页（ADR-05）
 *
 * 输入刻意做成「字符序列 + 每字符 advance」，不依赖真实字体：
 * 这样断行/禁则/孤行控制这些最容易出错的逻辑可以在主机上用固定 advance 表
 * 完整单测，目标上只是把 advance 换成 FreeType 的结果。
 */
#ifndef INK601_SVC_INK_SVC_LAYOUT_H
#define INK601_SVC_INK_SVC_LAYOUT_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

#define INK_CHAR_FLAG_PARA_START (1u << 0) /* 段落首字符（前面是换行或文首） */
#define INK_CHAR_FLAG_PARA_END (1u << 1)   /* 段落末字符 */
#define INK_CHAR_FLAG_HARD_BREAK (1u << 2) /* 强制换行（\n） */
#define INK_CHAR_FLAG_WIDE (1u << 3)       /* 宽字符，可在其前后自由断行 */

typedef struct {
    uint32_t cp;
    int16_t advance;  /* 像素 advance（>=0） */
    uint16_t font_id; /* 缺字回退时可能与默认字体不同 */
    uint32_t glyph_id;
    uint8_t flags;
} ink_layout_char_t;

#define INK_LINE_FLAG_PARA_FIRST (1u << 0)
#define INK_LINE_FLAG_PARA_LAST (1u << 1)

typedef struct {
    uint16_t first; /* 首个字符下标 */
    uint16_t count; /* 字符数 */
    int16_t width;  /* 行宽（像素） */
    int16_t y;      /* 行盒顶部 y */
    int16_t x;      /* 行首 x 偏移：段落首行 = 缩进，其余 = 0（ADR-20） */
    uint8_t flags;
} ink_layout_line_t;

typedef struct {
    uint16_t line_first;
    uint16_t line_count;
    int16_t height;
} ink_layout_page_t;

typedef struct {
    int16_t viewport_w;
    int16_t viewport_h;
    /* 旧字段：单值边距与像素段距。保留是为了不破坏既有调用方与既有测试，
     * 但它们现在是**派生镜像** —— 真正的真源是下面四边边距与 para_spacing_pct。 */
    int16_t margin_x;
    int16_t margin_y;
    int16_t line_height;  /* 行盒高度（含 leading） */
    int16_t para_spacing; /* 段间距（像素）= para_spacing_pct × line_height / 100 的镜像 */
    uint8_t justify;      /* 0 = 左对齐，1 = 两端对齐 */
    uint8_t kinsoku;      /* 禁则开关 */
    uint8_t orphan_ctrl;  /* 孤行/寡行控制 */
    int16_t tolerance_px; /* 超宽容差，默认 20 px */

    /* ---- ADR-20 排版参数扩展：全部参与 style_hash，任一变化即触发重排 ---- */
    int16_t font_size;        /* 字号镜像：缩进要靠它算，不改 style_hash 的既有入参 */
    int16_t weight_adj_16;    /* 字重微调，1/16 px，−32..+32；0 = 字体原始笔画 */
    int8_t letter_spacing_px; /* 字间距，−15..+15 px，0 居中 */
    uint8_t para_spacing_pct; /* 段距，11 档：0/5/10/15/20/25/30/40/50/75/100 */
    int16_t margin_top;       /* 四边独立边距，步长 8 px */
    int16_t margin_bottom;
    int16_t margin_left;
    int16_t margin_right;
    uint8_t indent_chars;  /* 首行缩进基础档 0..3（无/1/2/3 字） */
    int16_t indent_adj_px; /* 缩进微调，−100..+100 px */
    bool aa_body;          /* 正文抗锯齿开关；设置面板文字不受它影响 */
} ink_layout_style_t;

/* 排版缓存键：任一参数变化 → hash 变 → 自动重排（ADR-05 + ADR-20）。
 * 覆盖 font_path / font_size / line_height / 四边边距 / justify / hyphenation /
 * kinsoku / viewport_w / viewport_h，以及 ADR-20 的字重微调、字间距、段距档、
 * 首行缩进与缩进微调、正文抗锯齿开关。 */
uint32_t ink_layout_style_hash(const ink_layout_style_t *st, const char *font_path,
                               uint16_t font_size, uint8_t hyphenation);

void ink_layout_style_default(ink_layout_style_t *st);

/* ---- ADR-20 纯函数：全部可单测 ---- */

/* 段距吸附：只允许 0/5/10/15/20/25/30/40/50/75/100，非法值吸附到最近档。
 * 平局时偏向较小档（少留白比多留白更保守）。 */
uint8_t ink_layout_snap_para_spacing_pct(uint8_t want);
/* 段距像素值 = pct × line_height / 100（向下取整）。 */
int16_t ink_layout_para_gap_px(const ink_layout_style_t *st);

/* 页边距吸附到 8 px 网格并钳到 [0,128]。 */
int16_t ink_layout_margin_snap8(int16_t want);
int16_t ink_layout_clamp_weight_adj16(int16_t want);
int8_t ink_layout_clamp_letter_spacing(int8_t want);
uint8_t ink_layout_clamp_indent_chars(uint8_t want);
int16_t ink_layout_clamp_indent_adj(int16_t want);

/* 段落首行起始 x 偏移 = indent_chars × font_size + indent_adj_px。
 * 结果钳到 [0, content_width-1]：缩进把整行挤出行框比不缩进更糟。 */
int16_t ink_layout_first_line_indent_px(const ink_layout_style_t *st);

/* 正文抗锯齿判定。只有正文受 aa_body 控制；
 * 设置面板文字恒为 1-bit —— 面板文字的可读性不能随正文开关漂移（ADR-20）。 */
bool ink_layout_body_antialias(const ink_layout_style_t *st);
bool ink_layout_panel_antialias(void);

/* 可用行宽 / 可用行数。行宽用 margin_left + margin_right（ADR-20），
 * 行数用 margin_top + margin_bottom。 */
int16_t ink_layout_content_width(const ink_layout_style_t *st);
int16_t ink_layout_lines_per_page(const ink_layout_style_t *st);

/* 断行。输出 lines（行首下标 + 字符数 + 行宽 + flags），返回行数。
 * 禁则处理：量下一字符宽，允许超宽 tolerance_px；超限则回退到上一断点。 */
ink_err_t ink_layout_break_lines(const ink_layout_char_t *chars, uint16_t n,
                                 const ink_layout_style_t *st, ink_layout_line_t *lines,
                                 uint16_t max_lines, uint16_t *out_lines);

/* 两端对齐：把额外空白平均分配到可伸缩间隙（宽字符之间、词间空白）。
 * 返回每个间隙的补偿像素（out_x[i] 为第 i 个字符的起始 x）。
 * 末行（段落最后一行）不拉伸 —— 这是排版常识，否则最后一行会拉成稀疏的一行。
 * 本函数是 letter_spacing_px = 0 的特例，保留原签名以不破坏既有调用方。 */
ink_err_t ink_layout_justify(const ink_layout_char_t *chars, const ink_layout_line_t *line,
                             int16_t target_w, int16_t *out_x, uint16_t max_chars);

/* 带字间距的两端对齐（ADR-20）：字符步进 = advance + letter_spacing_px。
 * target_w 已经扣掉段落首行缩进（调用方传 content_width - line->x）。 */
ink_err_t ink_layout_justify_spaced(const ink_layout_char_t *chars, const ink_layout_line_t *line,
                                    int16_t target_w, int8_t letter_spacing_px, int16_t *out_x,
                                    uint16_t max_chars);

/* 分页：按页高切行，含孤行/寡行控制。
 *   孤行（orphan）：段落首行单独留在页尾 → 推到下一页
 *   寡行（widow）：段落末行单独出现在页首 → 把上一页末行一起推下去 */
ink_err_t ink_layout_paginate(const ink_layout_line_t *lines, uint16_t n_lines,
                             const ink_layout_style_t *st, ink_layout_page_t *pages,
                             uint16_t max_pages, uint16_t *out_pages);

/* 进度锚点（双锚点）：给定字符下标，反查它落在哪一页哪一行哪一列。
 * 页码漂移时用行锚点修正（ADR-05 / docs/08）。 */
ink_err_t ink_layout_locate(const ink_layout_line_t *lines, uint16_t n_lines,
                            const ink_layout_page_t *pages, uint16_t n_pages, uint32_t char_index,
                            uint16_t *out_page, uint16_t *out_line, uint16_t *out_col);

#endif /* INK601_SVC_INK_SVC_LAYOUT_H */
