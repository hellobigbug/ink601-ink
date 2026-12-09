#pragma once

#include "ui_app.h"

// 顶部下拉快捷面板：圆环按钮 + 可拖拽亮度滑条 + 背景黑点遮罩。
// 非不透明页：先由 UiApp 绘制下层页面，再覆盖面板与遮罩。
class QuickPanelPage : public UiPage
{
public:
  // reader_font_size>0 表示从阅读页呼出：沿用阅读字号/字重，避免浮层打开时正文回流
  explicit QuickPanelPage(int reader_font_size = 0) : m_reader_font_size(reader_font_size) {}
  const char *name() const override { return "quick"; }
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
  void applySlider(int id, int x);
};
