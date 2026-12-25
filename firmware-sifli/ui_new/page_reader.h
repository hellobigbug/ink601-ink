#pragma once

#include "ui_app.h"
#include "EpubList/State.h"

class EpubReader;
class Renderer;

// 阅读页。
// 文本渲染目前完全委托给 EpubReader::render()（内部经 RubbishHtmlParser 调用 Renderer
// 绘制文本行）；EpubReader 没有公开的逐行取文本接口，若要自绘行需另行扩展其 API。
// 页眉/页脚由本页在 EpubReader::render() 之后用纯 Renderer 接口绘制。
class PageReader : public UiPage
{
public:
  // item 必须活得比 PageReader 长（通常来自全局 epub_list_state）
  PageReader(Renderer *renderer, EpubListItem &item);
  ~PageReader() override;

  const char *name() const override { return "reader"; }
  void enter(UiApp &app) override;
  void leave(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult handleEvent(UiApp &app, UIAction action) override;
  UiRefreshMode preferredRefresh() const override;
  void getPartialRect(int &x, int &y, int &width, int &height) const override;
  void onRefreshDone() override;

  EpubReader *reader() { return m_reader; }
  bool needsPartialRefresh() const { return m_partial_refresh; }

private:
  void drawHeader(Renderer *renderer);
  void drawFooter(Renderer *renderer);
  void drawPlaceholderBody(Renderer *renderer);
  void openMenu(UiApp &app);

  Renderer *m_renderer;
  EpubListItem &m_item;
  EpubReader *m_reader;
  bool m_loaded;
  bool m_partial_refresh;
  int m_header_height;
  int m_footer_height;
  int m_partial_x;
  int m_partial_y;
  int m_partial_w;
  int m_partial_h;
};
