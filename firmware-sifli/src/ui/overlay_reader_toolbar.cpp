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

  /* 只画底部工具栏，正文保持原样（非不透明页）。 */
  const int W = Kk::W;
  const int BH = 104;
  const int BY = Kk::H - 40 - BH;   /* 880 */
  const int BX = 24;
  const int BW = W - BX * 2;

  /* 拖手柄（纯黑白：本页走 12 帧快速局刷，灰阶不会更新） */
  ui_round_fill(renderer, W / 2 - 32, BY - 26, 64, 6, 3, Kk::INK);

  /* 点击空白正文区域关闭 */
  g_ui_controls.add(0, 0, W, BY - 30, ID_BG, UI_CTL_TAP);

  /* 胶囊工具栏 */
  ui_round_fill(renderer, BX, BY, BW, BH, BH / 2, Kk::PAPER);
  ui_round_stroke(renderer, BX, BY, BW, BH, BH / 2, 2, Kk::INK);

  struct Item { Kk::Icon ic; const char *label; int id; };
  const Item items[5] = {
      {Kk::IC_TOC, "目录", ID_TOOL_TOC},
      {Kk::IC_BOOKMARK, "书签", ID_TOOL_BOOKMARK},
      {Kk::IC_STATS, "阅读统计", ID_TOOL_STATS},
      {Kk::IC_READER, "阅读设置", ID_TOOL_SETTINGS},
      {Kk::IC_HOME, "返回主页", ID_TOOL_HOME},
  };
  const int slot = BW / 5;
  for (int i = 0; i < 5; i++)
  {
    int cx = BX + slot * i + slot / 2;
    Kk::icon(renderer, items[i].ic, cx, BY + 40, 34, Kk::INK);
    Kk::text_c(renderer, cx, BY + 66, items[i].label, 18, false, Kk::INK);
    g_ui_controls.add(BX + slot * i, BY, slot, BH, items[i].id, UI_CTL_TAP);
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

UiEventResult ReaderToolbarPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
