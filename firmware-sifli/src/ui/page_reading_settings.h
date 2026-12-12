#pragma once

#include "ui_app.h"

class PageReader;

// 阅读排版设置：底部抽屉（排版/翻页/手势三页签），改动即时生效并落盘。
class ReadingSettingsPage : public UiPage
{
public:
  explicit ReadingSettingsPage(int reader_font_size = 0) : m_reader_font_size(reader_font_size) {}
  const char *name() const override { return "reading-settings"; }
  /* 抽屉下面的阅读页不需要每帧重绘：保持已有像素，调字体/字号时
   * 不会触发整页正文重排渲染（大字体下这是数秒级卡顿）。 */
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  int fontBold() const override;
  int uiFontSize() const override;
  float uiLineSpacing() const override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onDragStart(UiApp &app, int id, int x, int y) override;
  void onDragMove(UiApp &app, int id, int x, int y) override;
  void onDragEnd(UiApp &app, int id, int x, int y) override;

private:
  int m_reader_font_size = 0;
  int m_tab = 0;       // 0 排版 1 翻页 2 手势
  int m_sub = 0;       // 排版子页：0 主格 1 文字 2 版面 3 显示 4 阅读线
  int m_line_style = 0;
  bool m_water = false;
  bool m_font_list_open = false;
  int m_font_count = 0;
  char m_fonts[20][64];
  void scan_fonts();
  void apply_frontlight(int id, int x);
};

// 阅读页设置变更标记：resume 时按锚点重建
void ui_reader_mark_settings_changed(void);