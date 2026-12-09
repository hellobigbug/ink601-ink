#pragma once

#include "ui_app.h"

class PageReader;

// 阅读排版设置页（新 UI 风格）：卡片 + 步进器，改动即时生效并落盘。
// 退出时若阅读页在栈内，按锚点重建排版保持阅读位置。
class ReadingSettingsPage : public UiPage
{
public:
  // reader_font_size>0 表示从阅读页进入：沿用阅读字号/字重，避免后台排版中途换字号
  explicit ReadingSettingsPage(int reader_font_size = 0) : m_reader_font_size(reader_font_size) {}
  const char *name() const override { return "reading-settings"; }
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
  /* 字体选择列表（展开时显示） */
  bool m_font_list_open = false;
  int m_font_count = 0;
  char m_fonts[20][64];
  void scan_fonts();
  void apply_frontlight(int id, int x);
};

// 阅读页设置变更标记：resume 时按锚点重建
void ui_reader_mark_settings_changed(void);