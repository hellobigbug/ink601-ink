#pragma once

#include "ui_app.h"

// 顶部下拉快捷面板：白底、清晰开关与可拖拽前光滑条。
// 非不透明页：UiApp 缓存下层画面，关闭面板后恢复。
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
  /* 亮度 / 色温滑条：按下即跳到对应值，拖动实时调整，松手才落盘。 */
  void onDragStart(UiApp &app, int id, int x, int y) override;
  void onDragMove(UiApp &app, int id, int x, int y) override;
  void onDragEnd(UiApp &app, int id, int x, int y) override;
  bool redrawOnDrag() const override { return true; }

private:
  void setLightFromX(int id, int x, bool commit);
  int m_reader_font_size = 0;
  bool m_show_refresh_modes = false;
};
