#ifndef UNIT_TEST
#include <rtthread.h>
#include <rtthread.h>
#include <rtdbg.h>
#else
#define rt_thread_delay(t)
#define LOG_E(args...)
#define LOG_I(args...)
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <string>
#include <list>
#include <vector>
#include <exception>
#include "../ZipFile/ZipFile.h"
#include "../Renderer/Renderer.h"
#include "htmlEntities.h"
#include "blocks/TextBlock.h"
#include "blocks/ImageBlock.h"
#include "Page.h"
#include "RubbishHtmlParser.h"
#include "../EpubList/Epub.h"
#include "../../../src/epub_mem.h"
#include "../../../src/reading_settings.h"

static const char *TAG = "HTML";

const char *HEADER_TAGS[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
const int NUM_HEADER_TAGS = sizeof(HEADER_TAGS) / sizeof(HEADER_TAGS[0]);

const char *BLOCK_TAGS[] = {"p", "li", "div", "br", "blockquote"};
const int NUM_BLOCK_TAGS = sizeof(BLOCK_TAGS) / sizeof(BLOCK_TAGS[0]);

const char *BOLD_TAGS[] = {"b", "strong"};
const int NUM_BOLD_TAGS = sizeof(BOLD_TAGS) / sizeof(BOLD_TAGS[0]);

const char *ITALIC_TAGS[] = {"i", "em"};
const int NUM_ITALIC_TAGS = sizeof(ITALIC_TAGS) / sizeof(ITALIC_TAGS[0]);

const char *IMAGE_TAGS[] = {"img"};
const int NUM_IMAGE_TAGS = sizeof(IMAGE_TAGS) / sizeof(IMAGE_TAGS[0]);

const char *SKIP_TAGS[] = {"head", "table"};
const int NUM_SKIP_TAGS = sizeof(SKIP_TAGS) / sizeof(SKIP_TAGS[0]);

bool matches(const char *tag_name, const char *possible_tags[], int possible_tag_count)
{
  for (int i = 0; i < possible_tag_count; i++)
  {
    if (strcmp(tag_name, possible_tags[i]) == 0)
    {
      return true;
    }
  }
  return false;
}

/*==========================================================================
 * 极简 CSS 解析
 *========================================================================*/
static void css_trim(std::string &s)
{
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) { s.clear(); return; }
  size_t e = s.find_last_not_of(" \t\r\n");
  s = s.substr(b, e - b + 1);
}

static bool class_token_has(const char *cls, const char *tok)
{
  if (!cls || !tok || !*tok) return false;
  size_t tl = strlen(tok);
  const char *p = cls;
  while (*p)
  {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    const char *s = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    if ((size_t)(p - s) == tl && strncmp(s, tok, tl) == 0) return true;
  }
  return false;
}

static bool css_selector_matches(const std::string &sel, const char *tag,
                                 const char *cls, const char *id)
{
  if (sel.empty()) return false;
  if (sel[0] == '#') return id && strcmp(sel.c_str() + 1, id) == 0;
  if (sel[0] == '.') return class_token_has(cls, sel.c_str() + 1);
  size_t dot = sel.find('.');
  if (dot != std::string::npos)
  {
    if (strlen(tag) != dot || strncmp(sel.c_str(), tag, dot) != 0) return false;
    return class_token_has(cls, sel.c_str() + dot + 1);
  }
  /* 不支持后代/子选择器 */
  if (sel.find(' ') != std::string::npos || sel.find('>') != std::string::npos) return false;
  return strcmp(tag, sel.c_str()) == 0;
}

static void css_parse_length(const std::string &value, int *px, int *em_x10)
{
  std::string v = value;
  css_trim(v);
  if (v.empty()) return;
  char *endp = nullptr;
  double num = strtod(v.c_str(), &endp);
  if (endp == v.c_str()) return;
  std::string unit(endp);
  css_trim(unit);
  if (unit == "em") { if (em_x10) *em_x10 = (int)(num * 10.0); }
  else if (unit == "px" || unit.empty()) { if (px) *px = (int)num; }
}

