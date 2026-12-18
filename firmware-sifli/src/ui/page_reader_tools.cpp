#include "page_reader_tools.h"

#include <rtthread.h>
#include <string.h>
#include <stdio.h>

#include "Renderer/Renderer.h"
#include "page_reader.h"
#include "bookmarks.h"
#include "EpubList/EpubList.h"
#include "kk_ui.h"

namespace
{
const int ID_TOOL_BACK = 2300;
const int ID_TOC_ROW_BASE = 2310;
const int ID_BM_ADD = 2320;
const int ID_BM_ROW_BASE = 2330;
const int ID_BM_DEL_BASE = 2350;
const int ID_TOC_JUMP_M100 = 2360, ID_TOC_JUMP_M10 = 2361, ID_TOC_JUMP_P10 = 2362, ID_TOC_JUMP_P100 = 2363;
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
  r->clear_screen();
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
/* 长篇小说的目录是“卷 > 章”两层甚至更多层。全部平铺会有上千行没法翻，
 * 所以默认只列出卷，点开一卷再显示其中的章；打开目录时自动定位并展开当前所在的卷。 */
void TocPage::rebuild()
{
  m_visible.clear();
  if (!m_reader) return;
  const int n = m_reader->tocCount();
  int volume = -1;
  for (int i = 0; i < n; i++)
  {
    if (m_reader->tocLevel(i) <= 0)
    {
      volume = i;
      m_visible.push_back(i);
    }
    else if (volume == m_expanded)
    {
      m_visible.push_back(i);
    }
  }
}

int TocPage::currentTocIndex()
{
  if (!m_reader) return -1;
  const int n = m_reader->tocCount();
  const int cur = m_reader->currentSection();
  for (int i = 0; i < n; i++)
    if (m_reader->tocSpine(i) == cur) return i;
  return -1;
}

void TocPage::jumpToc(int index)
{
  if (!m_reader) return;
  const int n = m_reader->tocCount();
  if (index < 0) index = 0;
  if (index >= n) index = n - 1;
  while (index >= 0 && m_reader->tocSpine(index) < 0) index--;
  if (index >= 0) m_reader->jumpToToc(index);
}

void TocPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  begin_page(renderer);
  Renderer *r = renderer;
  Kk::nav_bar(r, "目录", ID_TOOL_BACK);

  int count = m_reader ? m_reader->tocCount() : 0;
  if (count == 0)
  {
    draw_empty(r, Kk::IC_TOC, "这本书没有目录", nullptr);
    end_page();
    return;
  }

  if (!m_init)
  {
    m_init = true;
    const int cur = m_reader->currentSection();
    m_hit = -1;
    for (int i = 0; i < count && m_hit < 0; i++)
      if (m_reader->tocSpine(i) == cur) m_hit = i;
    if (m_hit >= 0)
    {
      int v = m_hit;
      while (v > 0 && m_reader->tocLevel(v) > 0) v--;
      m_expanded = v;
    }
    m_pct = m_reader->bookProgressPct();
  }
  rebuild();
  if (m_hit >= 0)
  {
    for (int k = 0; k < (int)m_visible.size(); k++)
      if (m_visible[k] == m_hit) { m_page = k / TOC_ROWS; break; }
    m_hit = -1;
  }
  int pages = ((int)m_visible.size() + TOC_ROWS - 1) / TOC_ROWS;
  if (pages < 1) pages = 1;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;

  const int cur = m_reader->currentSection();
  Kk::text_fit(r, 64, 136, 560, m_reader->bookTitle(), 20, false, Kk::G_MUTE);
  char pg[32];
  rt_snprintf(pg, sizeof(pg), "%d / %d", m_page + 1, pages);
  Kk::text_r(r, 694, 136, pg, 20, false, Kk::G_MUTE);

