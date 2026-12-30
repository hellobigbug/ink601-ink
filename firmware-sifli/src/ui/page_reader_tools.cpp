#include "page_reader_tools.h"

#include <rtthread.h>
#include <string.h>
#include <stdio.h>

#include "Renderer/Renderer.h"
#include "page_reader.h"
#include "bookmarks.h"
#include "EpubList/EpubList.h"
#include "kk_ui.h"
#include "book_progress.h"
#include "reading_stats.h"

extern EpubListState epub_list_state;

namespace
{
const int ID_TOOL_BACK = 2300;
const int ID_TOC_ROW_BASE = 2310;
const int ID_BM_ADD = 2320;
const int ID_BM_ROW_BASE = 2330;
const int ID_BM_DEL_BASE = 2350;
const int ID_TOC_PCT_MINUS = 2364, ID_TOC_PCT_PLUS = 2365, ID_TOC_PCT_BAR = 2366;

const int TOC_ROWS = 7;
const int BM_ROWS = 5;

const int LIST_Y = Kk::NAV_H + Kk::SP_4;

void begin_page(Renderer *r)
{
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::page_background(r);
  ui_gray_begin();
}

void end_page()
{
  ui_gray_end();
}

void draw_empty(Renderer *r, Kk::Icon ic, const char *msg, const char *hint)
{
  Kk::icon(r, ic, Kk::W / 2, 280, 80, Kk::INK);
  Kk::text_c(r, Kk::W / 2, 366, msg, Kk::T_TITLE2, true, Kk::INK);
  if (hint) Kk::text_c(r, Kk::W / 2, 412, hint, Kk::T_FOOTNOTE, false, Kk::INK);
}
}

/* ============================ 目录 ============================ */
namespace
{
const int T_Y0 = 136, T_Y1 = 984, T_RH = 52, T_ROWS = 16;        /* 右侧卡片 339..726：16 行 * 52 = 832，上下各留 8 */
const int T_RY0 = T_Y0 + 8;                                       /* 第一行起点 144 */
const int T_CX = 339, T_CW = 387, T_CHW = 387;                    /* 右栏卡片 339..726（全局右缘） */
const int T_LX = 32, T_LW = 291, T_LY = 144, T_LRH = 58, T_LROWS = 14; /* 左栏卡片 32..323：卷名 / 100 章分组 */
const int ID_TOC_VOL_BASE = 2380, ID_TOC_CH_BASE = 2400;
const int ID_TOC_PCT_BASE = 2420, ID_TOC_POS_SLIDER = 2435, ID_TOC_HERE = 2436;

int toc_level(PageReader *r, int i) { return i >= 0 && i < r->tocCount() ? r->tocLevel(i) : -1; }
/* 某个条目下面实际出现的下一层层级（很多 EPUB 层级不连续，h1 直接跳 h3） */
int toc_next_level(PageReader *r, int item)
{
  const int lv = toc_level(r, item);
  if (lv < 0) return -1;
  int best = -1;
  for (int j = item + 1; j < r->tocCount() && r->tocLevel(j) > lv; j++)
    if (best < 0 || r->tocLevel(j) < best) best = r->tocLevel(j);
  return best;
}

/* 条目下面是否还有更低一层的条目 */
bool toc_has_children(PageReader *r, int i)
{
  return i + 1 < r->tocCount() && r->tocLevel(i + 1) > r->tocLevel(i);
}

/* 往回找上一层：level 比 e 小一级的最近条目；找不到返回 -1 */
int toc_parent(PageReader *r, int e)
{
  for (int j = e - 1; j >= 0; j--)
    if (r->tocLevel(j) == r->tocLevel(e) - 1) return j;
  return -1;
}

void toc_hair(Renderer *r, int x, int y, int w, int h)
{
  r->fill_rect(x, y, w, h, Kk::themeBw() ? Kk::INK : Kk::G_RULE_LT);
}

/* 一行文字；选中时整行黑色圆角块、白字 */
void toc_row(Renderer *r, int x, int y, int w, int h, const char *text, bool on, int indent, bool more, bool open)
{
  const int cy = y + h / 2;
  const int tx = x + 22 + indent;
  if (on)
  {
    ui_round_fill(r, x + 8, y + 3, w - 16, h - 6, 14, Kk::INK);
    Kk::text_crisp_fit(r, tx, cy - 13, w - 16 - indent - 56, text, 20, true, Kk::PAPER);
    Kk::icon(r, Kk::IC_CHECK, x + w - 30, cy, 20, Kk::PAPER);
    return;
  }
  if (more)
  {
    Kk::text_fit(r, tx, cy - 13, w - 16 - indent - 60, text, 20, true, Kk::INK);
    Kk::icon(r, open ? Kk::IC_CHEVRON_D : Kk::IC_CHEVRON_R, x + w - 30, cy, Kk::CHEVRON_SIZE, Kk::INK);
  }
  else
  {
    Kk::text_fit(r, tx, cy - 13, w - 16 - indent - (indent ? 16 : 40), text, 20, false, Kk::INK);
  }
}
}

