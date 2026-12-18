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
const int SLIDER_X0 = 86;
const int SLIDER_X1 = 672;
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
  const int SY = 712;
  ui_gray_begin();
  Kk::panel(renderer, 16, SY, 726, 300, 20, Kk::G_CARD);
  g_ui_controls.add(0, 0, W, SY, ID_BG, UI_CTL_TAP);

  const int pages = m_page ? m_page->pagesInSection() : 0;
  const int cur = m_page ? m_page->currentPage() : 0;
  int value = pages > 1 ? cur * 100 / (pages - 1) : 100;
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  char pg[48];
  if (pages > 0) rt_snprintf(pg, sizeof(pg), "%d / %d 页", cur + 1, pages);
  else rt_snprintf(pg, sizeof(pg), "正在排版…");
  Kk::fill(renderer, 351, 730, 56, 6, 3, Kk::INK);
  Kk::text(renderer, 44, 748, m_page && m_page->chapterIsWindowed() ? "本段进度" : "本章进度",
           20, true, Kk::G_MUTE);
  Kk::text_r(renderer, 714, 748, pg, 20, true, Kk::G_MUTE);

  const int cy = 816;
  const int knob = SLIDER_X0 + (SLIDER_X1 - SLIDER_X0) * value / 100;
  Kk::icon(renderer, Kk::IC_CHEVRON_L, 56, cy, 24, Kk::INK);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, 702, cy, 24, Kk::INK);
  ui_round_stroke(renderer, SLIDER_X0, cy - 3, SLIDER_X1 - SLIDER_X0, 6, 3, 1, 102);
  if (knob > SLIDER_X0 + 1)
    Kk::fill(renderer, SLIDER_X0 + 1, cy - 2, knob - SLIDER_X0 - 1, 4, 2, Kk::INK);
  Kk::fill(renderer, knob - 11, cy - 11, 22, 22, 7, Kk::PAPER);
  ui_round_stroke(renderer, knob - 11, cy - 11, 22, 22, 7, 4, Kk::INK);
  g_ui_controls.add(28, cy - 28, 56, 56, ID_PG_PREV, UI_CTL_TAP);
  g_ui_controls.add(SLIDER_X0, cy - 28, SLIDER_X1 - SLIDER_X0, 56, ID_PG_SLIDER, UI_CTL_DRAG);
  g_ui_controls.add(W - 84, cy - 28, 56, 56, ID_PG_NEXT, UI_CTL_TAP);

  Kk::rule_full(renderer, 16, 852, 726, 102);
  const char *labels[5] = {"目录", "书签", "排版", "统计", "书库"};
  const int ids[5] = {ID_TOOL_TOC, ID_TOOL_BOOKMARK, ID_TOOL_SETTINGS, ID_TOOL_STATS, ID_TOOL_HOME};
  for (int i = 0; i < 5; i++)
  {
    const int x0 = 44 + 670 * i / 5;
    const int x1 = 44 + 670 * (i + 1) / 5;
    const int cx = (x0 + x1) / 2;
    Kk::text_c(renderer, cx, 884, labels[i], 22, true, Kk::INK);
    g_ui_controls.add(x0, 862, x1 - x0, 70, ids[i], UI_CTL_TAP);
  }
  Kk::text_c(renderer, W / 2, 936, "轻触正文区域收起工具栏", 20, true, Kk::G_SUB);
  ui_gray_end();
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
