#pragma once

#include <functional>

#include "ui_app.h"
#include "EpubList/State.h"

// 首页/书库页。
// 数据占位：暂时直接读取 EpubListState（全局 epub_list_state），
// TODO: 接入 EpubList 后由书库模块填充，或通过 setOnOpenBook 完全接管打开逻辑。
class PageHome : public UiPage
{
public:
  static const int VISIBLE_ROWS = 5;

  explicit PageHome(EpubListState *state = nullptr);

  const char *name() const override { return "home"; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult handleEvent(UiApp &app, UIAction action) override;

  // 可选回调；不设置时 SELECT 会直接用 m_state 里的条目构造 PageReader
  void setOnOpenBook(std::function<void(UiApp &, int)> cb) { m_on_open_book = cb; }
  // 不设置时 UPGLIDE 会推入内置的占位设置菜单
  void setOnOpenSettings(std::function<void(UiApp &)> cb) { m_on_open_settings = cb; }

  int selectedIndex() const { return m_selected; }
  // 数据变化后调用，重新钳制选中项；重绘由调用方 markDirty
  void reload();

private:
  int bookCount() const;
  const char *bookTitle(int index) const;
  void moveSelection(int delta);
  void ensureVisible();
  void openSelected(UiApp &app);
  void openSettings(UiApp &app);

  EpubListState *m_state;
  std::function<void(UiApp &, int)> m_on_open_book;
  std::function<void(UiApp &)> m_on_open_settings;
  int m_selected;
  int m_first_visible;
};
