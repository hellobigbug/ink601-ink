#pragma once

#include "ui_app.h"

class PageReader;

// 阅读工具栏：盖在正文上的底部面板（Apple Books 式）。
// 上半是本章进度滑条（两侧翻页钮，可拖动跳页），下半是目录 / 书签 / 排版 / 统计 / 书库。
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
  void onDragEnd(UiApp &app, int id, int x, int y) override;
  bool redrawOnDrag() const override { return false; }   /* 进度只在松手时跳页，拖动中不必整屏重刷 */

private:
  PageReader *m_page;
};
