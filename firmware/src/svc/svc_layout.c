/* svc_layout.c —— 断行、禁则、两端对齐、分页（ADR-05）
 *
 * 断行算法（贪心 + 回退）：
 *   1. 逐字符累加 advance，直到「再放一个字就超宽」为止；
 *   2. 超宽判定用 max_w + tolerance（契约的 20 px 超宽容差），也就是允许行尾标点悬挂；
 *   3. 记录沿途所有「合法断点」（可断 + 满足禁则），需要断行时回退到最近的合法断点；
 *   4. 回退后重新累加行宽 —— 契约明确要求「把行宽回退」；
 *   5. 一个合法断点都没有时强制断（宁可违反禁则，也绝不死循环）。
 */
#include "ink601/svc/ink_svc_layout.h"
#include "ink601/svc/ink_svc_text.h"
#include "ink601/svc/ink_svc_crc.h"

/* 位置 pos 能否作为断点（行 = [line_start, pos)，下一行从 pos 开始）。 */
static bool break_allowed_at(const ink_layout_char_t *chars, uint16_t n, uint16_t pos,
                             uint8_t kinsoku)
{
    if ((pos == 0u) || (pos >= n)) {
        return true;
    }
    /* 拉丁词内部不能断 —— 这条比禁则更基础，先判。 */
    if (!ink_is_breakable_between(chars[pos - 1u].cp, chars[pos].cp)) {
        return false;
    }
    if (kinsoku == 0u) {
        return true;
    }
    if (ink_kinsoku_no_line_start(chars[pos].cp)) {
        return false;
    }
    if (ink_kinsoku_no_line_end(chars[pos - 1u].cp)) {
        return false;
    }
    return true;
}

ink_err_t ink_layout_break_lines(const ink_layout_char_t *chars, uint16_t n,
                                 const ink_layout_style_t *st, ink_layout_line_t *lines,
                                 uint16_t max_lines, uint16_t *out_lines)
{
    int32_t max_w;
    int32_t tol;
    int32_t ls;
    int32_t para_gap;
    uint16_t line_start = 0;
    uint16_t lc = 0;
    uint16_t para_done = 0;

    if ((chars == NULL) || (st == NULL) || (lines == NULL) || (out_lines == NULL)) {
        return INK_ERR_ARG;
    }
    if (n == 0u) {
        *out_lines = 0;
        return INK_OK;
    }
    max_w = (int32_t)ink_layout_content_width(st);
    /* 关掉禁则就没有悬挂标点，超宽容差也随之失效。 */
    tol = (st->kinsoku != 0u) ? (int32_t)st->tolerance_px : 0;
    /* 字间距参与 advance（ADR-20）：字距是「字与字之间」的量，
     * 所以行宽要把最末一个字的字距扣掉，否则每行都白白多占一个字距。 */
    ls = (int32_t)ink_layout_clamp_letter_spacing(st->letter_spacing_px);
    /* 段距真源是 para_spacing_pct，para_spacing 只是它的派生镜像。 */
    para_gap = (int32_t)ink_layout_para_gap_px(st);

    while (line_start < n) {
        int32_t width = 0;
        int32_t line_max;
        uint16_t i = line_start;
        uint16_t last_ok = 0;
        uint16_t end;
        uint16_t k;
        uint8_t fl = 0;
        int16_t indent = 0;
        bool have_ok = false;
        bool hard = false;

        if (lc >= max_lines) {
            return INK_ERR_OVERFLOW;
        }

        /* 缩进只作用于段落首行：靠 INK_CHAR_FLAG_PARA_START 判定，而不是
         * 「行号 == 0」。文本解析器给每个段落首字符打了这个标记，
         * 没打标记的字符序列（测试里的裸 advance 表）自然就没有缩进。 */
        if ((chars[line_start].flags & INK_CHAR_FLAG_PARA_START) != 0u) {
            indent = ink_layout_first_line_indent_px(st);
        }
        line_max = max_w - (int32_t)indent;
        if (line_max < 0) {
            line_max = 0;
        }

        while (i < n) {
            const ink_layout_char_t *c = &chars[i];
            if ((c->flags & INK_CHAR_FLAG_HARD_BREAK) != 0u) {
                hard = true;
                break;
            }
            /* 至少放一个字符：单个超宽字符（比如超长英文单词）也必须能独占一行。 */
            if ((i > line_start) && ((width + (int32_t)c->advance + ls) > (line_max + tol))) {
                break;
            }
            width += (int32_t)c->advance + ls;
            ++i;
            if ((i < n) && ((chars[i].flags & INK_CHAR_FLAG_HARD_BREAK) == 0u)) {
                if (break_allowed_at(chars, n, i, st->kinsoku)) {
                    last_ok = i;
                    have_ok = true;
                }
            }
        }

        if (i >= n) {
            end = n;
        } else if (hard) {
            end = i;
        } else if (have_ok && (last_ok > line_start)) {
            end = last_ok;
        } else {
            end = i; /* 无合法断点：强制断 */
        }

        width = 0;
        for (k = line_start; k < end; ++k) {
            width += (int32_t)chars[k].advance + ls;
        }
        /* 末字后面没有「下一个字」，把它的字距退掉。 */
        if (end > line_start) {
            width -= ls;
        }
        if (width < 0) {
            width = 0; /* 负字距把行宽压成负数没有意义，按 0 记账 */
        }

        if (end > line_start) {
            if ((chars[line_start].flags & INK_CHAR_FLAG_PARA_START) != 0u) {
                fl |= INK_LINE_FLAG_PARA_FIRST;
            }
            if ((chars[end - 1u].flags & INK_CHAR_FLAG_PARA_END) != 0u) {
                fl |= INK_LINE_FLAG_PARA_LAST;
            }
        } else {
            /* 空行本身就是段落分隔（连续两个换行）。 */
            fl = (uint8_t)(INK_LINE_FLAG_PARA_FIRST | INK_LINE_FLAG_PARA_LAST);
        }
        if (hard) {
            fl |= INK_LINE_FLAG_PARA_LAST;
        }

        lines[lc].first = line_start;
        lines[lc].count = (uint16_t)(end - line_start);
        lines[lc].width = (int16_t)((width > 32767) ? 32767 : width);
        lines[lc].x = indent;
        lines[lc].y = (int16_t)((int32_t)st->margin_top + ((int32_t)lc * (int32_t)st->line_height) +
                                ((int32_t)para_done * para_gap));
        lines[lc].flags = fl;
        if ((fl & INK_LINE_FLAG_PARA_LAST) != 0u) {
            ++para_done;
        }
        ++lc;

        line_start = (hard && (end == i)) ? (uint16_t)(i + 1u) : end;
    }

    *out_lines = lc;
    return INK_OK;
}

