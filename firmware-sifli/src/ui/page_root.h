#pragma once

#include "ui_app.h"

// 设置子页：0 显示与亮度 / 1 蓝牙与联网 / 2 锁屏与电源 / 3 关于本机
class SettingsSubPage : public UiPage
{
public:
  explicit SettingsSubPage(int kind) : m_kind(kind) {}
  const char *name() const override { return "settings-sub"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onDragStart(UiApp &app, int id, int x, int y) override;
  void onDragMove(UiApp &app, int id, int x, int y) override;
  void onDragEnd(UiApp &app, int id, int x, int y) override;
private:
  void applyLight(int id, int x);
  int m_kind;
};

// 底栏三个标签页的容器：书库 / 文件 / 设置。阅读页与相册由页面 push 成全屏页。
class RootPage : public UiPage
{
public:
  RootPage();
  ~RootPage() override;

  const char *name() const override { return "root"; }
  bool fastRefresh() const override { return true; }
  bool showingLibrary() const { return m_tab == 0; }
  void onStorageExit() override;
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  // 切换底部 Tab（供首页应用图标跳转复用）
  void switchTab(UiApp &app, int tab);

private:
  int m_tab;
  class LibraryTab *m_lib;
  class FilesTab *m_files;
  class SettingsTab *m_settings;
};
