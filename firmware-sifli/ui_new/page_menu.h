#pragma once

#include <functional>
#include <string>
#include <vector>

#include "ui_app.h"

// 菜单条目：label 展示文本；on_select 可为空（纯“返回/关闭”项）；
// close_after=true 表示执行后关闭菜单（无回调时等价于返回）。
struct UiMenuItem
{
  std::string label;
  std::function<void(UiApp &)> on_select;
  bool close_after = false;
};

// 弹出菜单 / 设置页骨架。
// setOverlay(true) 时只绘制居中面板，UiApp 会先绘制下层页面；
// 否则作为整页绘制。
class PageMenu : public UiPage
{
public:
  static const int VISIBLE_ROWS = 6;

  explicit PageMenu(const std::string &title);

  const char *name() const override { return "menu"; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult handleEvent(UiApp &app, UIAction action) override;
  bool isOverlay() const override { return m_overlay; }

  void setOverlay(bool overlay) { m_overlay = overlay; }
  void setTitle(const std::string &title) { m_title = title; }

  // 返回条目下标。close_after 与回调同用时：回调负责出栈，不要再置 true，
  // 否则可能造成双重出栈。
  int addItem(const std::string &label,
              std::function<void(UiApp &)> on_select = nullptr,
              bool close_after = false);
  int addBackItem(const std::string &label = "返回");
  void clearItems();

  int itemCount() const { return (int)m_items.size(); }
  int selectedIndex() const { return m_selected; }

private:
  void moveSelection(int delta);
  void ensureVisible();

  std::string m_title;
  std::vector<UiMenuItem> m_items;
  int m_selected;
  int m_first_visible;
  bool m_overlay;
};
