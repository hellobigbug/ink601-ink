#pragma once

#include <functional>

#include "ui_app.h"

struct UiChoiceOption
{
  const char *label;
  const char *description;
};

/* 有限选项统一整页（v4 无弹窗）：设置行只负责打开，具体选哪一项由用户明确点击。
 * 最多 10 项（行高 80，页眉下正好排满）；返回走页眉返回钮/取消行/右滑下滑。 */
class UiChoicePage : public UiPage
{
public:
  UiChoicePage(const char *title, const char *subtitle,
               const UiChoiceOption *options, int count, int selected,
               std::function<void(int)> on_pick);

  const char *name() const override { return "choice"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  const char *m_title;
  const char *m_subtitle;
  const UiChoiceOption *m_options;
  int m_count;
  int m_selected;
  std::function<void(int)> m_on_pick;
};
