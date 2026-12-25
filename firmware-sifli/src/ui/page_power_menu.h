#pragma once
#include "ui_app.h"

// 电源菜单：电源键按住 3 秒弹出（关机 / 重启 / 取消）。
// 非不透明覆盖层，纯黑白绘制，走快速局刷。
class PowerMenuPage : public UiPage
{
public:
  const char *name() const override { return "power-menu"; }
  bool opaque() const override { return false; }
  bool fastRefresh() const override { return true; }
  void enter(UiApp &app) override;
  void leave(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
};
