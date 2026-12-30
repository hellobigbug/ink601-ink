#pragma once
#include "overlay_reader_toolbar.h"
#include "ui_app.h"

// 阅读设置整页形态：与阅读工具栏共用同一套四 tab（字体/排版/显示/翻页）
// 绘制与处理、同一份状态，改动即时生效。系统设置「显示与刷新→阅读设置」
// 直达本页；不再有分类总览、预览确认与取消/确定。
// initial_tab 沿用旧编号：0 字体（原「文字」）1 排版 2 显示 3 翻页（原「手势」，
// 手势项已吸收进翻页 tab）；-1 = 恢复工具栏上次停留的 tab。
class ReadingSettingsPage : public UiPage
{
public:
  explicit ReadingSettingsPage(int reader_font_size = 0, int initial_tab = -1)
      : m_toolbar(nullptr, true, initial_tab)
  {
    (void)reader_font_size;
  }
  const char *name() const override { return m_toolbar.name(); }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  int fontBold() const override { return m_toolbar.fontBold(); }
  int uiFontSize() const override { return m_toolbar.uiFontSize(); }
  float uiLineSpacing() const override { return m_toolbar.uiLineSpacing(); }
  void draw(UiApp &app, Renderer *renderer) override { m_toolbar.draw(app, renderer); }
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    return m_toolbar.onControl(app, id, gesture, x, y);
  }
  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    return m_toolbar.onInput(app, input);
  }

private:
  ReaderToolbarPage m_toolbar;
};

// 阅读页设置变更标记：resume 时按锚点重建
void ui_reader_mark_settings_changed(void);