/* 判断目录结构并建立左栏 */
void TocPage::analyze()
{
  const int n = m_reader ? m_reader->tocCount() : 0;
  m_left.clear();
  m_flat = true;
  m_top = n > 0 ? m_reader->tocLevel(0) : 0;
  for (int i = 0; i < n; i++)
  {
    if (m_reader->tocLevel(i) < m_top) m_top = m_reader->tocLevel(i);
    if (toc_has_children(m_reader, i)) m_flat = false;
  }
  if (m_flat)
  {
    /* 没有卷：左栏按每 100 章分组，右栏列出当前组内的章。 */
    const int groups = (n + 99) / 100;
    for (int g = 0; g < groups; g++) m_left.push_back(-1 - g);
    return;
  }
  for (int i = 0; i < n; i++)
    if (m_reader->tocLevel(i) == m_top) m_left.push_back(i);
}

/* 右栏：选中那一项（卷 / 段）下面的第一层条目；展开的条目把它的下一层缩进列在后面 */
void TocPage::buildRight()
{
  m_right.clear();
  if (!m_reader) return;
  const int n = m_reader->tocCount();
  if (m_vol < 0 || m_vol >= (int)m_left.size()) return;
  const int item = m_left[m_vol];
  if (m_flat)
  {
    /* 没有卷：右栏只列当前 100 章分组内的章节。 */
    const int g = -1 - m_left[m_vol];
    const int a = g * 100;
    const int b = (g + 1) * 100 < n ? (g + 1) * 100 : n;
    for (int i = a; i < b; i++) m_right.push_back(i);
    return;
  }
  /* 卷下面实际出现的下一层（层级不连续时不是 lv+1，按实际出现的最小层级取）。 */
  const int lv = m_reader->tocLevel(item);
  const int lv1 = toc_next_level(m_reader, item);
  if (lv1 < 0) { m_right.push_back(item); return; }   /* 叶子卷（附录等）：就列它自己一条，点进去直接跳 */
  for (int j = item + 1; j < n && m_reader->tocLevel(j) > lv;)
  {
    if (m_reader->tocLevel(j) == lv1)
    {
      m_right.push_back(j);
      const int lv2 = toc_next_level(m_reader, j);
      if (lv2 >= 0)
      {
        if (m_expanded == j)
        {
          for (int k = j + 1; k < n && m_reader->tocLevel(k) > lv1; k++)
            if (m_reader->tocLevel(k) == lv2) m_right.push_back(k);
        }
        do { j++; } while (j < n && m_reader->tocLevel(j) > lv1);
      }
      else j++;
    }
    else j++;
  }
}

/* 打开时定位到当前章节 */
void TocPage::locateCurrent()
{
  if (!m_reader) return;
  const int n = m_reader->tocCount();
  const int cur = m_reader->currentSection();
  int hit = -1;
  for (int i = 0; i < n && hit < 0; i++)
    if (m_reader->tocSpine(i) == cur) hit = i;
  m_vol = 0;
  m_expanded = -1;
  if (hit >= 0)
  {
    if (m_flat)
    {
      for (int k = 0; k < (int)m_left.size(); k++)
        if (m_left[k] == -1 - (hit / 100)) { m_vol = k; break; }
    }
    else
    {
      int top = hit;
      while (m_reader->tocLevel(top) > m_top) top = toc_parent(m_reader, top);
      for (int k = 0; k < (int)m_left.size(); k++)
        if (m_left[k] == top) { m_vol = k; break; }
      /* 三层及以上：展开当前章节所在的那一层 */
      int p = toc_parent(m_reader, hit);
      if (p >= 0 && m_reader->tocLevel(p) > m_top) m_expanded = p;
    }
  }
  buildRight();
  m_scroll = 0;
  for (int k = 0; k < (int)m_right.size(); k++)
    if (m_right[k] == hit) { m_scroll = k > 6 ? k - 6 : 0; break; }
  const int lpages = ((int)m_left.size() + T_LROWS - 1) / T_LROWS;
  m_vol_scroll = m_vol / T_LROWS;
  if (m_vol_scroll >= lpages) m_vol_scroll = lpages > 0 ? lpages - 1 : 0;
}

