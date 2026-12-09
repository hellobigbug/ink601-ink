#pragma once

#include "ui_app.h"

// 底栏四 Tab 的容器：应用 / 书架 / 存储 / 设置。阅读页与相册由页面 push 成全屏页。
class RootPage : public UiPage
{
public:
  RootPage();
  ~RootPage() override;

  const char *name() const override { return "root"; }
  bool fastRefresh() const override { return true; }
  void onStorageExit() override;
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  // 切换底部 Tab（供首页应用图标跳转复用）
  void switchTab(UiApp &app, int tab);

private:
  int m_tab;
  class HomeTab *m_home;
  class LibraryTab *m_lib;
  class FilesTab *m_files;
  class SettingsTab *m_settings;
};