  const int list_y = 170, rh = 88;
  const int shown = (int)m_visible.size() - m_page * TOC_ROWS;
  const int rows = shown < TOC_ROWS ? shown : TOC_ROWS;
  Kk::panel(r, 32, list_y, 694, rh * rows, 8, Kk::G_CARD);
  for (int row = 0; row < rows; row++)
  {
    const int idx = m_visible[m_page * TOC_ROWS + row];
    const int ry = list_y + row * rh;
    const int cy = ry + rh / 2;
    const int level = m_reader->tocLevel(idx);
    const bool here = (m_reader->tocSpine(idx) == cur);
    const bool has_children = (level == 0 && idx + 1 < count && m_reader->tocLevel(idx + 1) > 0);
    if (here)
    {
      Kk::fill(r, 38, ry + 4, 682, rh - 8, 6, Kk::PAPER);
      Kk::fill(r, 58, ry + 22, 5, 44, 2, Kk::INK);
    }
    int right = 688;
    if (has_children)
    {
      Kk::icon(r, idx == m_expanded ? Kk::IC_CHEVRON_D : Kk::IC_CHEVRON_R,
               688, cy, 22, Kk::INK);
      right -= 44;
    }
    const int indent = level > 4 ? 4 : (level < 0 ? 0 : level);
    const int x = (level == 0 ? 72 : 88) + indent * 8;
    Kk::text_fit(r, x, cy - 11, right - x, m_reader->tocTitle(idx),
                 level == 0 ? 22 : 20, level == 0 || here, Kk::INK);
    if (row < rows - 1) Kk::rule_full(r, 32, ry + rh - 1, 694, Kk::G_RULE);
    g_ui_controls.add(32, ry, 694, rh, ID_TOC_ROW_BASE + row, UI_CTL_TAP);
  }

  /* 快捷跳转卡片：±100 / ±10 章 + 百分比 */
  Kk::panel(r, 32, 806, 694, 194, 8, Kk::G_CARD);
  Kk::text(r, 64, 822, "章节跳转", 20, true, Kk::G_SUB);
  const struct { const char *label; int id; int delta; } jb[4] = {
      {"−100 章", ID_TOC_JUMP_M100, -100}, {"−10 章", ID_TOC_JUMP_M10, -10},
      {"+10 章", ID_TOC_JUMP_P10, 10}, {"+100 章", ID_TOC_JUMP_P100, 100}};
  for (int i = 0; i < 4; i++)
  {
    const int bx = 64 + i * 156;
    Kk::fill(r, bx, 846, 146, 46, 10, Kk::PAPER);
    Kk::text_c(r, bx + 73, 858, jb[i].label, 20, true, Kk::INK);
    g_ui_controls.add(bx, 846, 146, 46, jb[i].id, UI_CTL_TAP);
  }
  Kk::text(r, 64, 910, "进度跳转", 20, true, Kk::G_SUB);
  char pb[16];
  rt_snprintf(pb, sizeof(pb), "%d%%", m_pct);
  Kk::text_r(r, 678, 908, pb, 20, true, Kk::INK);
  Kk::level_bar(r, 64, 964, 614, m_pct, ID_TOC_PCT_MINUS, ID_TOC_PCT_PLUS, ID_TOC_PCT_BAR);
  end_page();
}

