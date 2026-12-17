#include "overlay_reader_toolbar.h"

#include <rtthread.h>
#include <stdio.h>

#include "page_reader.h"
#include "page_reading_settings.h"
#include "page_reader_tools.h"
#include "reading_settings.h"
#include "Renderer/Renderer.h"
#include "kk_ui.h"

namespace
{
const int ID_BG = 802;
const int ID_TOOL_TOC = 803;
const int ID_TOOL_BOOKMARK = 804;
const int ID_TOOL_STATS = 805;
const int ID_TOOL_SETTINGS = 806;
const int ID_TOOL_HOME = 807;
const int ID_PG_PREV = 810;
const int ID_PG_NEXT = 811;
const int ID_PG_SLIDER = 812;

const int SHEET_H = 303;
const int SLIDER_X0 = 72;
const int SLIDER_X1 = Kk::W - 72;
}

ReaderToolbarPage::ReaderToolbarPage(PageReader *readerPage) : m_page(readerPage) {}

int ReaderToolbarPage::fontBold() const
{
  return reading_settings_get_bold();
}

int ReaderToolbarPage::uiFontSize() const
{
  return reading_settings_get_size();
}

float ReaderToolbarPage::uiLineSpacing() const
{
  return reading_settings_get_spacing() / 10.0f;
}

void ReaderToolbarPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  const int W = Kk::W;
  const int M = 32;
  const int CW = W - 2 * M;
  const int SY = Kk::SAFE_BOTTOM - SHEET_H;

  /* 只覆盖正文底部；保护区不放操作内容。 */
  renderer->fill_rect(0, SY, W, Kk::H - SY, Kk::PAPER);
  renderer->fill_rect(0, SY, W, Kk::HAIR, Kk::INK);
  g_ui_controls.add(0, 0, W, SY, ID_BG, UI_CTL_TAP);

  const int pages = m_page ? m_page->pagesInSection() : 0;
  const int cur = m_page ? m_page->currentPage() : 0;
  int value = pages > 1 ? cur * 100 / (pages - 1) : 100;
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  char pg[48];
  if (pages > 0)
    rt_snprintf(pg, sizeof(pg), "%d / %d 页", cur + 1, pages);
  else
    rt_snprintf(pg, sizeof(pg), "正在排版…");
  Kk::text(renderer, M, SY + 30, m_page && m_page->chapterIsWindowed() ? "本段进度" : "本章进度",
           Kk::T_FOOTNOTE, false, Kk::INK);
  Kk::text_r(renderer, W - M, SY + 30, pg, Kk::T_FOOTNOTE, false, Kk::INK);

  /* 滑轨与翻页按钮的命中区互不重叠；跳页仍只在拖动结束时执行。 */
  const int cy = SY + 89;
  const int knob = SLIDER_X0 + (SLIDER_X1 - SLIDER_X0) * value / 100;
  Kk::icon(renderer, Kk::IC_CHEVRON_L, 42, cy, 26, Kk::INK);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, W - 42, cy, 26, Kk::INK);
  renderer->fill_rect(SLIDER_X0, cy - 1, SLIDER_X1 - SLIDER_X0, 2, Kk::INK);
  if (knob > SLIDER_X0) renderer->fill_rect(SLIDER_X0, cy - 3, knob - SLIDER_X0, 6, Kk::INK);
  renderer->fill_circle(knob, cy, 13, Kk::INK);
  renderer->fill_circle(knob, cy, 9, Kk::PAPER);
  g_ui_controls.add(14, cy - 28, 56, 56, ID_PG_PREV, UI_CTL_TAP);
  g_ui_controls.add(SLIDER_X0, cy - 28, SLIDER_X1 - SLIDER_X0, 56,
                    ID_PG_SLIDER, UI_CTL_DRAG);
  g_ui_controls.add(W - 70, cy - 28, 56, 56, ID_PG_NEXT, UI_CTL_TAP);

  struct Item { Kk::Icon ic; const char *label; int id; };
  const Item items[5] = {
      {Kk::IC_TOC, "目录", ID_TOOL_TOC},
      {Kk::IC_BOOKMARK, "书签", ID_TOOL_BOOKMARK},
      {Kk::IC_FONT, "排版", ID_TOOL_SETTINGS},
      {Kk::IC_STATS, "统计", ID_TOOL_STATS},
      {Kk::IC_BOOK, "书库", ID_TOOL_HOME}};
  renderer->fill_rect(M, SY + 136, CW, Kk::HAIR, Kk::INK);
  for (int i = 0; i < 5; i++)
  {
    const int x0 = M + CW * i / 5;
    const int x1 = M + CW * (i + 1) / 5;
    const int cx = (x0 + x1) / 2;
    if (items[i].id == ID_TOOL_SETTINGS)
      Kk::text_c(renderer, cx, SY + 166, "Aa", Kk::T_TITLE2, true, Kk::INK);
    else
      Kk::icon(renderer, items[i].ic, cx, SY + 181, 28, Kk::INK);
    Kk::text_c(renderer, cx, SY + 210, items[i].label, Kk::T_FOOTNOTE, false, Kk::INK);
    g_ui_controls.add(x0, SY + 150, x1 - x0, 86, items[i].id, UI_CTL_TAP);
  }
  Kk::text_c(renderer, W / 2, SY + 257, "轻触正文区域收起工具栏", Kk::T_FOOTNOTE, false, Kk::INK);
}

UiEventResult ReaderToolbarPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  switch (id)
  {
  case ID_BG:
    app.requestPop(1);
    return UiEventResult::HANDLED;
  case ID_PG_PREV:
    if (m_page) m_page->toolbarTurn(-1);
    return UiEventResult::HANDLED;
  case ID_PG_NEXT:
    if (m_page) m_page->toolbarTurn(1);
    return UiEventResult::HANDLED;
  case ID_TOOL_TOC:
    app.push(new TocPage(m_page));
    return UiEventResult::HANDLED;
  case ID_TOOL_BOOKMARK:
    app.push(new BookmarksPage(m_page));
    return UiEventResult::HANDLED;
  case ID_TOOL_STATS:
    app.push(new ReaderStatsPage(m_page));
    return UiEventResult::HANDLED;
  case ID_TOOL_SETTINGS:
    if (m_page)
    {
      app.push(new ReadingSettingsPage(reading_settings_get_size()));
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  case ID_TOOL_HOME:
    app.popToRoot();
    return UiEventResult::HANDLED;
  default:
    return UiEventResult::IGNORED;
  }
}

void ReaderToolbarPage::onDragEnd(UiApp &app, int id, int x, int y)
{
  (void)y;
  if (id != ID_PG_SLIDER || !m_page) return;
  int pct = (x - SLIDER_X0) * 100 / (SLIDER_X1 - SLIDER_X0);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  const int pages = m_page->pagesInSection();
  if (pages > 1) m_page->toolbarJump(pct * (pages - 1) / 100);
}

UiEventResult ReaderToolbarPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
