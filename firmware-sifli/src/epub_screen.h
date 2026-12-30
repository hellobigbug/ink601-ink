#pragma once
/**
 * epub_screen.h — 屏幕策略模块（刷新周期 / 超时关机 / 蓝牙 UI 状态）
 * 旧 UI 页面绘制与状态机已删除；新 UI 见 src/ui/。
 */
#include <rtthread.h>

// 初始化屏幕模块（设置默认的关机超时分钟数，0 表示不关机）
void screen_init(int default_timeout_minutes);

// 获取当前关机超时设置（分钟；0 表示不关机）
int screen_get_timeout_shutdown_minutes();

// 切换全刷周期（循环）
void screen_cycle_full_refresh_period(bool refresh);
void screen_set_full_refresh_period(int value);
// 获取当前全刷周期值
int screen_get_full_refresh_period();
// /refresh.cfg 是否存在（用户选过刷新模式）：刷新预设迁移区分“没选过”与“选了极速”
bool screen_full_refresh_period_known();
// 刷新模式的持久化（/refresh.cfg）
void screen_save_full_refresh_period(void);
void screen_load_full_refresh_period(void);

// 蓝牙 UI 状态（由设置页控制）
extern bool bluetooth_ui_enabled;
extern volatile int bluetooth_start_failed;
// 蓝牙待切换标志（设置页点击时设置，主循环执行完操作后清除）
extern bool bluetooth_pending_toggle;
// 蓝牙连接状态：0=断开，1=已连接
extern volatile int g_bluetooth_connected;