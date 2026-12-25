/*
 * 蓝牙传文件：SPP 服务端接收。协议见 docs/bluetooth_transfer.md。
 * 事件由 pan.c 的蓝牙回调转发进来（协议栈只允许注册一个回调）。
 */
#ifndef BT_FILE_H
#define BT_FILE_H

#include <rtthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 转发 BT_NOTIFY_SPP 事件。 */
void bt_file_event(uint16_t type, uint16_t event_id, uint8_t *data, uint16_t data_len);

/* 0 等待连接 1 正在接收 2 已完成 3 失败 */
int bt_file_state(void);
int bt_file_enabled(void);
void bt_file_set_enabled(int enabled);
const char *bt_file_name(void);
uint32_t bt_file_received(void);
uint32_t bt_file_total(void);
const char *bt_file_status_text(void);

#ifdef __cplusplus
}
#endif

#endif
