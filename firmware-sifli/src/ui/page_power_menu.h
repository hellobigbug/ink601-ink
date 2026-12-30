#pragma once
#include "ui_app.h"

// 电源菜单：电源键按住 3 秒打开（关机 / 重启 / 取消）。
// 整页不透明（v4 无弹窗），纯黑白绘制，走快速局刷；取消/返回/右滑下滑退出。
class PowerMenuPage : public UiPage
{
public:
  const char *name() const override { return "power-menu"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void enter(UiApp &app) override;
  void leave(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
};