/* 解析一段 "prop: value; prop: value" 声明，写入 props */
static void css_parse_props(const char *s, const char *e, RubbishHtmlParser::CssProps &p)
{
  while (s < e)
  {
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) s++;
    const char *colon = s;
    while (colon < e && *colon != ':' && *colon != ';' && *colon != '}') colon++;
    if (colon >= e || *colon != ':') { s = colon + 1; continue; }
    const char *pend = colon;
    while (pend > s && (pend[-1] == ' ' || pend[-1] == '\t')) pend--;
    std::string prop(s, pend - s);
    for (auto &c : prop) c = (char)tolower((unsigned char)c);

    const char *vstart = colon + 1;
    const char *vend = vstart;
    while (vend < e && *vend != ';' && *vend != '}') vend++;
    std::string val(vstart, vend - vstart);
    css_trim(val);

    if (prop == "text-align")
    {
      if (val == "left") p.align = LEFT_ALIGN;
      else if (val == "center") p.align = CENTER_ALIGN;
      else if (val == "right") p.align = RIGHT_ALIGN;
      else if (val == "justify") p.align = JUSTIFIED;
    }
    else if (prop == "text-indent")
    {
      css_parse_length(val, &p.indent_px, &p.indent_em_x10);
    }
    else if (prop == "margin-top" || prop == "margin-bottom")
    {
      int px = -1, em = -1;
      css_parse_length(val, &px, &em);
      int v = (px >= 0) ? px : ((em >= 0) ? em * 32 / 10 : -1);
      if (v >= 0)
      {
        if (prop == "margin-top") p.margin_top = v;
        else p.margin_bottom = v;
      }
    }
    else if (prop == "font-weight")
    {
      if (val == "bold" || val == "700" || val == "800" || val == "900") p.bold = 1;
      else if (val == "normal" || val == "400") p.bold = 0;
    }
    else if (prop == "font-style")
    {
      if (val == "italic" || val == "oblique") p.italic = 1;
      else if (val == "normal") p.italic = 0;
    }

    if (vend < e && *vend == ';') s = vend + 1;
    else s = vend;
  }
}

static void css_merge(RubbishHtmlParser::CssProps &dst, const RubbishHtmlParser::CssProps &src)
{
  if (src.align >= 0) dst.align = src.align;
  if (src.indent_px >= 0) dst.indent_px = src.indent_px;
  if (src.indent_em_x10 >= 0) dst.indent_em_x10 = src.indent_em_x10;
  if (src.margin_top >= 0) dst.margin_top = src.margin_top;
  if (src.margin_bottom >= 0) dst.margin_bottom = src.margin_bottom;
  if (src.bold >= 0) dst.bold = src.bold;
  if (src.italic >= 0) dst.italic = src.italic;
}

void RubbishHtmlParser::parse_css_rules(const char *s, const char *e)
{
  /* 先去掉 C 风格注释，避免注释内容干扰规则解析 */
  std::string cssbuf(s, e);
  size_t cpos = 0;
  while ((cpos = cssbuf.find("/*", cpos)) != std::string::npos)
  {
    size_t cend = cssbuf.find("*/", cpos + 2);
    if (cend == std::string::npos) { cssbuf.erase(cpos); break; }
    cssbuf.erase(cpos, cend + 2 - cpos);
  }
  const char *p = cssbuf.c_str();
  const char *end = p + cssbuf.size();
  while (p < end)
  {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= end) break;
    if (*p == '}') { p++; continue; }
    if (*p == '@')
    {
      const char *rb = strchr(p, '}');
      p = rb ? rb + 1 : end;
      continue;
    }
    const char *lb = p;
    while (lb < end && *lb != '{' && *lb != '}') lb++;
    if (lb >= end || *lb != '{') break;
    const char *rb = lb + 1;
    while (rb < end && *rb != '}') rb++;
    if (rb > end) rb = end;

    CssProps props;
    css_parse_props(lb + 1, rb, props);

    std::string sels(p, lb - p);
    size_t pos = 0;
    while (pos <= sels.size())
    {
      size_t comma = sels.find(',', pos);
      std::string one = sels.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      css_trim(one);
      if (!one.empty() && one[0] != '@')
      {
        CssRule r;
        r.sel = one;
        r.props = props;
        m_css_rules.push_back(r);
      }
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
    p = (rb < end) ? rb + 1 : end;
  }
}