UiEventResult TocPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)y;
  if (id == ID_TOOL_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (m_reader && id >= ID_TOC_JUMP_M100 && id <= ID_TOC_JUMP_P100)
  {
    const int delta = id == ID_TOC_JUMP_M100 ? -100 : id == ID_TOC_JUMP_M10 ? -10 :
                      id == ID_TOC_JUMP_P10 ? 10 : 100;
    int cur = currentTocIndex();
    if (cur < 0) cur = 0;
    jumpToc(cur + delta);
    app.requestFullRefresh();
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (m_reader && (id == ID_TOC_PCT_MINUS || id == ID_TOC_PCT_PLUS || id == ID_TOC_PCT_BAR))
  {
    if (id == ID_TOC_PCT_MINUS) { if (m_pct > 0) m_pct--; }
    else if (id == ID_TOC_PCT_PLUS) { if (m_pct < 100) m_pct++; }
    else
    {
      const int pct = Kk::level_bar_value_at(64, 614, x);
      if (pct >= 0) m_pct = pct;
      const int n = m_reader->tocCount();
      if (n > 0)
      {
        jumpToc((n - 1) * m_pct / 100);
        app.requestFullRefresh();
        app.requestPop(1);
        return UiEventResult::HANDLED;
      }
    }
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_TOOL_BACK + 9000)
  {
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TOC_ROW_BASE && id < ID_TOC_ROW_BASE + 7 && m_reader)
  {
    const int k = m_page * 7 + (id - ID_TOC_ROW_BASE);
    if (k < 0 || k >= (int)m_visible.size()) return UiEventResult::HANDLED;
    const int idx = m_visible[k];
    const int n = m_reader->tocCount();
    const bool has_children = (m_reader->tocLevel(idx) == 0 && idx + 1 < n &&
                               m_reader->tocLevel(idx + 1) > 0);
    if (has_children)
    {
      m_expanded = (idx == m_expanded) ? -1 : idx;
    }
    else
    {
      int spine = m_reader->tocSpine(idx);
      if (spine >= 0)
      {
        m_reader->jumpToToc(idx);
        app.requestFullRefresh();
        app.requestPop(1);
        return UiEventResult::HANDLED;
      }
    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult TocPage::onInput(UiApp &app, const UiInput &input)
{
  (void)app;
  rebuild();
  const int pages = ((int)m_visible.size() + 6) / 7;
  if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages) { m_page++; return UiEventResult::HANDLED; }
  if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0) { m_page--; return UiEventResult::HANDLED; }
  return UiEventResult::IGNORED;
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
  /* 导航栏右侧“添加当前页” */
  Kk::text_r(renderer, Kk::W - M, (Kk::NAV_H - Kk::T_BODY) / 2, "添加当前页", Kk::T_BODY, false,
             Kk::INK);
  g_ui_controls.add(Kk::W - M - 220, 0, 220, Kk::NAV_H, ID_BM_ADD, UI_CTL_TAP);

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
    rt_snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页", e.section + 1, e.page + 1);
    Kk::text(renderer, M + 60, ry + 44, sub, Kk::T_FOOTNOTE, false, Kk::INK);
    Kk::icon_button(renderer, M + CW - 36, ry + rh / 2, 44, Kk::IC_MINUS, 20);
    g_ui_controls.add(M + CW - 68, ry, 68, rh, ID_BM_DEL_BASE + i, UI_CTL_TAP);
    g_ui_controls.add(M, ry, CW - 68, rh, ID_BM_ROW_BASE + i, UI_CTL_TAP);
    if (i < n - 1) Kk::separator(renderer, M, ry + rh - 2, CW, 60);
  }
  Kk::page_dots(renderer, LIST_Y + rh * n + 24, pages, m_page, 0);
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
                       m_reader->currentPage(), m_reader->chapterOffset());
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
      m_reader->jumpToBookmark(e.section, e.page, e.offset);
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

/* ============================ 统计 ============================ */
void ReaderStatsPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  begin_page(renderer);
  const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
  Kk::nav_bar(renderer, "阅读统计", ID_TOOL_BACK);

  /* 三个大数字 */
  struct Stat { const char *label; char value[24]; };
  Stat st[3];
  rt_snprintf(st[0].value, sizeof(st[0].value), "%d", m_reader ? m_reader->sessionMinutes() : 0);
  rt_snprintf(st[1].value, sizeof(st[1].value), "%d", m_reader ? m_reader->pagesTurned() : 0);
  rt_snprintf(st[2].value, sizeof(st[2].value), "%d%%", m_reader ? m_reader->bookProgressPct() : 0);
  st[0].label = "分钟";
  st[1].label = "次翻页";
  st[2].label = "全书进度";
  const int CY = LIST_Y, CH = 150;
  const int cw = CW / 3;
  for (int i = 0; i < 3; i++)
  {
    const int cx = M + cw * i + cw / 2;
    if (i) ui_round_fill(renderer, M + cw * i - 1, CY + Kk::SP_4, 4, CH - Kk::SP_5, 2, Kk::INK);
    Kk::text_c(renderer, cx, CY + 30, st[i].value, Kk::T_TITLE1, true, Kk::INK);
    Kk::text_c(renderer, cx, CY + 88, st[i].label, Kk::T_FOOTNOTE, false, Kk::INK);
  }

  /* 明细 */
  char v[32];
  const int LY = CY + CH + Kk::SP_6;
  const int rh = Kk::ROW_H_PLAIN;
  Kk::group_header(renderer, LY - Kk::SP_4, "本次阅读");
  struct { const char *label; const char *value; } rows[3];
  rt_snprintf(v, sizeof(v), "%d", m_reader ? m_reader->currentSection() + 1 : 0);
  rows[0] = {"当前章节", v};
  char v2[32];
  rt_snprintf(v2, sizeof(v2), "%d", bookmarks_count());
  rows[1] = {"书签数量", v2};
  char v3[32];
  rt_snprintf(v3, sizeof(v3), "%d", m_reader ? m_reader->pagesTurned() + 1 : 0);
  rows[2] = {"本次已读页数", v3};
  for (int i = 0; i < 3; i++)
  {
    const int ry = LY + i * rh;
    const int cy = ry + rh / 2;
    Kk::text(renderer, M + 20, cy - Kk::T_BODY / 2, rows[i].label, Kk::T_BODY, false, Kk::INK);
    Kk::text_r(renderer, M + CW - 20, cy - Kk::T_CALLOUT / 2, rows[i].value, Kk::T_CALLOUT,
               false, Kk::INK);
    if (i < 2) Kk::separator(renderer, M, ry + rh - 2, CW, 20);
  }
  ui_rule_bar(renderer, M, LY + rh * 3 - Kk::HAIR, CW, Kk::INK);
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
