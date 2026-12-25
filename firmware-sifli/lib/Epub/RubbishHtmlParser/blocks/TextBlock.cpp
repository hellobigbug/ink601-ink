#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include "TextBlock.h"
#ifndef UNIT_TEST
#include <rtdbg.h>
#else
#define LOG_I(args...)
#define LOG_E(args...)
#define LOG_D(args...)
#define LOG_W(args...)
#endif

static const char *TAG = "TextBlock";

typedef struct {
  uint8_t mask;    /* char data will be bitwise AND with this */
  uint8_t lead;    /* start bytes of current char in utf-8 encoded character */
  uint32_t beg;    /* beginning of codepoint range */
  uint32_t end;    /* end of codepoint range */
  int bits_stored; /* the number of bits from the codepoint that fits in char */
} utf_t;
/*
 * UTF-8 decode inspired from rosetta code
 * https://rosettacode.org/wiki/UTF-8_encode_and_decode#C
 */
static const utf_t utf[] = {
    /*             mask        lead        beg      end       bits */
    {0b00111111, 0b10000000, 0, 0, 6},
    {0b01111111, 0b00000000, 0000, 0177, 7},
    {0b00011111, 0b11000000, 0200, 03777, 5},
    {0b00001111, 0b11100000, 04000, 0177777, 4},
    {0b00000111, 0b11110000, 0200000, 04177777, 3},
};

static int utf8_len(const char ch)
{


	int len = 0;
	for(int i = 0; i < sizeof(utf); ++i) {
		if((ch & ~utf[i].mask) == utf[i].lead) {
			break;
		}
		++len;
	}
	if(len > 4) { /* Malformed leading byte */
		assert("invalid unicode.");
	}
	return len;
}

// TODO - is there any more whitespace we should consider?
static bool is_whitespace(char c)
{
  return (c == ' ' || c == '\r' || c == '\n');
}

// move past anything that should be considered part of a word
static const char *skip_word(const char *start, const char *end)
{
  const char *cursor = start;
  while (cursor < end && !is_whitespace(*cursor))
  {
    int len = utf8_len(*cursor);

    if(len > 1) //Anything longer than 1 byte is considered as a word
    {
      cursor += len; 
      break;
    }
    else
    {
      cursor++;
    }
  }

  //Skip white space
  while (cursor < end && is_whitespace(*cursor))
  {
    cursor++;
  }
  return cursor;
}


void TextBlock::add_span(const char *span, bool is_bold, bool is_italic, bool break_before)
{
  // adding a span to text block
  // make a copy of the text as we'll modify it
  uint32_t length = strlen(span);
  char *text = new char[length + 1];
  strcpy(text, span);
  spans.push_back(text);
  span_attr.push_back(length << 8 | ((is_bold || m_force_bold) ? BOLD_SPAN : 0) |
                     ((is_italic || m_force_italic) ? ITALIC_SPAN : 0));
  span_break.push_back(break_before ? 1 : 0);
}

static bool has_chinese_char(const std::vector<const char*>& spans)
{
    if (spans.empty()) return false;

    for (const char* span : spans) {
        if (!span) continue;

        const char* p = span;
        while (*p != '\0') {
            int char_len = utf8_len(*p);
            if (char_len == 3) {
                if (*p >= 0xE4 && *p <= 0xE9) {
                    return true;
                }
            }
            p += (char_len > 0) ? char_len : 1;
        }
    }
    return false;
}

static bool has_leading_indent(const std::vector<const char*>& spans) {
    if (spans.empty()) return false;

    for (const char* span : spans) {
        if (!span || *span == '\0') continue;

        const char* p = span;
        int space_count = 0;
        int full_space_count = 0;
        while (*p != '\0') {
            if (*p == ' ') {
                space_count++;
                p++;
            } else if ((unsigned char)*p == 0xE3 &&
                       (unsigned char)*(p+1) == 0x80 &&
                       (unsigned char)*(p+2) == 0x80) {
                full_space_count++;
                p += 3;
            } else {
                break;
            }
        }

        if (full_space_count >= 2 || space_count >= 4) {
            return true;
        } else {
            return false;
        }
    }
    return false;
}

/* 判断该行是否有可见文字（供“空白页跳过”使用） */
bool TextBlock::line_has_visible_text(int line_index)
{
  if (line_index < 0 || line_index >= (int)line_breaks.size()) return false;
  const line_desc_type &d = line_breaks[line_index];
  for (int i = 0; i < d.run_count; i++)
  {
    const text_run_t &r = runs[d.run_first + i];
    const char *p = r.start;
    while (p < r.end)
    {
      uint32_t cp = *p++ & 0xFF;
      int extra = 0;
      if ((cp & 0xE0) == 0xC0) { extra = 1; cp &= 0x1F; }
      else if ((cp & 0xF0) == 0xE0) { extra = 2; cp &= 0x0F; }
      else if ((cp & 0xF8) == 0xF0) { extra = 3; cp &= 0x07; }
      for (int k = 0; k < extra && p < r.end; k++) cp = (cp << 6) | (*p++ & 0x3F);
      bool ws = cp <= 0x20 || (cp >= 0x80 && cp <= 0xA0) || cp == 0x3000 ||
                (cp >= 0x2000 && cp <= 0x200F) || cp == 0x2060 || cp == 0xFEFF ||
                cp == 0x180E || cp == 0x3164;
      if (!ws) return true;
    }
  }
  return false;
}

