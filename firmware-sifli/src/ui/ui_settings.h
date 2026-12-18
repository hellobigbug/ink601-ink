#pragma once

// 系统 UI 持久化设置（/ui.cfg，key=value）。阅读排版/刷新模式仍沿用各自文件。
struct UiSettingsData
{
  int timeout_min;   // 自动休眠/欢迎页分钟，0=不自动
  int bt_enabled;    // 蓝牙 UI 开关（下次启动沿用）
  int cold;          // 冷光 0-100
  int warm;          // 暖光 0-100
  int pct_badge;     // 书架/首页显示书籍百分比
  int batt_pct;      // 状态栏显示电池百分比
  int sound;         // 声音反馈
  int double_unlock; // 双击解锁
  int auto_turn;     // 自动翻页
  int turn_sec;      // 翻页间隔（秒）
  int lock_style;    // 0 票根 1 书封 2 拼贴 3 纯色
  int shelf_list;    // 书架列表视图（0 封面网格 1 列表）
  int ui_gray_aa;        // 界面灰阶抗锯齿（1=开：更细腻但每次刷新慢一倍以上）
  char shelf_path[96];  // 书架扫描目录（用户指定）
  int official_refresh; // 1 = 所有刷新一律用官方波形（含阅读翻页，不用极速黑白）
  int page_wipe;        // 水波纹清屏周期：5/10/20/30，0 永不
  int light_on;         // 前光总开关（0 关闭背光与暖色）
};

void ui_settings_load(void);
void ui_settings_save(void);
void ui_settings_save_deferred(void);   /* 标记待落盘，主循环刷屏后统一写入 */
void ui_settings_flush_save(void);
UiSettingsData &ui_settings(void);