void RubbishHtmlParser::parse_css(const char *html, int length)
{
  const char *end = html + length;
  const char *p = html;
  while ((p = strstr(p, "<style")) != nullptr && p < end)
  {
    const char *gt = strchr(p, '>');
    if (!gt || gt >= end) break;
    const char *close = strstr(gt + 1, "</style>");
    if (!close || close > end) break;
    parse_css_rules(gt + 1, close);
    p = close + 8;
  }
  ulog_i(TAG, "css inline rules=%d", (int)m_css_rules.size());
}

void RubbishHtmlParser::apply_css(TextBlock *tb, const tinyxml2::XMLElement &element)
{
  if (!tb) return;
  const char *tag = element.Name();
  const char *cls = element.Attribute("class");
  const char *id = element.Attribute("id");

  CssProps acc;
  for (auto &r : m_css_rules)
    if (css_selector_matches(r.sel, tag, cls, id)) css_merge(acc, r.props);

  const char *st = element.Attribute("style");
  if (st) css_parse_props(st, st + strlen(st), acc);

  if (acc.align >= 0) tb->set_style((BLOCK_STYLE)acc.align);
  if (acc.indent_px >= 0 || acc.indent_em_x10 >= 0 || acc.margin_top >= 0 ||
      acc.margin_bottom >= 0 || acc.bold == 1 || acc.italic == 1)
  {
    tb->set_css(acc.indent_px, acc.indent_em_x10,
                acc.margin_top >= 0 ? acc.margin_top : 0,
                acc.margin_bottom >= 0 ? acc.margin_bottom : 0,
                acc.bold == 1, acc.italic == 1);
  }
}

/* 把 base_path（以 / 结尾）与相对 href 合成 zip 内路径，处理 ./ 和 ../ */
static std::string css_resolve_href(const std::string &base, const std::string &href)
{
  if (href.empty()) return href;
  if (href[0] == '/') return href.substr(1);
  std::string full = base + href;
  std::vector<std::string> parts;
  size_t i = 0;
  while (i <= full.size())
  {
    size_t j = full.find('/', i);
    std::string seg = full.substr(i, (j == std::string::npos) ? std::string::npos : (j - i));
    if (!seg.empty() && seg != ".")
    {
      if (seg == "..") { if (!parts.empty()) parts.pop_back(); }
      else parts.push_back(seg);
    }
    if (j == std::string::npos) break;
    i = j + 1;
  }
  std::string r;
  for (auto &p : parts) { if (!r.empty()) r += '/'; r += p; }
  return r;
}

/* 加载 <link href="*.css"> 引用的外部样式表 */
void RubbishHtmlParser::load_linked_css(const char *html, int length)
{
  if (!m_css_epub) return;
  const char *end = html + length;
  const char *p = html;
  while ((p = strstr(p, "<link")) != nullptr && p < end)
  {
    const char *gt = strchr(p, '>');
    if (!gt || gt >= end) break;
    std::string tag(p, gt - p);
    std::string href;
    size_t h = tag.find("href");
    if (h != std::string::npos)
    {
      size_t q1 = tag.find('"', h);
      size_t q2 = (q1 == std::string::npos) ? std::string::npos : tag.find('"', q1 + 1);
      if (q1 != std::string::npos && q2 != std::string::npos)
        href = tag.substr(q1 + 1, q2 - q1 - 1);
    }
    if (href.size() > 4 && href.compare(href.size() - 4, 4, ".css") == 0)
    {
      std::string path = css_resolve_href(m_base_path, href);
      size_t sz = 0;
      uint8_t *css = m_css_epub->get_item_contents(path, &sz);
      if (css && sz > 0)
      {
        ulog_i(TAG, "css load %s (%d bytes)", path.c_str(), (int)sz);
        parse_css_rules((const char *)css, (const char *)css + sz);
        epub_mem_free(css);
        ulog_i(TAG, "css rules=%d", (int)m_css_rules.size());
      }
    }
    p = gt + 1;
  }
}

