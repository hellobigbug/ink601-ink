#pragma once

#include "ui_app.h"

// 书架后台扫描（page_root.cpp 实现）。蓝牙收到新书后也走这里刷新。
void shelf_scan_start();
/* 存储暂停时书架扫描线程是否停在任务边界（未创建也返回 1）。 */
int shelf_scan_worker_parked(void);
// 蓝牙传文件完成回调：书籍类文件触发书架重扫（bt_file.cpp 调用）。
void bt_file_received_refresh(const char *path);

// 设置子页：0 显示与亮度 / 1 蓝牙与联网 / 2 锁屏与电源 / 3 关于本机
class SettingsSubPage : public UiPage
{
public:
  explicit SettingsSubPage(int kind) : m_kind(kind) {}
  const char *name() const override { return "settings-sub"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void enter(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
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
  /* Library pages contain dithered cover artwork. Use one exact gray refresh instead
   * of fast black/white followed by a delayed gray polish pass. */
  bool grayContent() const override { return m_tab == 0; }
  bool showingLibrary() const { return m_tab == 0; }
  void onStorageExit() override;
  void enter(UiApp &app) override;
  void resume(UiApp &app) override;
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
