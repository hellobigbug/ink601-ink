#pragma once

#include <functional>

#include "ui_app.h"

struct UiChoiceOption
{
  const char *label;
  const char *description;
};

/* 有限选项统一弹窗：设置行只负责打开，具体选哪一项由用户明确点击。 */
class UiChoicePage : public UiPage
{
public:
  UiChoicePage(const char *title, const char *subtitle,
               const UiChoiceOption *options, int count, int selected,
               std::function<void(int)> on_pick);

  const char *name() const override { return "choice"; }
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