RubbishHtmlParser::RubbishHtmlParser(const char *html, int length, const std::string &base_path,
                                     Epub *epub)
{
  m_css_epub = epub;
  m_base_path = base_path;
  m_layout_done = false;
  m_blocks_layout_done = false;
  m_layout_y = 0;
  m_layout_line_height = 0;
  m_layout_page_height = 0;
  m_layout_renderer = nullptr;
  m_layout_epub = nullptr;
  m_pages_mutex = rt_mutex_create("pg_mtx", RT_IPC_FLAG_PRIO);
  parse(html, length);
}

RubbishHtmlParser::~RubbishHtmlParser()
{
  for (auto block : blocks)
  {
    delete block;
  }

  for (auto page : pages)
  {
    delete page;
  }

  if (m_pages_mutex) {
    rt_mutex_delete(m_pages_mutex);
    m_pages_mutex = RT_NULL;
  }
}

bool RubbishHtmlParser::VisitEnter(const tinyxml2::XMLElement &element, const tinyxml2::XMLAttribute *firstAttribute)
{
  const char *tag_name = element.Name();
  if (matches(tag_name, IMAGE_TAGS, NUM_IMAGE_TAGS))
  {
    const char *src = element.Attribute("src");
    if (src)
    {
      BLOCK_STYLE style = currentTextBlock->get_style();
      if (currentTextBlock->is_empty())
      {
        blocks.pop_back();
        delete currentTextBlock;
      }
      /* “书内图片”关闭时整张跳过，不占排版高度 */
      if (reading_settings_get_book_images())
        blocks.push_back(new ImageBlock(m_base_path + src));
      currentTextBlock = new TextBlock(style);
      blocks.push_back(currentTextBlock);
    }
  }
  else if (strcmp(tag_name, "br") == 0)
  {
    /* 记录换行：下一段文字另起一行（不再靠 span 分裂“碰巧”换行） */
    m_pending_break = true;
  }
  else if (matches(tag_name, SKIP_TAGS, NUM_SKIP_TAGS))
  {
    return false;
  }
  else if (matches(tag_name, HEADER_TAGS, NUM_HEADER_TAGS))
  {
    is_bold = true;
    m_pending_break = false;
    currentTextBlock = new TextBlock(CENTER_ALIGN);
    blocks.push_back(currentTextBlock);
    apply_css(currentTextBlock, element);
  }
  else if (matches(tag_name, BLOCK_TAGS, NUM_BLOCK_TAGS) && strcmp(tag_name, "br") != 0)
  {
    BLOCK_STYLE style;
    if (strcmp(tag_name, "li") == 0)
    {
        style = LEFT_ALIGN;
    }
    else
    {
        style = JUSTIFIED;
    }
    m_pending_break = false;
    currentTextBlock = new TextBlock(style);
    blocks.push_back(currentTextBlock);
    if (strcmp(tag_name, "blockquote") == 0)
    {
      /* 引用块：默认左右留 8px、缩进 2em（CSS 可覆盖） */
      currentTextBlock->set_css(-1, 20, 8, 8, false, false);
    }
    apply_css(currentTextBlock, element);
  }
  else if (matches(tag_name, BOLD_TAGS, NUM_BOLD_TAGS))
  {
    is_bold = true;
  }
  else if (matches(tag_name, ITALIC_TAGS, NUM_ITALIC_TAGS))
  {
    is_italic = true;
  }
  return true;
}