static bool gap_ok(const ink_layout_char_t *a, const ink_layout_char_t *b)
{
    return ink_is_breakable_between(a->cp, b->cp);
}

ink_err_t ink_layout_justify_spaced(const ink_layout_char_t *chars, const ink_layout_line_t *line,
                                    int16_t target_w, int8_t letter_spacing_px, int16_t *out_x,
                                    uint16_t max_chars)
{
    uint16_t i;
    uint16_t gaps = 0;
    uint16_t g = 0;
    int32_t ls = (int32_t)letter_spacing_px;
    int32_t width = 0;
    int32_t extra;
    int32_t per;
    int32_t rem;
    int32_t x = 0;

    if ((chars == NULL) || (line == NULL) || (out_x == NULL)) {
        return INK_ERR_ARG;
    }
    if (line->count > max_chars) {
        return INK_ERR_OVERFLOW;
    }

    for (i = 0; i < line->count; ++i) {
        const ink_layout_char_t *cur = &chars[line->first + i];
        width += (int32_t)cur->advance;
        if ((i + 1u) < line->count) {
            width += ls;
            if (gap_ok(cur, &chars[line->first + i + 1u])) {
                ++gaps;
            }
        }
    }

    /* 段落末行不拉伸：否则最后一行会被拉成稀疏的一行，比左对齐还难看。 */
    if ((line->flags & INK_LINE_FLAG_PARA_LAST) != 0u) {
        extra = 0;
    } else {
        extra = (int32_t)target_w - width;
        if (extra < 0) {
            extra = 0;
        }
    }
    per = (gaps > 0u) ? (extra / (int32_t)gaps) : 0;
    rem = (gaps > 0u) ? (extra % (int32_t)gaps) : 0;

    for (i = 0; i < line->count; ++i) {
        const ink_layout_char_t *cur = &chars[line->first + i];
        out_x[i] = (int16_t)((x > 32767) ? 32767 : x);
        x += (int32_t)cur->advance;
        if ((i + 1u) < line->count) {
            x += ls; /* 字距是硬间距，不参与拉伸 */
            if (gap_ok(cur, &chars[line->first + i + 1u])) {
                x += per;
                if ((int32_t)g < rem) {
                    ++x; /* 余数逐个分给前面的间隙，避免累计误差 */
                }
                ++g;
            }
        }
    }
    return INK_OK;
}

ink_err_t ink_layout_justify(const ink_layout_char_t *chars, const ink_layout_line_t *line,
                             int16_t target_w, int16_t *out_x, uint16_t max_chars)
{
    /* 原签名保持不变：字间距为 0 时行为与旧实现逐像素一致。 */
    return ink_layout_justify_spaced(chars, line, target_w, 0, out_x, max_chars);
}

