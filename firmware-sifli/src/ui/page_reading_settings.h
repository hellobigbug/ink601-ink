#pragma once
#include "ui_app.h"

// 阅读设置：分类卡片入口与四个设置页签，改动即时预览并可确认保存。
class ReadingSettingsPage : public UiPage
{
public:
  explicit ReadingSettingsPage(int reader_font_size = 0, int initial_tab = -1)
      : m_reader_font_size(reader_font_size), m_tab(initial_tab < 0 ? 0 : initial_tab),
        m_overview(initial_tab < 0) {}
  const char *name() const override { return "reading-settings"; }
  /* 全屏不透明：下面的阅读页不需要重绘，调字体/字号时不会触发整页正文重排渲染。 */
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void enter(UiApp &app) override;
  int fontBold() const override;
  int uiFontSize() const override;
  float uiLineSpacing() const override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  int m_reader_font_size = 0;
  int m_tab = 0;       // 0 文字 1 排版 2 显示 3 手势
  bool m_overview = true;
  bool m_font_list_open = false;
  int m_font_count = 0;
  int m_font_page = 0;
  int m_snap[21] = {0};
  int m_ui_wipe = 0, m_ui_auto = 0, m_ui_turn = 15;
  int m_ui_flip_left_next = 0, m_ui_vert_swipe = 1, m_ui_long_menu = 1;
  int m_ui_ripple_every = 0;
  void scan_fonts();
  void cancelRetreat(UiApp &app);
  void confirmRetreat(UiApp &app);
};

// 阅读页设置变更标记：resume 时按锚点重建
void ui_reader_mark_settings_changed(void);
