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

const int SHEET_H = 300;
const int SLIDER_X0 = Kk::MARGIN + 104;
const int SLIDER_X1 = Kk::W - Kk::MARGIN - 104;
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

  /* 只画底部面板，正文保持原样（非不透明页）。面板底边落在局刷安全区内。 */
  const int W = Kk::W;
  const int M = Kk::MARGIN;
  const int CW = Kk::CONTENT_W;
  const int SY = Kk::SAFE_BOTTOM - SHEET_H;

  ui_round_fill(renderer, 0, SY, W, SHEET_H + Kk::R_SHEET, Kk::R_SHEET, Kk::PAPER);
  ui_round_stroke(renderer, 0, SY, W, SHEET_H + Kk::R_SHEET, Kk::R_SHEET, Kk::HAIR, Kk::INK);
  renderer->fill_rect(0, Kk::SAFE_BOTTOM, W, Kk::R_SHEET + 4, Kk::PAPER);   // 安全区外保持全白
  Kk::grabber(renderer, SY + 16);

  g_ui_controls.add(0, 0, W, SY, ID_BG, UI_CTL_TAP);

  /* 本章进度：两侧翻页钮 + 可拖动滑条 */
  const int pages = m_page ? m_page->pagesInSection() : 0;
  const int cur = m_page ? m_page->currentPage() : 0;
  const int value = pages > 1 ? cur * 100 / (pages - 1) : 100;
  const int cy = SY + 92;
  Kk::icon_button(renderer, M + 32, cy, 64, Kk::IC_CHEVRON_L, 30);
  Kk::icon_button(renderer, W - M - 32, cy, 64, Kk::IC_CHEVRON_R, 30);
  g_ui_controls.add(M, cy - 32, 64, 64, ID_PG_PREV, UI_CTL_TAP);
  g_ui_controls.add(W - M - 64, cy - 32, 64, 64, ID_PG_NEXT, UI_CTL_TAP);
  Kk::slider(renderer, SLIDER_X0, cy, SLIDER_X1 - SLIDER_X0, value, ID_PG_SLIDER);
  char pg[48];
  if (pages > 0)
    rt_snprintf(pg, sizeof(pg), "第 %d 页 · 本章共 %d 页", cur + 1, pages);
  else
    rt_snprintf(pg, sizeof(pg), "正在排版…");
  Kk::text_c(renderer, W / 2, cy + 44, pg, Kk::T_CAPTION, false, Kk::INK);

  /* 工具条 */
  struct Item { Kk::Icon ic; const char *label; int id; };
  const Item items[5] = {
      {Kk::IC_TOC, "目录", ID_TOOL_TOC},
      {Kk::IC_BOOKMARK, "书签", ID_TOOL_BOOKMARK},
      {Kk::IC_FONT, "排版", ID_TOOL_SETTINGS},
      {Kk::IC_STATS, "统计", ID_TOOL_STATS},
      {Kk::IC_SHELF, "书库", ID_TOOL_HOME}};
  const int TY = SY + 180, TH = 96;
  Kk::outline(renderer, M, TY, CW, TH, TH / 2, Kk::HAIR);
  const int slot = CW / 5;
  for (int i = 0; i < 5; i++)
  {
    const int cx = M + slot * i + slot / 2;
    Kk::icon(renderer, items[i].ic, cx, TY + 34, 40, Kk::INK);
    Kk::text_c(renderer, cx, TY + 60, items[i].label, Kk::T_CAPTION, false, Kk::INK);
    g_ui_controls.add(M + slot * i, TY, slot, TH, items[i].id, UI_CTL_TAP);
  }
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