bool RubbishHtmlParser::Visit(const tinyxml2::XMLText &text)
{
  addText(text.Value(), is_bold, is_italic);
  return true;
}

bool RubbishHtmlParser::VisitExit(const tinyxml2::XMLElement &element)
{
  const char *tag_name = element.Name();
  if (matches(tag_name, HEADER_TAGS, NUM_HEADER_TAGS))
  {
    is_bold = false;
  }
  else if (matches(tag_name, BLOCK_TAGS, NUM_BLOCK_TAGS))
  {
  }
  else if (matches(tag_name, BOLD_TAGS, NUM_BOLD_TAGS))
  {
    is_bold = false;
  }
  else if (matches(tag_name, ITALIC_TAGS, NUM_ITALIC_TAGS))
  {
    is_italic = false;
  }
  return true;
}

void RubbishHtmlParser::startNewTextBlock(BLOCK_STYLE style)
{
  if (currentTextBlock)
  {
    if (currentTextBlock->is_empty())
    {
      currentTextBlock->set_style(style);
      return;
    }
    else
    {
      currentTextBlock->finish();
    }
  }
  currentTextBlock = new TextBlock(style);
  blocks.push_back(currentTextBlock);
}

void RubbishHtmlParser::parse(const char *html, int length)
{
  startNewTextBlock(JUSTIFIED);
  parse_css(html, length);
  load_linked_css(html, length);
  tinyxml2::XMLDocument doc(false, tinyxml2::COLLAPSE_WHITESPACE);
  doc.Parse(html, length);
  doc.Accept(this);
}

void RubbishHtmlParser::addText(const char *text, bool is_bold, bool is_italic)
{
  std::string parsetxt = replace_html_entities((string)text);
  currentTextBlock->add_span(parsetxt.c_str(), is_bold, is_italic, m_pending_break);
  m_pending_break = false;
}

/*==========================================================================
 * layout_one_block
 *========================================================================*/
void RubbishHtmlParser::layout_one_block(Block *block)
{
    // 阶段 1：文字排版（不持锁，耗时操作）
    block->layout(m_layout_renderer, m_layout_epub);
    rt_thread_yield();   /* 让出 CPU；不用 1ms 延时（一章几百个块会平白多几百 ms） */

    // 阶段 2：分页（持锁，快速操作）
    rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);

    if (block->getType() == BlockType::TEXT_BLOCK)
    {
        TextBlock *textBlock = (TextBlock *)block;
        /* 空块（如仅用于包裹段落的 <div>、空 <p>）：不排版、不加段距、不加边距，
         * 否则每个空块都会额外插入一段段距 */
        if (textBlock->line_breaks.empty())
        {
            rt_mutex_release(m_pages_mutex);
            return;
        }
        if (textBlock->margin_top() > 0)
        {
            m_layout_y += textBlock->margin_top();
        }
        for (int i = 0; i < (int)textBlock->line_breaks.size(); i++)
        {
            // draw_text 实际渲染时 ypos = m_layout_y + line_height + margin_top
            // 所以需要确保 m_layout_y + 2*line_height <= page_height
            // 才能保证文字（含 descent）不超出屏幕底部
            if (m_layout_y + 2 * m_layout_line_height > m_layout_page_height)
            {
                pages.push_back(new Page());
                m_layout_y = 0;
            }
            pages.back()->elements.push_back(new PageLine(textBlock, i, m_layout_y));
            m_layout_y += m_layout_line_height;
        }
        /* 段距：完全由用户的“段间距”百分比控制（0% = 段间无额外空白） */
        m_layout_y += (int)(m_layout_line_height *
                            (reading_settings_get_para() / 100.0f));
        m_layout_y += textBlock->margin_bottom();
    }
    else if (block->getType() == BlockType::IMAGE_BLOCK)
    {
        ImageBlock *imageBlock = (ImageBlock *)block;
        if (m_layout_y + imageBlock->height > m_layout_page_height)
        {
            pages.push_back(new Page());
            m_layout_y = 0;
        }
        pages.back()->elements.push_back(new PageImage(imageBlock, m_layout_y));
        m_layout_y += imageBlock->height;
    }

    rt_mutex_release(m_pages_mutex);
}

