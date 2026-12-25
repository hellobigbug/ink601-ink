#pragma once

#include "../../Renderer/Renderer.h"
#include <vector>
#include "Block.h"

typedef enum
{
  BOLD_SPAN = 1,
  ITALIC_SPAN = 2,
} SPAN_STYLE;

typedef enum
{
  JUSTIFIED = 0,
  LEFT_ALIGN = 1,
  CENTER_ALIGN = 2,
  RIGHT_ALIGN = 3,
} BLOCK_STYLE;

/* 一行里的一段文字。一个段落可以含多个 span（<b>/<i>/<span> 等内联标签，
 * 或 <br> 分隔），同一行可以跨多个 run 连续排，不再每段另起一行。 */
typedef struct
{
   const char *start;
   const char *end;      /* 不含 */
   uint16_t xpos;        /* 相对行首（已含首行缩进） */
   uint8_t styles;
} text_run_t;

typedef struct
{
   int run_first;
   int run_count;
   uint16_t width;       /* 本行已用宽度 */
   int16_t spare_width;  /* 两端对齐剩余空间；负值已钳 0 */
   uint8_t align;        /* BLOCK_STYLE */
} line_desc_type;



// represents a block of words in the html document
class TextBlock : public Block
{
private:
  // the spans of text in this block
  std::vector<const char *> spans;
  // the attributes of spans
  std::vector<uint32_t> span_attr;
  // 该 span 之前是否强制换行（<br>）
  std::vector<uint8_t> span_break;

  BLOCK_STYLE style;
  int m_indent_px = -1;        /* CSS text-indent（px）覆盖值 */
  int m_indent_em_x10 = -1;    /* CSS text-indent（em×10）覆盖值 */
  int m_margin_top = 0;
  int m_margin_bottom = 0;
  bool m_force_bold = false;
  bool m_force_italic = false;

public:
  // where do we want to break the words into lines
  std::vector<line_desc_type> line_breaks;
  // 所有行共用的 run 池
  std::vector<text_run_t> runs;

  void add_span(const char *span, bool is_bold, bool is_italic, bool break_before = false);
  TextBlock(BLOCK_STYLE style) : style(style)
  {
  }
  ~TextBlock()
  {
    for (auto span : spans)
    {
      delete[] span;
    }
  }
  void set_style(BLOCK_STYLE style)
  {
    this->style = style;
  }
  BLOCK_STYLE get_style()
  {
    return style;
  }
  void set_css(int indent_px, int indent_em_x10, int margin_top, int margin_bottom,
               bool bold, bool italic)
  {
    if (indent_px >= 0) m_indent_px = indent_px;
    if (indent_em_x10 >= 0) m_indent_em_x10 = indent_em_x10;
    m_margin_top = margin_top;
    m_margin_bottom = margin_bottom;
    m_force_bold = bold;
    m_force_italic = italic;
  }
  int margin_top() { return m_margin_top; }
  int margin_bottom() { return m_margin_bottom; }
  bool isEmpty()
  {
    return spans.empty();
  }
  bool line_has_visible_text(int line_index);
  // given a renderer works out where to break the words into lines
  void layout(Renderer *renderer, Epub *epub, int max_width = -1);
  void render(Renderer *renderer, int line_break_index, int x_pos, int y_pos);
  // debug helper - dumps out the contents of the block with line breaks
  void dump();
  bool is_empty()
  {
    return line_breaks.empty();
  }
  virtual BlockType getType()
  {
    return TEXT_BLOCK;
  }
};