/* 把某个条目滚到右栏可见的位置；返回它是否在当前右栏里 */
bool TocPage::showEntry(int entry)
{
  buildRight();
  for (int k = 0; k < (int)m_right.size(); k++)
    if (m_right[k] == entry)
    {
      m_scroll = k > 6 ? k - 6 : 0;
      return true;
    }
  return false;
}


void TocPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  begin_page(renderer);
  Renderer *r = renderer;
  const int n = m_reader ? m_reader->tocCount() : 0;

  if (!m_init && n > 0)
  {
    m_init = true;
    analyze();
    locateCurrent();
  }
  if (n == 0)
  {
    /* 没有目录：改成按位置跳转 */
    Kk::nav_bar(r, "目录", ID_TOOL_BACK);
    Kk::text_mid_r(r, 726, 92, "这本书没有目录", 20, false, Kk::INK);
    Kk::panel(r, 32, 140, 694, 230, 30, Kk::G_CARD);
    Kk::text_mid(r, 64, 194, "按位置跳转", 24, true, Kk::INK);
    Kk::text_mid(r, 64, 232, "拖动滑条，或点下面的百分比", 20, false, Kk::INK);
    const int pm = m_reader ? m_reader->bookProgressPermille() : 0;
    ui_round_fill(r, 64, 262, 630, 12, 6, Kk::themeBw() ? Kk::PAPER : Kk::G_RULE_LT);
    if (Kk::themeBw()) ui_round_stroke_ring(r, 64, 262, 630, 12, 6, 1, Kk::INK);
    int fw = 630 * pm / 1000;
    if (fw > 0) ui_round_fill(r, 64, 262, fw < 12 ? 12 : fw, 12, 6, Kk::INK);
    r->fill_circle(64 + fw, 268, 16, Kk::INK);
    r->fill_circle(64 + fw, 268, 8, Kk::PAPER);
    char pb[24];
    book_progress_format(pb, (int)sizeof(pb), pm);
    Kk::text(r, 64, 300, pb, 34, true, Kk::INK);
    Kk::text_mid_r(r, 726, 322, "按全书位置", 20, false, Kk::INK);
    g_ui_controls.add(32, 244, 694, 48, ID_TOC_POS_SLIDER, UI_CTL_DRAG);

    Kk::panel(r, 32, 398, 694, 420, 30, Kk::G_CARD);
    const int kw = (694 - 56 - 3 * 16) / 4;
    for (int i = 0; i < 10; i++)
    {
      const int x = 64 + (i % 4) * (kw + 16), y = 426 + (i / 4) * 84;
      char lab[16];
      rt_snprintf(lab, sizeof(lab), "%d%%", i * 10);
      Kk::button(r, x, y, kw, 64, lab, i * 100 <= pm && pm < i * 100 + 100);
      g_ui_controls.add(x, y, kw, 64, ID_TOC_PCT_BASE + i, UI_CTL_TAP);
    }
    Kk::button(r, 64, 680, 694 - 56, 64, "回到上次读到的位置", true);
    g_ui_controls.add(64, 680, 694 - 56, 64, ID_TOC_HERE, UI_CTL_TAP);
    end_page();
    return;
  }
  if (!m_init)
  {
    m_init = true;
    analyze();
    locateCurrent();
  }
  if (m_vol < 0) m_vol = 0;
  if (m_vol >= (int)m_left.size()) m_vol = (int)m_left.size() - 1;
  buildRight();
  const int total = (int)m_right.size();
  /* m_scroll 是右栏第一行在 m_right 里的下标（不是页号），只夹到最后一页的起始行。 */
  const int max_scroll = total > T_ROWS ? ((total - 1) / T_ROWS) * T_ROWS : 0;
  if (m_scroll > max_scroll) m_scroll = max_scroll;
  if (m_scroll < 0) m_scroll = 0;

  Kk::nav_bar(r, "目录", ID_TOOL_BACK);
  const int rows = total - m_scroll < T_ROWS ? total - m_scroll : T_ROWS;
  char info[64];
  if (m_flat && m_vol >= 0 && m_vol < (int)m_left.size() && rows > 0)
  {
    const int g = -1 - m_left[m_vol];
    const int a = g * 100;
    const int first = a + m_scroll + 1;
    const int last = first + rows - 1;
    rt_snprintf(info, sizeof(info), "第 %d – %d 章 / 共 %d 章", first, last, n);
  }
  else if (total > 0)
    /* 分卷形态下条目序号不等于章节号（附录占掉前面的序号），这里只报当前卷内的行范围。 */
    rt_snprintf(info, sizeof(info), "本卷 %d – %d / %d", m_scroll + 1,
                m_scroll + rows, total);
  else
    rt_snprintf(info, sizeof(info), "共 %d 章", n);
  Kk::text_mid_r(r, 726, 92, info, 20, false, Kk::INK);

  /* 左栏：白色圆角卡片（44..323，2px 黑描边），卷 / 100 章分组 */
  Kk::fill(r, T_LX, T_Y0, T_LW, T_Y1 - T_Y0, 30, Kk::PAPER);
  ui_round_stroke_ring(r, T_LX, T_Y0, T_LW, T_Y1 - T_Y0, 30, 2, Kk::INK);
  const int lpages = ((int)m_left.size() + T_LROWS - 1) / T_LROWS;
  if (m_vol_scroll >= lpages) m_vol_scroll = lpages > 0 ? lpages - 1 : 0;
  if (m_vol_scroll < 0) m_vol_scroll = 0;
  for (int row = 0; row < T_LROWS; row++)
  {
    const int k = m_vol_scroll * T_LROWS + row;
    if (k >= (int)m_left.size()) break;
    const int y = T_LY + row * T_LRH, cy = y + T_LRH / 2;
    const bool on = (k == m_vol);
    char name[96];
    if (m_flat)
    {
      const int g = -1 - m_left[k];
      const int a = g * 100, b = (g + 1) * 100 < n ? (g + 1) * 100 : n;
      rt_snprintf(name, sizeof(name), "第 %d – %d 章", a + 1, b);
    }
    else
    {
      strncpy(name, m_reader->tocTitle(m_left[k]), sizeof(name) - 1);
      name[sizeof(name) - 1] = 0;
    }
    if (on)
    {
      ui_round_fill(r, T_LX + 8, y + 5, T_LW - 16, T_LRH - 10, 16, Kk::INK);
      Kk::text_crisp_fit(r, T_LX + 28, cy - 13, T_LW - 44, name, 20, true, Kk::PAPER);
    }
    else
    {
      Kk::text_fit(r, T_LX + 28, cy - 13, T_LW - 44, name, 20, false, Kk::INK);
    }
    g_ui_controls.add(T_LX, y, T_LW, T_LRH, ID_TOC_VOL_BASE + row, UI_CTL_TAP);
  }
  Kk::text_mid(r, T_LX + 28, 966, "上下滑动翻页", 20, false, Kk::INK);

  /* 右栏卡片：章节列表，白色圆角 30 + 2px 黑描边 */
  Kk::fill(r, T_CX, T_Y0, T_CW, T_Y1 - T_Y0, 30, Kk::PAPER);
  ui_round_stroke_ring(r, T_CX, T_Y0, T_CW, T_Y1 - T_Y0, 30, 2, Kk::INK);
  const int cur = m_reader->currentSection();
  for (int row = 0; row < rows; row++)
  {
    const int idx = m_right[m_scroll + row];
    const int y = T_RY0 + row * T_RH;
    const bool leaf = !toc_has_children(m_reader, idx) || m_flat;
    const int indent = m_flat ? 0 : (m_reader->tocLevel(idx) > m_reader->tocLevel(m_left[m_vol]) + 1 ? 36 : 0);
    toc_row(r, T_CX, y, T_CHW, T_RH, m_reader->tocTitle(idx),
            m_reader->tocSpine(idx) == cur, indent, !leaf, m_expanded == idx);
    if (row < rows - 1) toc_hair(r, T_CX + 22, y + T_RH - 1, T_CHW - 44, 2);
    g_ui_controls.add(T_CX, y, T_CHW, T_RH, ID_TOC_CH_BASE + row, UI_CTL_TAP);
  }
  end_page();
}