// given a renderer works out where to break the words into lines
void TextBlock::layout(Renderer *renderer, Epub *epub, int max_width)
{
    line_breaks.clear();
    runs.clear();

    int page_width = max_width != -1 ? max_width : renderer->get_page_width();
    bool has_chinese = has_chinese_char(spans);
    bool has_leading = has_leading_indent(spans);
    bool justify = (style == JUSTIFIED) && has_chinese && !has_leading;

    int indent = 0;
    int char_w = 0;
    bool need_measure = justify || m_indent_em_x10 >= 0;
    if (need_measure)
    {
        const char *one = "字";
        const char *temp_end = nullptr;
        int w = renderer->get_fixed_width_words(one, &temp_end, page_width, false, false);
        if (temp_end == one + strlen(one) && w > 0) char_w = w;
    }
    if (justify && char_w > 0) indent = char_w * 2 + 16;
    if (m_indent_em_x10 >= 0 && char_w > 0) indent = char_w * m_indent_em_x10 / 10;
    if (m_indent_px >= 0) indent = m_indent_px;

    int run_first = 0, run_count = 0, used = 0;
    bool first = true;

    auto push_line = [&](bool last) {
        line_desc_type d;
        d.run_first = run_first;
        d.run_count = run_count;
        d.width = (uint16_t)(used > 0 ? used : 0);
        d.align = (uint8_t)style;
        d.spare_width = 0;
        /* 两端对齐只在非末行、有内容时拉开字距 */
        if (justify && !last && run_count > 0)
        {
            int sp = (page_width - (first ? indent : 0)) - used;
            if (sp < 0) sp = 0;
            if (sp > 0x7FFF) sp = 0x7FFF;
            d.spare_width = (int16_t)sp;
        }
        line_breaks.push_back(d);
        run_first += run_count;
        run_count = 0;
        used = 0;
        first = false;
    };

    for (int i = 0; i < (int)spans.size(); i++)
    {
        uint32_t span_length = span_attr[i] >> 8;
        if (span_length == 0) continue;

        /* <br>：强制结束当前行（行首的 br 忽略） */
        if (span_break[i] && run_count > 0) push_line(false);

        uint8_t span_style = (uint8_t)span_attr[i] & 0xFF;
        const char *p = spans[i];
        const char *p_span_end = spans[i] + span_length;

        while (p < p_span_end)
        {
            int line_avail = page_width - (first ? indent : 0);
            int avail = line_avail - used;
            if (avail <= 0) { push_line(false); continue; }

            const char *p_end = nullptr;
            int width = renderer->get_fixed_width_words(p, &p_end, avail,
                                                        span_style & BOLD_SPAN,
                                                        span_style & ITALIC_SPAN);

            if (!p_end || p_end <= p || width < 0)
            {
                /* 兜底：至少吞掉一个 UTF-8 字符，避免死循环 */
                int l = utf8_len(*p);
                if (l <= 0) l = 1;
                if (p + l > p_span_end) l = (int)(p_span_end - p);
                p_end = p + l;
                width = 0;
            }

            text_run_t r;
            r.start = p;
            r.end = p_end;
            r.xpos = (uint16_t)((first ? indent : 0) + used);
            r.styles = span_style;
            runs.push_back(r);
            run_count++;
            used += width;
            p = p_end;

            /* 本行已满：换行，剩余文字从下一行继续（跨 span 连续排版） */
            if (p < p_span_end) push_line(false);
        }
    }
    push_line(true);

    spans.shrink_to_fit();
}

void TextBlock::render(Renderer *renderer, int line_break_index, int x_pos, int y_pos)
{
    if (line_break_index < 0 || line_break_index >= (int)line_breaks.size()) return;
    const line_desc_type &d = line_breaks[line_break_index];
    if (d.run_count <= 0) return;

    int page_width = renderer->get_page_width();
    int x0 = x_pos;
    if (d.align == CENTER_ALIGN) x0 += (page_width - (int)d.width) / 2;
    else if (d.align == RIGHT_ALIGN) x0 += page_width - (int)d.width;
    if (x0 < x_pos) x0 = x_pos;

    /* 拉伸字距只在剩余空间明显时做；小间距直接整段绘制，减少逐字调用（性能） */
    if (d.spare_width > 8 && d.run_count > 0)
    {
        int words_count = 0;
        for (int i = 0; i < d.run_count; i++)
        {
            const text_run_t &r = runs[d.run_first + i];
            const char *p = r.start;
            while (p < r.end)
            {
                const char *np = skip_word(p, r.end);
                if (np == p) break;
                p = np;
                words_count++;
            }
        }
        float space_width = (words_count > 1)
            ? (float)d.spare_width / (float)(words_count - 1)
            : 0.0f;
        float fx = (float)(x0 + runs[d.run_first].xpos);
        for (int i = 0; i < d.run_count; i++)
        {
            const text_run_t &r = runs[d.run_first + i];
            const char *p = r.start;
            while (p < r.end)
            {
                const char *pe = skip_word(p, r.end);
                if (pe == p) break;
                char *m = (char *)pe;
                char backup = *m;
                *m = 0;
                int off = renderer->draw_text2((int)fx, y_pos, p,
                                               r.styles & BOLD_SPAN, r.styles & ITALIC_SPAN);
                *m = backup;
                fx += (float)off + space_width;
                p = pe;
            }
        }
    }
    else
    {
        for (int i = 0; i < d.run_count; i++)
        {
            const text_run_t &r = runs[d.run_first + i];
            if (r.end <= r.start) continue;
            char *m = (char *)r.end;
            char backup = *m;
            *m = 0;
            renderer->draw_text(x0 + r.xpos, y_pos, r.start,
                                r.styles & BOLD_SPAN, r.styles & ITALIC_SPAN);
            *m = backup;
        }
    }
}

void TextBlock::dump()
{
  // for (int i = 0; i < words.size(); i++)
  // {
  //   printf("##%d#%s## ", word_widths[i], words[i]);
  // }
}