/*==========================================================================
 * layout
 *========================================================================*/
bool RubbishHtmlParser::page_has_image(int page_index)
{
    rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);
    bool has = false;
    if (page_index >= 0 && page_index < (int)pages.size())
    {
        for (auto elem : pages[page_index]->elements)
        {
            if (dynamic_cast<PageImage *>(elem)) { has = true; break; }
        }
    }
    rt_mutex_release(m_pages_mutex);
    return has;
}

bool RubbishHtmlParser::page_is_blank(int page_index)
{
    rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);
    bool blank = true;
    if (page_index < 0 || page_index >= (int)pages.size())
    {
        blank = false;
    }
    else
    {
        for (auto elem : pages[page_index]->elements)
        {
            if (dynamic_cast<PageImage *>(elem))
            {
                if (reading_settings_get_book_images()) { blank = false; break; }
                continue;   /* 书内图片已关闭：图片不会被画出来 */
            }
            PageLine *line = dynamic_cast<PageLine *>(elem);
            if (!line) continue;
            if (line->block->line_has_visible_text(line->line_break_index)) { blank = false; break; }
        }
    }
    rt_mutex_release(m_pages_mutex);
    return blank;
}

void RubbishHtmlParser::layout(Renderer *renderer, Epub *epub, int target_pages)
{
    m_layout_renderer = renderer;
    m_layout_epub = epub;
    m_layout_line_height = renderer->get_line_height();
    m_layout_page_height = renderer->get_page_height();
    m_layout_y = 0;
    m_layout_done = false;

    rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);
    pages.push_back(new Page());
    rt_mutex_release(m_pages_mutex);

    m_layout_iter = blocks.begin();

    /* target_pages < 0：只做初始化，不做任何 block 排版。
     * 用户大字体时首屏改由后台线程排版，UI 不会冻结。 */
    if (target_pages < 0)
    {
        ulog_i(TAG, "layout init only (async mode)");
        return;
    }

    ulog_i(TAG, "layout start (target_pages=%d)", target_pages);

    while (m_layout_iter != blocks.end())
    {
        layout_one_block(*m_layout_iter);
        ++m_layout_iter;

        if (target_pages > 0 && (int)pages.size() > target_pages)
        {
            ulog_i(TAG, "layout paused: %d pages ready, continuing later",
                   (int)pages.size());
            return;
        }
    }

    m_layout_done = true;
    ulog_i(TAG, "layout done: %d pages total", (int)pages.size());
}

/*==========================================================================
 * layout_continue
 *========================================================================*/
void RubbishHtmlParser::layout_continue(int target_pages)
{
    if (m_layout_done) return;

    int pages_before = (int)pages.size();

    ulog_i(TAG, "layout_continue (have %d pages, target +%d)",
           pages_before, target_pages);

    while (m_layout_iter != blocks.end())
    {
        layout_one_block(*m_layout_iter);
        ++m_layout_iter;

        if (target_pages > 0 && (int)pages.size() > pages_before + target_pages)
        {
            ulog_i(TAG, "layout_continue paused: %d pages now",
                   (int)pages.size());
            return;
        }
    }

    m_layout_done = true;
    ulog_i(TAG, "layout_continue done: %d pages total", (int)pages.size());
}

/*==========================================================================
 * render_page — 持锁渲染
 *========================================================================*/
