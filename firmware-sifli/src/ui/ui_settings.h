#pragma once

// 系统 UI 持久化设置（/ui.cfg，key=value）。阅读排版/刷新模式仍沿用各自文件。
struct UiSettingsData
{
  int timeout_min;   // 自动熄屏分钟：2/5/10/30，0=永不息屏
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
  int page_wipe;        // 全刷间隔（水波纹清屏周期）：1/5/10/20/30，0 永不；默认 1（每页一次）
  int light_on;         // 前光总开关（0 关闭背光与暖色）
  int theme;            // 界面主题：0 灰阶面板（默认），1 纯黑白
  int flip_left_next;   // 点击左侧翻到下一页：0 左侧上一页（默认），1 左侧下一页（左右手切换）
  int vert_swipe_page;  // 上下滑动翻页：1 开启（默认），0 关闭
  int long_press_menu;  // 长按呼出菜单：1 开启（默认），0 关闭
  int exp_gpu;          // 实验项：图形加速器缩放图片（照片、插图）：1 开启，0 关闭
  int exp_power;        // 实验项：省电模式（无操作时处理器降频降压）：1 开启，0 关闭
  int tz_min;           // 时区偏移（分钟）：默认 480 = UTC+8 北京
  int time_auto;        // 自动校时：蓝牙联网后经 NTP 同步，1 开启（默认）
  int bt_file_enabled;  // 蓝牙传文件（SPP 接收）：1 允许（默认）
  int exp_epd_hold;     // 实验项：刷屏电源常驻（翻页更快，可能影响触摸）：1 开启，0 关闭（默认）
  int exp_ripple_wipe;  // 实验项：水波纹全刷错相揭示（沿翻页方向分带扫过）：1 开启（默认），0 关闭
  int exp_white_boost;  // 实验项：灰阶推白增强（加强白底残影清理）：1 开启，0 关闭（默认）
  int exp_photo_cal;    // 实验项：照片灰阶标定（补偿面板16级不均，减少色带）：1 开启（默认），0 关闭
  int ripple_every_page; // 翻页效果：1 水波纹（默认），0 普通
  int cpu_freq;        // 处理器频率档位：0 全速 240，1 均衡 144，2 省电 48，3 自动（空闲降速）
  int ripple_steps;    // 翻页水波纹拆成几步（1-32，默认 8）：越大波纹越细、扫过越慢
};

void ui_settings_load(void);
void ui_settings_save(void);
void ui_settings_save_deferred(void);   /* 标记待落盘，主循环刷屏后统一写入 */
void ui_settings_flush_save(void);
UiSettingsData &ui_settings(void);