/* 选中某个条目：左栏的卷自动跟过去，右栏滚到它。整屏翻页走这里。 */
void TocPage::selectEntry(int entry, bool at_top)
{
  if (!m_reader || entry < 0) return;
  if (m_flat)
  {
    for (int k = 0; k < (int)m_left.size(); k++)
      if (m_left[k] == -1 - (entry / 100)) { m_vol = k; break; }
  }
  else
  {
    int top = entry;
    while (m_reader->tocLevel(top) > m_top)
    {
      const int p = toc_parent(m_reader, top);
      if (p < 0) break;
      top = p;
    }
    for (int k = 0; k < (int)m_left.size(); k++)
      if (m_left[k] == top) { m_vol = k; break; }
    m_expanded = -1;
    const int p = toc_parent(m_reader, entry);
    if (p >= 0 && m_reader->tocLevel(p) > m_top) m_expanded = p;
  }
  if (at_top)
  {
    /* 整屏翻页：目标条目放在右栏第一行 */
    buildRight();
    for (int k = 0; k < (int)m_right.size(); k++)
      if (m_right[k] == entry) { m_scroll = k; return; }
  }
  if (!showEntry(entry)) showEntry(m_left[m_vol]);
}

UiEventResult TocPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_TOOL_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (!m_reader) return UiEventResult::IGNORED;

  /* 没有目录：按全书内容位置跳，不按章节数——不分章节的书也能跳到中间。 */
  if (id >= ID_TOC_PCT_BASE && id < ID_TOC_PCT_BASE + 10)
  {
    m_reader->seekToBookPermille((id - ID_TOC_PCT_BASE) * 100);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_TOC_HERE)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }

  /* 左栏：切换卷 / 分段。叶子卷（附录等）在右栏会列出它自己一条，点那条跳转。 */
  if (id >= ID_TOC_VOL_BASE && id < ID_TOC_VOL_BASE + T_LROWS)
  {
    const int k = m_vol_scroll * T_LROWS + (id - ID_TOC_VOL_BASE);
    if (k < 0 || k >= (int)m_left.size()) return UiEventResult::HANDLED;
    if (k != m_vol)
    {
      m_vol = k;
      m_expanded = -1;
      buildRight();
      m_scroll = 0;
      app.markDirty();
    }
    return UiEventResult::HANDLED;
  }

  /* 右栏：点章节跳过去；点带下层的条目展开 / 收起 */
  if (id >= ID_TOC_CH_BASE && id < ID_TOC_CH_BASE + T_ROWS)
  {
    const int k = m_scroll + (id - ID_TOC_CH_BASE);
    if (k < 0 || k >= (int)m_right.size()) return UiEventResult::HANDLED;
    int idx = m_right[k];
    if (!m_flat && toc_has_children(m_reader, idx))
    {
      m_expanded = (m_expanded == idx) ? -1 : idx;
      buildRight();
      int at = 0;
      for (int q = 0; q < (int)m_right.size(); q++)
        if (m_right[q] == idx) { at = q; break; }
      m_scroll = at > 6 ? at - 6 : 0;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    while (idx >= 0 && m_reader->tocSpine(idx) < 0) idx--;   /* 没有正文的条目退到上一条 */
    if (idx >= 0)
    {
      m_reader->jumpToToc(idx);
      app.requestFullRefresh();
      app.popToPage(m_reader);
    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

/* 拖动滑条：没有目录时按全书位置跳转 */
void TocPage::onDragEnd(UiApp &app, int id, int x, int y)
{
  if (!m_reader) return;
  /* 没有目录时的横向位置滑条：松手后按全书内容位置跳转。 */
  if (id == ID_TOC_POS_SLIDER)
  {
    int pm = (x - 64) * 1000 / 630;
    if (pm < 0) pm = 0;
    if (pm > 1000) pm = 1000;
    m_reader->seekToBookPermille(pm);
    app.markDirty();
    return;
  }
  (void)id;
  (void)x;
  (void)y;
  (void)app;
}

UiEventResult TocPage::onInput(UiApp &app, const UiInput &input)
{
  const bool up = input.gesture == UiGesture::SWIPE_UP;
  const bool down = input.gesture == UiGesture::SWIPE_DOWN;
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (!up && !down) return UiEventResult::IGNORED;
  if (!m_reader || m_reader->tocCount() == 0) return UiEventResult::IGNORED;
  if (input.start_x < T_CX)
  {
    /* 左栏：卷 / 100 章分组很多时上下滑动 */
    const int lpages = ((int)m_left.size() + T_LROWS - 1) / T_LROWS;
    if (up && m_vol_scroll + 1 < lpages) { m_vol_scroll++; app.markDirty(); }
    if (down && m_vol_scroll > 0) { m_vol_scroll--; app.markDirty(); }
    return UiEventResult::HANDLED;
  }
  buildRight();
  const int total = (int)m_right.size();
  bool moved = false;
  if (up)
  {
    if (m_scroll + T_ROWS < total) { m_scroll += T_ROWS; moved = true; }
    else if (m_vol + 1 < (int)m_left.size())
    {
      m_vol++;
      m_expanded = -1;
      buildRight();
      m_scroll = 0;
      moved = true;
    }
  }
  else if (down)
  {
    if (m_scroll >= T_ROWS) { m_scroll -= T_ROWS; moved = true; }
    else if (m_scroll > 0) { m_scroll = 0; moved = true; }
    else if (m_vol > 0)
    {
      m_vol--;
      m_expanded = -1;
      buildRight();
      const int prev_total = (int)m_right.size();
      m_scroll = prev_total > T_ROWS ? ((prev_total - 1) / T_ROWS) * T_ROWS : 0;
      moved = true;
    }
  }
  if (moved)
  {
    const int lpages = ((int)m_left.size() + T_LROWS - 1) / T_LROWS;
    m_vol_scroll = m_vol / T_LROWS;
    if (m_vol_scroll >= lpages) m_vol_scroll = lpages > 0 ? lpages - 1 : 0;
    app.markDirty();
  }
  return UiEventResult::HANDLED;
}


/* ============================ 书签 ============================ */
void BookmarksPage::rebuild()
{
  m_count = 0;
  bookmarks_load();
  const char *path = nullptr;
  if (!m_reader) return;
  extern EpubListState epub_list_state;
  int bi = m_reader->bookIndex();
  if (bi >= 0 && bi < epub_list_state.num_epubs) path = epub_list_state.epub_list[bi].path;
  if (!path) return;
  int total = bookmarks_count();
  for (int i = 0; i < total && m_count < 32; i++)
  {
    if (!strcmp(bookmark_at(i).path, path)) m_map[m_count++] = i;
  }
}

void BookmarksPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  begin_page(renderer);
  const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
  Kk::nav_bar(renderer, "书签", ID_TOOL_BACK);
  /* 导航栏右侧“添加当前页”：与 nav_bar 的标题/返回箭头共用中心 cy=90（原来在 57，高 33px） */
  Kk::text_mid_r(renderer, Kk::W - M, 90, "添加当前页", Kk::T_BODY, false, Kk::INK);
  g_ui_controls.add(Kk::W - M - 220, 56, 220, 60, ID_BM_ADD, UI_CTL_TAP);

  rebuild();
  if (m_count == 0)
  {
    draw_empty(renderer, Kk::IC_BOOKMARK, "还没有书签", "点右上角“添加当前页”");
    end_page();
    return;
  }

  int pages = (m_count + BM_ROWS - 1) / BM_ROWS;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;

  const int rh = 88;
  const int shown = m_count - m_page * BM_ROWS;
  const int n = shown < BM_ROWS ? shown : BM_ROWS;
  for (int i = 0; i < n; i++)
  {
    const int k = m_page * BM_ROWS + i;
    const BookmarkEntry &e = bookmark_at(m_map[k]);
    const int ry = LIST_Y + i * rh;
    Kk::icon(renderer, Kk::IC_BOOKMARK, M + 28, ry + 44, 28, Kk::INK);
    Kk::text_fit(renderer, M + 60, ry + 14, CW - 60 - 68, e.title[0] ? e.title : "未命名",
                 Kk::T_CALLOUT, false, Kk::INK);
    char sub[64];
    char pct[24];
    book_progress_format(pct, (int)sizeof(pct), e.permille);
    rt_snprintf(sub, sizeof(sub), "第 %d 章 · 已读 %s", e.section + 1, pct);
    Kk::text(renderer, M + 60, ry + 44, sub, Kk::T_FOOTNOTE, false, Kk::INK);
    Kk::icon_button(renderer, M + CW - 36, ry + rh / 2, 44, Kk::IC_MINUS, 20);
    g_ui_controls.add(M + CW - 68, ry, 68, rh, ID_BM_DEL_BASE + i, UI_CTL_TAP);
    g_ui_controls.add(M, ry, CW - 68, rh, ID_BM_ROW_BASE + i, UI_CTL_TAP);
    if (i < n - 1) Kk::separator(renderer, M, ry + rh - 2, CW, 60);
  }
  /* 页码圆点只做指示（id_base < 0）：不可点，避免注册出来的 id 与本页控件 id 撞号 */
  Kk::page_dots(renderer, LIST_Y + rh * n + 24, pages, m_page, -1);
  end_page();
}

UiEventResult BookmarksPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_TOOL_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_BM_ADD)
  {
    if (m_reader)
    {
      extern EpubListState epub_list_state;
      int bi = m_reader->bookIndex();
      const char *path = (bi >= 0 && bi < epub_list_state.num_epubs)
                             ? epub_list_state.epub_list[bi].path : "";
      bookmarks_toggle(path, m_reader->bookTitle(), m_reader->currentSection(),
                       m_reader->currentPage(), m_reader->chapterOffset(),
                       (uint16_t)m_reader->bookProgressPermille());
      m_page = 0;
      app.markDirty();
    }
    return UiEventResult::HANDLED;
  }
  if (id >= ID_BM_DEL_BASE && id < ID_BM_DEL_BASE + BM_ROWS)
  {
    int k = m_page * BM_ROWS + (id - ID_BM_DEL_BASE);
    if (k >= 0 && k < m_count)
    {
      bookmarks_remove(m_map[k]);
      app.markDirty();
    }
    return UiEventResult::HANDLED;
  }
  if (id >= ID_BM_ROW_BASE && id < ID_BM_ROW_BASE + BM_ROWS)
  {
    int k = m_page * BM_ROWS + (id - ID_BM_ROW_BASE);
    if (k >= 0 && k < m_count && m_reader)
    {
      const BookmarkEntry &e = bookmark_at(m_map[k]);
    m_reader->jumpToBookmark(e.section, e.page, e.offset, e.permille);
      app.requestFullRefresh();
      app.requestPop(1);
    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult BookmarksPage::onInput(UiApp &app, const UiInput &input)
{
  (void)app;
  int pages = (m_count + BM_ROWS - 1) / BM_ROWS;
  if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages) { m_page++; return UiEventResult::HANDLED; }
  if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0) { m_page--; return UiEventResult::HANDLED; }
  return UiEventResult::IGNORED;
}

/* ============================ 书籍信息 ============================ */

void BookInfoPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  begin_page(renderer);
  Renderer *r = renderer;
  const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
  Kk::nav_bar(r, "书籍信息", ID_TOOL_BACK);

  const char *path = "";
  if (m_reader)
  {
    const int bi = m_reader->bookIndex();
    if (bi >= 0 && bi < epub_list_state.num_epubs) path = epub_list_state.epub_list[bi].path;
  }
  char fmt[16] = "EPUB";
  const char *dot = strrchr(path, '.');
  if (dot && dot[1])
  {
    int k = 0;
    for (int i = 1; dot[i] && k < 7; i++)
      fmt[k++] = (dot[i] >= 'a' && dot[i] <= 'z') ? (char)(dot[i] - 32) : dot[i];
    fmt[k] = '\0';
  }
  bookmarks_load();
  int marks = 0;
  for (int i = 0; i < bookmarks_count(); i++)
    if (!strcmp(bookmark_at(i).path, path)) marks++;

  struct Row { const char *label; char value[160]; };
  Row rows[7];
  rows[0].label = "书名";
  snprintf(rows[0].value, sizeof(rows[0].value), "%s", m_reader ? m_reader->bookTitle() : "");
  rows[1].label = "格式";
  snprintf(rows[1].value, sizeof(rows[1].value), "%s", fmt);
  rows[2].label = "章节";
  snprintf(rows[2].value, sizeof(rows[2].value), "%d 章", m_reader ? m_reader->tocCount() : 0);
  rows[3].label = "当前章节";
  snprintf(rows[3].value, sizeof(rows[3].value), "第 %d 章",
           m_reader ? m_reader->currentSection() + 1 : 0);
  rows[4].label = "全书进度";
  book_progress_format(rows[4].value, (int)sizeof(rows[4].value),
                       m_reader ? m_reader->bookProgressPermille() : 0);
  rows[5].label = "书签";
  snprintf(rows[5].value, sizeof(rows[5].value), "%d 条", marks);
  rows[6].label = "本次阅读";
  snprintf(rows[6].value, sizeof(rows[6].value), "%d 分钟 · %d 页",
           m_reader ? m_reader->sessionMinutes() : 0, m_reader ? m_reader->pagesTurned() : 0);

  const int PY = 144, RH = 80, N = 7;
  Kk::panel(r, M, PY, CW, RH * N, 30, Kk::G_CARD);
  for (int i = 0; i < N; i++)
  {
    const int ry = PY + i * RH, cy = ry + RH / 2;
    Kk::text(r, 72, cy - 11, rows[i].label, 22, false, Kk::INK);
    Kk::text_fit(r, 250, cy - 11, 436, rows[i].value, 22, true, Kk::INK);
    if (i < N - 1) Kk::rule_full(r, M, ry + RH - 1, CW, Kk::G_RULE);
  }
  end_page();
}

