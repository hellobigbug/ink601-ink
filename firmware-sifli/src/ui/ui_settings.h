#pragma once

// 系统 UI 持久化设置（/ui.cfg，key=value）。阅读排版沿用自己的文件；刷新预设在本文件，派生的全刷周期仍写 /refresh.cfg。
struct UiSettingsData
{
  int timeout_min;   // 自动熄屏分钟：2/5/10/30，0=永不息屏
  int bt_enabled;    // 蓝牙 UI 开关（下次启动沿用）
  int cold;          // 前光亮度 0-100（配置键名沿用 cold）
  int warm;          // 前光色温 0-100（配置键名沿用 warm，越大越暖）
  int pct_badge;     // 书架/首页显示书籍百分比
  int batt_pct;      // 状态栏显示电池百分比
  int sound;         // 声音反馈
  int double_unlock; // 双击解锁
  int auto_turn;     // 自动翻页
  int turn_sec;      // 自动翻页间隔（秒）：5 秒一档，5/10/.../60
  int lock_style;    // 0 票根 1 书封 2 拼贴 3 纯色
  int shelf_list;    // 书架列表视图（0 封面网格 1 列表）
  int ui_gray_aa;        // 界面灰阶抗锯齿（1=开：更细腻但每次刷新慢一倍以上）
  char shelf_path[96];  // 书架扫描目录（用户指定）
  int official_refresh; // 兼容模式：1 = 所有刷新一律用原厂波形（含阅读翻页，不用极速黑白）；只在高级实验里开关
  int page_wipe;        // 清残影间隔：刷新预设的派生值（清晰 1 / 均衡 5 / 极速 20），不再单独提供控件；旧值只用于迁移
  int light_on;         // 前光总开关（0 关闭亮度与色温两路）
  int theme;            // 界面主题：0 灰阶面板（默认），1 纯黑白
  int flip_left_next;   // 点击左侧翻到下一页：0 左侧上一页（默认），1 左侧下一页（左右手切换）
  int vert_swipe_page;  // 上下滑动翻页：1 开启（默认），0 关闭
  int long_press_menu;  // 长按呼出菜单：1 开启（默认），0 关闭
  int tz_min;           // 时区偏移（分钟）：默认 480 = UTC+8 北京
  int time_auto;        // 自动校时：蓝牙联网后经 NTP 同步，1 开启（默认）
  int bt_file_enabled;  // 蓝牙传文件（SPP 接收）：1 允许（默认）
  int exp_ripple_wipe;  // 实验项：水波纹全刷错相揭示（沿翻页方向分带扫过）：1 开启（默认），0 关闭。需上机确认：条带边界残影是否可接受
  int exp_white_boost;  // 实验项：灰阶推白增强（加强白底残影清理）：1 开启，0 关闭（默认）。需上机确认：残影与灰度的取舍
  int ripple_every_page; // 每页水波纹动画：刷新预设派生值，三档一律 0；旧值只用于迁移
  int cpu_freq;        // 处理器频率档位（省电与频率的唯一状态）：0 全速 240，1 均衡 144，2 省电 48，3 自动（空闲降速，原省电模式）
  int ripple_steps;    // 翻页水波纹拆步数：固定内部值 8，不再提供控件；旧配置里的值读入后忽略，msh ripplewave 仍可现场调
  int refresh_preset;  // 刷新三档预设（唯一日常状态）：0 清晰 1 均衡 2 极速；-1 = 旧配置未迁移（开机按旧值迁移，见 refresh_preset.h）。page_wipe/ripple_every_page 只是它的派生值
};

void ui_settings_load(void);
void ui_settings_save(void);
void ui_settings_save_deferred(void);   /* 标记待落盘，主循环刷屏后统一写入 */
void ui_settings_flush_save(void);
UiSettingsData &ui_settings(void);