void RubbishHtmlParser::render_page(int page_index, Renderer *renderer, Epub *epub)
{
  renderer->clear_screen();
  if (renderer->has_gray()) {
    renderer->flush_display();
  }

  rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);

  if(page_index < (int)pages.size())
  {
    pages.at(page_index)->render(renderer, epub);
  }
  else
  {
      rt_mutex_release(m_pages_mutex);
      ulog_i(TAG, "render_page out of range");
      uint16_t y = renderer->get_page_height()/2-20;
      renderer->draw_rect(1, y, renderer->get_page_width(), 105, 125);
      renderer->draw_text_box("Reached the limit of the book\nUse the SELECT button",
                              10, y, renderer->get_page_width(), 80, false, false);
      return;
  }

  rt_mutex_release(m_pages_mutex);
}

/*==========================================================================
 * get_page_anchor — 获取指定页第一个元素的锚点
 *
 * 锚点 = {block 在 blocks 列表中的序号, 该 block 中的行号}
 * 这个信息与字体/字号无关，重新排版后可用于定位同一段文字。
 *========================================================================*/
PageAnchor RubbishHtmlParser::get_page_anchor(int page_index)
{
  PageAnchor anchor = {0, 0};

  rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);

  if (page_index < 0 || page_index >= (int)pages.size() ||
      pages[page_index]->elements.empty())
  {
    rt_mutex_release(m_pages_mutex);
    return anchor;
  }

  PageElement *first_elem = pages[page_index]->elements[0];

  // 判断是 PageLine 还是 PageImage，获取对应的 block 指针
  Block *target_block = nullptr;
  int target_line = -1;

  // 尝试当作 PageLine
  // PageLine 的 block 字段是 TextBlock*，PageImage 的 block 字段是 ImageBlock*
  // 通过遍历 blocks 列表匹配指针来确定序号
  // 先检查是否能匹配 TextBlock
  PageLine *pl = dynamic_cast<PageLine *>(first_elem);
  if (pl) {
    target_block = pl->block;
    target_line = pl->line_break_index;
  } else {
    PageImage *pi = dynamic_cast<PageImage *>(first_elem);
    if (pi) {
      target_block = pi->block;
      target_line = -1;
    }
  }

  rt_mutex_release(m_pages_mutex);

  if (!target_block) return anchor;

  // 在 blocks 列表中找到这个 block 的序号
  int idx = 0;
  for (auto it = blocks.begin(); it != blocks.end(); ++it, ++idx) {
    if (*it == target_block) {
      anchor.block_index = idx;
      anchor.line_index = target_line;
      return anchor;
    }
  }

  return anchor;
}

/*==========================================================================
 * find_page_by_anchor — 根据锚点查找新排版中对应的页码
 *
 * 扫描所有已排好的页面，找到第一个包含指定 block（或之后的 block）的页。
 * 对于 TextBlock，尽量找到包含 anchor.line_index 对应文本的页
 * （但由于字体变化，行号可能不同，所以匹配到同一个 block 就算成功）。
 *========================================================================*/
int RubbishHtmlParser::find_page_by_anchor(const PageAnchor &anchor)
{
  // 先根据 block_index 找到目标 block 指针
  Block *target_block = nullptr;
  int idx = 0;
  for (auto it = blocks.begin(); it != blocks.end(); ++it, ++idx) {
    if (idx == anchor.block_index) {
      target_block = *it;
      break;
    }
  }
  if (!target_block) return -1;   /* P1-7：block 越界按约定返回 -1（未找到） */

  rt_mutex_take(m_pages_mutex, RT_WAITING_FOREVER);

  // 扫描所有页，找到第一个包含 target_block 的页
  for (int p = 0; p < (int)pages.size(); p++) {
    for (auto elem : pages[p]->elements) {
      PageLine *pl = dynamic_cast<PageLine *>(elem);
      if (pl && pl->block == target_block) {
        rt_mutex_release(m_pages_mutex);
        return p;
      }
      PageImage *pi = dynamic_cast<PageImage *>(elem);
      if (pi && pi->block == target_block) {
        rt_mutex_release(m_pages_mutex);
        return p;
      }
    }
  }

  rt_mutex_release(m_pages_mutex);
  return -1;  /* P1-7：没找到返回 -1，restore_by_anchor 保持原页并告警，不静默跳第 0 页 */
}