UiEventResult BookInfoPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_TOOL_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult BookInfoPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

/* ============================ 统计 ============================ */

void ReaderStatsPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  begin_page(renderer);
  Renderer *r = renderer;
  Kk::nav_bar(r, "阅读统计", ID_TOOL_BACK);
  /* 书名限宽 336，避免长书名与左侧「阅读统计」标题相撞。 */
  if (m_reader)
  {
    const char *bt = m_reader->bookTitle();
    if (bt && bt[0])
    {
      if (Kk::text_width(r, bt, 22, false) <= 336)
        Kk::text_mid_r(r, 726, 90, bt, 22, false, Kk::INK);
      else
        Kk::text_fit(r, 726 - 336, 90 - 11, 336, bt, 22, false, Kk::INK);
    }
  }

  /* 三格数字卡：32..726，圆角 30，2px 黑描边 */
  const int hx = 32, hy = 144, hw = 694, hh = 196;
  Kk::fill(r, hx, hy, hw, hh, 30, Kk::PAPER);
  ui_round_stroke_ring(r, hx, hy, hw, hh, 30, 2, Kk::INK);
  struct Stat { const char *label; char value[32]; };
  Stat st[3];
  rt_snprintf(st[0].value, sizeof(st[0].value), "%d 分钟", m_reader ? m_reader->sessionMinutes() : 0);
  rt_snprintf(st[1].value, sizeof(st[1].value), "%d 次", m_reader ? m_reader->pagesTurned() : 0);
  book_progress_format(st[2].value, (int)sizeof(st[2].value),
                       m_reader ? m_reader->bookProgressPermille() : 0);
  st[0].label = "本次阅读";
  st[1].label = "翻页";
  st[2].label = "全书进度";
  const int cell = hw / 3;
  for (int i = 0; i < 3; ++i)
  {
    const int cx = hx + cell * i + cell / 2;
    if (i) r->fill_rect(hx + cell * i - 1, hy + 42, 2, hh - 84, Kk::INK);
    Kk::text_mid_c(r, cx, hy + 82, st[i].value, 42, true, Kk::INK);
    Kk::text_mid_c(r, cx, hy + 146, st[i].label, 22, false, Kk::INK);
  }

  /* 本次阅读：行卡片 */
  Kk::text_mid(r, T_LX + 40, 388, "本次阅读", 22, true, Kk::INK);
  char v[32], v2[32], v3[48];
  struct Row { const char *label; const char *value; };
  rt_snprintf(v, sizeof(v), "第 %d 章", m_reader ? m_reader->currentSection() + 1 : 0);
  {
    const char *path = "";
    if (m_reader)
    {
      const int bi = m_reader->bookIndex();
      if (bi >= 0 && bi < epub_list_state.num_epubs) path = epub_list_state.epub_list[bi].path;
    }
    int marks = 0;
    const int bm_total = bookmarks_count();
    for (int i = 0; i < bm_total; ++i)
      if (path && path[0] && !strcmp(bookmark_at(i).path, path)) ++marks;
    rt_snprintf(v2, sizeof(v2), "%d 个", marks);
  }
  rt_snprintf(v3, sizeof(v3), "%d 分钟 · %d 页", reading_stats_minutes(), reading_stats_pages());
  Row rows[3] = {{"当前章节", v}, {"书签数量", v2}, {"累计阅读", v3}};
  const int ry = 404, rh = 68;
  Kk::fill(r, 32, ry, 694, rh * 3, 30, Kk::PAPER);
  ui_round_stroke_ring(r, 32, ry, 694, rh * 3, 30, 2, Kk::INK);
  for (int i = 0; i < 3; ++i)
  {
    const int cy = ry + i * rh + rh / 2;
    Kk::text_mid(r, 72, cy, rows[i].label, 24, true, Kk::INK);
    Kk::text_mid_r(r, 686, cy, rows[i].value, 22, false, Kk::INK);
    if (i < 2) r->fill_rect(72, ry + (i + 1) * rh - 1, 614, 2, Kk::INK);
  }
  Kk::text_mid(r, 32, 660, "统计自本次打开本书起计算；累计阅读跨书累计。", 22, false, Kk::INK);
  end_page();
}

UiEventResult ReaderStatsPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_TOOL_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
