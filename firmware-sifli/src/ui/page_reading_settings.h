#pragma once
#include "ui_app.h"

// 阅读排版设置：全屏页，四个分段（文字 / 排版 / 更多 / 手势），改动即时生效并落盘。
class ReadingSettingsPage : public UiPage
{
public:
  explicit ReadingSettingsPage(int reader_font_size = 0) : m_reader_font_size(reader_font_size) {}
  const char *name() const override { return "reading-settings"; }
  /* 全屏不透明：下面的阅读页不需要重绘，调字体/字号时不会触发整页正文重排渲染。 */
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  /* 进入阅读设置时全刷一次，把正文留下的残影清掉 */
  void enter(UiApp &app) override;
  int fontBold() const override;
  int uiFontSize() const override;
  float uiLineSpacing() const override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  int m_reader_font_size = 0;
  int m_tab = 0;       // 0 文字 1 排版 2 更多 3 手势
  bool m_font_list_open = false;
  int m_font_count = 0;
  int m_font_page = 0;
  int m_snap[14] = {0};
  int m_ui_wipe = 0, m_ui_auto = 0, m_ui_turn = 15;
  void scan_fonts();
  void cancelRetreat(UiApp &app);
};

// 阅读页设置变更标记：resume 时按锚点重建
void ui_reader_mark_settings_changed(void);
