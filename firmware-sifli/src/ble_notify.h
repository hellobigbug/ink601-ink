#pragma once
/*
 * ble_notify — BLE 广播 + 手机通知（ANCS）+ 手机对时（TIPC）。
 *
 * 设备没有 WiFi，蓝牙是唯一的外界通道。这里负责：
 *   1. BLE 广播（手机能在系统蓝牙里看到并连接设备）；
 *   2. 连上之后作为 GATT 客户端订阅手机的 ANCS，手机通知会落到本地队列；
 *   3. 订阅 TIPC 的当前时间，把手机时间写进 RTC。
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_NOTIFY_MAX 8

/* 初始化：设置广播名、注册 BLE 事件回调。蓝牙栈起来之后会自动开始广播。 */
void ble_notify_init(const char *local_name);

/* 随蓝牙总开关启停 BLE 广播：关蓝牙时停止广播，开蓝牙时恢复。 */
void ble_notify_set_enabled(int on);

/* 未读通知条数（0 表示没有）。 */
int ble_notify_count(void);
/* 第 index 条（0 = 最新）。返回 NULL 表示没有。 */
const char *ble_notify_title(int index);
const char *ble_notify_message(int index);
/* 清空未读（用户点过横幅之后调用）。 */
void ble_notify_clear(void);

#ifdef __cplusplus
}
#endif
