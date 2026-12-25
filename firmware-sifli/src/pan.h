/*
 * SPDX-FileCopyrightText: 2024-2025 SiFli Technologies(Nanjing) Co., Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PAN_H
#define PAN_H

#include <rtthread.h>

typedef enum
{
    PAN_MSG_STACK_READY = 1,
    PAN_MSG_CONNECT_PAN = 2,
    PAN_MSG_STACK_FAILED = 3,
    PAN_MSG_CONNECT_TARGET = 4,
    PAN_MSG_HIST_RECORD = 5,
} pan_msg_t;

/* 搜索结果最多保存的设备数（与 SDK MAX_DISCOV_RESS 一致）。 */
#define PAN_SCAN_MAX 10

typedef struct
{
    uint8_t mac[6];   /* SDK 地址字节序，可直接传给 bt_interface_conn_ext */
    char name[61];
    int8_t rssi;
    uint8_t paired;
} pan_scan_item_t;
/* Initialize the PAN service and start its internal worker thread. */
#ifdef __cplusplus
extern "C" {
#endif
rt_err_t pan_service_init(const char *local_name);

/* Request a PAN connection after the ACL link is available. */
rt_err_t pan_service_request_connect(void);

/* Toggle discoverable/connectable mode after initial stack bring-up. */
rt_err_t pan_service_set_enabled(rt_bool_t enabled);

/* Query runtime status for menu/UI logic. */
rt_bool_t pan_service_is_ready(void);
rt_bool_t pan_service_is_bt_connected(void);
rt_bool_t pan_service_is_pan_connected(void);

/* 当前连接的设备名/MAC：已连接返回 1；能查到名字时返回名字，否则返回 MAC。 */
int pan_service_peer_name(char *out, int cap);
int pan_service_peer_mac(char *out, int cap);

/* 主动断开当前连接。用蓝牙联网/传文件会话，不影响已配对信息。 */
int pan_service_disconnect(void);
/* 连接指定设备（已连接其他设备时会先断开再连）。返回 0 表示已发起。 */
int pan_service_connect_device(const uint8_t mac[6]);
/* 是否正在发起连接（15 秒超时后自动清除）。 */
int pan_service_is_connecting(void);

/* 已配对设备列表（来自 SDK 绑定记录）。 */
int pan_service_bonded_count(void);
int pan_service_bonded_get(int index, uint8_t mac[6], char *name, int name_cap, int *is_current);

/* 主动搜索附近设备。 */
int pan_service_scan_start(void);
void pan_service_scan_stop(void);
int pan_service_scan_active(void);
int pan_service_scan_count(void);
const pan_scan_item_t *pan_service_scan_item(int index);

#ifdef __cplusplus
}
#endif

#endif