ink_err_t ink_layout_paginate(const ink_layout_line_t *lines, uint16_t n_lines,
                              const ink_layout_style_t *st, ink_layout_page_t *pages,
                              uint16_t max_pages, uint16_t *out_pages)
{
    int32_t usable_h;
    uint16_t p = 0;
    uint16_t i = 0;

    if ((lines == NULL) || (st == NULL) || (pages == NULL) || (out_pages == NULL)) {
        return INK_ERR_ARG;
    }
    /* ADR-20：可用高度由上 + 下两条边距决定。 */
    usable_h = (int32_t)st->viewport_h - ((int32_t)st->margin_top + (int32_t)st->margin_bottom);
    if (usable_h <= 0) {
        return INK_ERR_ARG;
    }

    while (i < n_lines) {
        uint16_t first = i;
        uint16_t cnt = 0;
        int32_t top;

        if (p >= max_pages) {
            return INK_ERR_OVERFLOW;
        }
        top = (int32_t)lines[i].y;
        while ((i < n_lines) &&
               ((((int32_t)lines[i].y - top) + (int32_t)st->line_height) <= usable_h)) {
            ++i;
            ++cnt;
        }
        if (cnt == 0u) {
            ++i;
            cnt = 1u; /* 单行高度超过可用高度时也要前进，避免死循环 */
        }

        if ((st->orphan_ctrl != 0u) && (cnt > 1u)) {
            uint16_t last = (uint16_t)(first + cnt - 1u);
            bool last_is_para_first = ((lines[last].flags & INK_LINE_FLAG_PARA_FIRST) != 0u) &&
                                      ((lines[last].flags & INK_LINE_FLAG_PARA_LAST) == 0u);
            bool next_is_widow = (i < n_lines) &&
                                 ((lines[i].flags & INK_LINE_FLAG_PARA_LAST) != 0u) &&
                                 ((lines[i].flags & INK_LINE_FLAG_PARA_FIRST) == 0u);
            if (last_is_para_first) {
                /* 孤行：段落首行单独留在页尾 → 整行推到下一页 */
                i = last;
                cnt = (uint16_t)(cnt - 1u);
            } else if (next_is_widow) {
                /* 寡行：段落末行单独出现在下一页页首 → 把本页最后一行也推下去 */
                i = (uint16_t)(i - 1u);
                cnt = (uint16_t)(cnt - 1u);
            }
        }

        pages[p].line_first = first;
        pages[p].line_count = cnt;
        pages[p].height =
            (int16_t)(((int32_t)lines[first + cnt - 1u].y - top) + (int32_t)st->line_height);
        ++p;
    }

    *out_pages = p;
    return INK_OK;
}

ink_err_t ink_layout_locate(const ink_layout_line_t *lines, uint16_t n_lines,
                            const ink_layout_page_t *pages, uint16_t n_pages, uint32_t char_index,
                            uint16_t *out_page, uint16_t *out_line, uint16_t *out_col)
{
    uint16_t l;
    uint16_t p;
    bool found = false;

    if ((lines == NULL) || (out_page == NULL) || (out_line == NULL) || (out_col == NULL)) {
        return INK_ERR_ARG;
    }
    if (n_lines == 0u) {
        return INK_ERR_EMPTY;
    }

    for (l = 0; l < n_lines; ++l) {
        uint32_t f = (uint32_t)lines[l].first;
        uint32_t c = (uint32_t)lines[l].count;
        if ((char_index >= f) && (char_index < (f + c))) {
            found = true;
            break;
        }
    }
    if (!found) {
        /* 进度页码漂移后的典型情况：锚点落在行范围之外，钳到最后一个非空行。 */
        l = (uint16_t)(n_lines - 1u);
        while ((l > 0u) && (lines[l].count == 0u)) {
            --l;
        }
    }

    *out_line = l;
    if (char_index >= (uint32_t)lines[l].first) {
        *out_col = (uint16_t)(char_index - (uint32_t)lines[l].first);
    } else {
        *out_col = 0u;
    }
    if (*out_col > lines[l].count) {
        *out_col = lines[l].count;
    }

    *out_page = 0u;
    if (pages != NULL) {
        for (p = 0; p < n_pages; ++p) {
            uint32_t pf = (uint32_t)pages[p].line_first;
            uint32_t pc = (uint32_t)pages[p].line_count;
            if (((uint32_t)l >= pf) && ((uint32_t)l < (pf + pc))) {
                *out_page = p;
                break;
            }
        }
    }
    return INK_OK;
}
