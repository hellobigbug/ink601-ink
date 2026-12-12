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

const int TOC_ROWS = 10;
const int BM_ROWS = 7;

void draw_header(Renderer *r, const char *title)
{
  const int M = Kk::MARGIN;
  Kk::icon_button(r, M + 26, 88, 52, Kk::IC_CHEVRON_L, 24, true, Kk::INK);
  g_ui_controls.add(M, 62, 52, 52, ID_TOOL_BACK, UI_CTL_TAP);
  Kk::text_c(r, Kk::W / 2, 70, title, 30, false, Kk::INK);
}

void draw_pager_text(Renderer *r, int page, int pages)
{
  char pg[24];
  rt_snprintf(pg, sizeof(pg), "%d / %d", page + 1, pages < 1 ? 1 : pages);
  Kk::text_c(r, Kk::W / 2, 892, pg, Kk::PX_SMALL, false, Kk::SUBTLE);
}
}

/* ============================ 目录 ============================ */
void TocPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  const int saved = epd_font_ft_get_size();
  ui_gray_begin();
  const int M = Kk::MARGIN;
  const int CW = Kk::W - M * 2;

  draw_header(renderer, "目录");
  int count = m_reader ? m_reader->tocCount() : 0;
  if (count == 0)
  {
    Kk::text_c(renderer, Kk::W / 2, 420, "这本书没有目录信息", Kk::PX_BODY, false, Kk::SUBTLE);
    epd_font_ft_set_size(saved);
    ui_gray_end();
    return;
  }
  int pages = (count + TOC_ROWS - 1) / TOC_ROWS;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;

  const int LY = 150, RH = 72, GAPY = 6;
  int start = m_page * TOC_ROWS;
  for (int i = 0; i < TOC_ROWS; i++)
  {
    int idx = start + i;
    if (idx >= count) break;
    int ry = LY + i * (RH + GAPY);
    Kk::card(renderer, M, ry, CW, RH, Kk::R_ROW);
    Kk::text_fit(renderer, M + 24, ry + 22, CW - 100, m_reader->tocTitle(idx), 22, false,
                 Kk::INK);
    char sub[32];
    rt_snprintf(sub, sizeof(sub), "第 %d 节", idx + 1);
    Kk::text_r(renderer, Kk::W - M - 24, ry + (RH - 22) / 2 - 2, sub, 22,
               false, Kk::SUBTLE);
    g_ui_controls.add(M, ry, CW, RH, ID_TOC_ROW_BASE + i, UI_CTL_TAP);
  }
  draw_pager_text(renderer, m_page, pages);
  epd_font_ft_set_size(saved);
  ui_gray_end();
}

