/**
 * epub_screen.cpp — 屏幕策略模块（刷新周期 / 超时关机 / 蓝牙 UI 状态）
 *
 * 旧 UI 的主页/设置/天气绘制与 handleXxx 状态机已删除（新 UI 见 src/ui/）。
 * 本文件只保留仍被新 UI 与主循环使用的策略 API 与全局状态。
 */
#include "epub_screen.h"
#include <string.h>
#include <stdio.h>

// 刷新策略选项：5/10/40 次清屏一次（官方默认 40；其余刷新走 GL16 灰阶差分），0=每次GC16清屏，-1=极速黑白局刷
static const int kFullRefreshOptions[] = {5, 10, 40, 0, -1};
static const int kFullRefreshOptionsCount = sizeof(kFullRefreshOptions) / sizeof(kFullRefreshOptions[0]);
static const int kLegacyDefaultOption = 40;   // 旧固件默认值：只用来识别“没被用户改过的旧配置”
static int full_refresh_idx = 4; // 默认极速黑白：纯黑白页 10 帧翻页（官方 GL16 文本翻页 27 帧），每 10 页一次隐形全刷
static bool full_refresh_known = false; // /refresh.cfg 存在或本机已选过档位

// 获取当前全刷周期值
int screen_get_full_refresh_period()
{
  return kFullRefreshOptions[full_refresh_idx];
}

bool screen_full_refresh_period_known()
{
  return full_refresh_known;
}

// 切换全刷周期（循环）
void screen_cycle_full_refresh_period(bool refresh)
{
  if(refresh)
  {
    full_refresh_idx = (full_refresh_idx + 1) % kFullRefreshOptionsCount;
  }
  else
  {
    full_refresh_idx = (full_refresh_idx - 1 + kFullRefreshOptionsCount) % kFullRefreshOptionsCount;
  }
  full_refresh_known = true;
  screen_save_full_refresh_period();
}

/* 直接设定全刷周期（刷新预设派生用） */
void screen_set_full_refresh_period(int value)
{
  for (int i = 0; i < kFullRefreshOptionsCount; i++)
  {
    if (kFullRefreshOptions[i] == value) { full_refresh_idx = i; break; }
  }
  full_refresh_known = true;
  screen_save_full_refresh_period();
}

/* 刷新模式持久化：实现放在 reading_settings.cpp（那里已包含 dfs_posix） */
extern "C" void app_save_refresh_period(int value);
extern "C" int  app_load_refresh_period(int def_value);
extern "C" int  app_load_refresh_period_ex(int def_value, int *legacy);

void screen_save_full_refresh_period(void)
{
  app_save_refresh_period(kFullRefreshOptions[full_refresh_idx]);
}

void screen_load_full_refresh_period(void)
{
  int legacy = 0;
  int v = app_load_refresh_period_ex(0x7fffffff, &legacy);
  if (v == 0x7fffffff) return;   /* 没有配置文件：没选过，刷新预设迁移按未选处理 */
  full_refresh_known = true;
  if (legacy && v == kLegacyDefaultOption)
  {
    /* 旧固件写下的默认值（用户没动过刷新模式）→ 一次性迁移到新默认。
     * 迁移后写盘带版本号，之后用户手动选回 40 不会再被迁移。 */
    rt_kprintf("[refresh] legacy default %d -> new default %d\n", kLegacyDefaultOption,
           kFullRefreshOptions[full_refresh_idx]);
    screen_save_full_refresh_period();
    return;
  }
  for (int i = 0; i < kFullRefreshOptionsCount; i++)
  {
    if (kFullRefreshOptions[i] == v)
    {
      full_refresh_idx = i;
      return;
    }
  }
}

bool bluetooth_ui_enabled = false;
volatile int bluetooth_start_failed = 0;
bool bluetooth_pending_toggle = false;
volatile int g_bluetooth_connected = 0;

// 自动熄屏：2/5/10/30分钟、永不息屏(0)
static const int kTimeoutOptions[] = {1, 2, 5, 15, 0}; // 单位：分钟，0为永不息屏
static const int kTimeoutOptionsCount = sizeof(kTimeoutOptions) / sizeof(kTimeoutOptions[0]);
static int timeout_shutdown_minutes = 30; // 默认30分钟
static int timeout_idx = -1;

static int find_timeout_idx(int minutes)
{
  for (int i = 0; i < kTimeoutOptionsCount; ++i)
  {
    if (kTimeoutOptions[i] == minutes) return i;
  }
  return 3; // 默认索引：30分钟
}

void screen_init(int default_timeout_minutes)
{
  bool found = false;
  for (int i = 0; i < kTimeoutOptionsCount; ++i)
    if (kTimeoutOptions[i] == default_timeout_minutes) { found = true; break; }
  if (!found) default_timeout_minutes = 15;   /* 旧配置的 10/30/60 等统一回落到 15 分钟 */
  timeout_shutdown_minutes = default_timeout_minutes;
  timeout_idx = find_timeout_idx(timeout_shutdown_minutes);
}

int screen_get_timeout_shutdown_minutes()
{
  if (timeout_idx < 0) timeout_idx = find_timeout_idx(timeout_shutdown_minutes);
  return timeout_shutdown_minutes;
}