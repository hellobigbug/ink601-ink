#pragma once

#include "ui_app.h"

class PageReader;

// 阅读工具栏：底部呼出面板，内联常用阅读设置（字号/行距/边距/字重/字体）、
// 刷新模式分段直选、全刷、跳页、返回书架。设置改动即时生效并落盘。
class ReaderToolbarPage : public UiPage
{
public:
  explicit ReaderToolbarPage(PageReader *readerPage);
  const char *name() const override { return "reader_toolbar"; }
  bool opaque() const override { return false; }
  bool fastRefresh() const override { return true; }
  int fontBold() const override;
  int uiFontSize() const override;   /* 与阅读页同字号，避免浮层打开时正文回流 */
  float uiLineSpacing() const override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  PageReader *m_page;
};