UiEventResult TocPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_TOOL_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TOC_ROW_BASE && id < ID_TOC_ROW_BASE + TOC_ROWS)
  {
    int idx = m_page * TOC_ROWS + (id - ID_TOC_ROW_BASE);
    int spine = m_reader ? m_reader->tocSpine(idx) : -1;
    if (spine >= 0)
    {
      m_reader->jumpToSection(spine);
      app.requestFullRefresh();
      app.requestPop(1);
    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult TocPage::onInput(UiApp &app, const UiInput &input)
{
  (void)app;
  int count = m_reader ? m_reader->tocCount() : 0;
  int pages = (count + TOC_ROWS - 1) / TOC_ROWS;
  if (input.gesture == UiGesture::SWIPE_UP)
  {
    if (m_page + 1 < pages) m_page++;
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    if (m_page > 0) m_page--;
    return UiEventResult::HANDLED;
  }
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
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  const int saved = epd_font_ft_get_size();
  ui_gray_begin();
  const int M = Kk::MARGIN;
  const int CW = Kk::W - M * 2;

  draw_header(renderer, "书签");

  /* 右侧「添加当前页」胶囊 */
  {
    const int w = 128, h = 48;
    int x = Kk::W - M - w, y = 64;
    renderer->needs_gray(Kk::INK);
    ui_round_fill(renderer, x, y, w, h, h / 2, Kk::INK);
    Kk::text_c(renderer, x + w / 2, y + (h - 24) / 2 - 2, "添加书签", 22, false, Kk::PAPER);
    g_ui_controls.add(x, y, w, h, ID_BM_ADD, UI_CTL_TAP);
  }

  rebuild();
  if (m_count == 0)
  {
    Kk::icon(renderer, Kk::IC_BOOKMARK, Kk::W / 2, 390, 76, Kk::GHOST);
    Kk::text_c(renderer, Kk::W / 2, 460, "还没有书签", Kk::PX_BODY, false, Kk::SUBTLE);
    Kk::text_c(renderer, Kk::W / 2, 498, "阅读时点右上角「添加书签」", Kk::PX_SMALL, false,
               Kk::SUBTLE);
    epd_font_ft_set_size(saved);
    ui_gray_end();
    return;
  }

  int pages = (m_count + BM_ROWS - 1) / BM_ROWS;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;

  const int LY = 150, RH = 84, GAPY = 8;
  int start = m_page * BM_ROWS;
  for (int i = 0; i < BM_ROWS; i++)
  {
    int k = start + i;
    if (k >= m_count) break;
    const BookmarkEntry &e = bookmark_at(m_map[k]);
    int ry = LY + i * (RH + GAPY);
    Kk::card(renderer, M, ry, CW, RH, Kk::R_ROW);
    Kk::text_fit(renderer, M + 24, ry + 12, CW - 130, e.title[0] ? e.title : "未命名", 22,
                 false, Kk::INK);
    char sub[64];
    rt_snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页", e.section + 1, e.page + 1);
    Kk::text(renderer, M + 24, ry + 48, sub, 22, false, Kk::SUBTLE);
    /* 右侧删除 */
    renderer->fill_circle(Kk::W - M - 34, ry + RH / 2, 18, Kk::PAPER);
    Kk::icon(renderer, Kk::IC_MINUS, Kk::W - M - 34, ry + RH / 2, 18, Kk::SUBTLE);
    g_ui_controls.add(Kk::W - M - 52, ry + RH / 2 - 18, 36, 36, ID_BM_DEL_BASE + i,
                      UI_CTL_TAP);
    g_ui_controls.add(M, ry, CW - 64, RH, ID_BM_ROW_BASE + i, UI_CTL_TAP);
  }
  draw_pager_text(renderer, m_page, pages);
  epd_font_ft_set_size(saved);
  ui_gray_end();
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
                       m_reader->currentPage());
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
      m_reader->jumpToBookmark(e.section, e.page);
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
  if (input.gesture == UiGesture::SWIPE_UP)
  {
    if (m_page + 1 < pages) m_page++;
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    if (m_page > 0) m_page--;
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

/* ============================ 统计 ============================ */
void ReaderStatsPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  const int saved = epd_font_ft_get_size();
  ui_gray_begin();
  const int M = Kk::MARGIN;
  const int CW = Kk::W - M * 2;
  draw_header(renderer, "阅读统计");

  const char *title = m_reader ? m_reader->bookTitle() : "";
  Kk::text_fit(renderer, M, 150, CW, title, 30, true, Kk::INK);
  char sub[64];
  rt_snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页", m_reader ? m_reader->currentSection() + 1 : 0,
              m_reader ? m_reader->currentPage() + 1 : 0);
  Kk::text(renderer, M, 196, sub, Kk::PX_SMALL, false, Kk::SUBTLE);

  /* 三张数据卡 */
  const int CY = 250, CH = 150, GAP = 14;
  const int w = (CW - GAP * 2) / 3;
  struct Stat { const char *label; char value[24]; };
  Stat st[3];
  rt_snprintf(st[0].value, sizeof(st[0].value), "%d", m_reader ? m_reader->sessionMinutes() : 0);
  rt_snprintf(st[1].value, sizeof(st[1].value), "%d", m_reader ? m_reader->pagesTurned() : 0);
  rt_snprintf(st[2].value, sizeof(st[2].value), "%d%%", m_reader ? m_reader->bookProgressPct() : 0);
  st[0].label = "分钟";
  st[1].label = "次翻页";
  st[2].label = "本章进度";
  for (int i = 0; i < 3; i++)
  {
    int x = M + i * (w + GAP);
    Kk::card(renderer, x, CY, w, CH, Kk::R_CARD);
    Kk::text_c(renderer, x + w / 2, CY + 30, st[i].value, 44, true, Kk::INK);
    Kk::text_c(renderer, x + w / 2, CY + 96, st[i].label, Kk::PX_SMALL, false, Kk::SUBTLE);
  }

  /* 进度条 */
  Kk::text(renderer, M, 438, "阅读进度", Kk::PX_SMALL, false, Kk::SUBTLE);
  Kk::progress(renderer, M, 470, CW, 14, m_reader ? m_reader->bookProgressPct() : 0);

  /* 列表 */
  const int LY = 530, RH = 76;
  Kk::card(renderer, M, LY, CW, RH * 3, Kk::R_CARD);
  char v[32];
  rt_snprintf(v, sizeof(v), "%d", m_reader ? m_reader->currentSection() + 1 : 0);
  Kk::row(renderer, M, LY, CW, RH, Kk::IC_TOC, "当前章节", v, false, false);
  rt_snprintf(v, sizeof(v), "%d", bookmarks_count());
  Kk::row(renderer, M, LY + RH, CW, RH, Kk::IC_BOOKMARK, "书签数量", v, false, false);
  rt_snprintf(v, sizeof(v), "%d", m_reader ? m_reader->pagesTurned() + 1 : 0);
  Kk::row(renderer, M, LY + RH * 2, CW, RH, Kk::IC_STATS, "本次已读页数", v, false, false);

  Kk::text_c(renderer, Kk::W / 2, 830, "统计为本次打开本书的会话数据", Kk::PX_TINY, false,
             Kk::SUBTLE);
  epd_font_ft_set_size(saved);
  ui_gray_end();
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
