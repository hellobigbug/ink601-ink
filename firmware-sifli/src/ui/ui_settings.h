#pragma once

// 系统 UI 持久化设置（/ui.cfg，key=value）。阅读排版/刷新模式仍沿用各自文件。
struct UiSettingsData
{
  int timeout_min;   // 自动休眠/欢迎页分钟，0=不自动
  int bt_enabled;    // 蓝牙 UI 开关（下次启动沿用）
  int cold;          // 冷光 0-100
  int warm;          // 暖光 0-100
};

void ui_settings_load(void);
void ui_settings_save(void);
UiSettingsData &ui_settings(void);
