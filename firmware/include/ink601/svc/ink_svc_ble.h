/* ink_svc_ble.h —— 蓝牙（LCPU IPC + BLE 传书 + 时间同步）
 *
 * 本文件是接口 + 桩：真实的 BLE 协议栈在 LCPU 上，HCPU 侧只做 IPC 与业务。
 * 保留它的目的是把「绑定密钥必须加密落盘」这条安全约束固定在接口上（ADR-10）：
 * 任何调用方都拿不到明文绑定密钥。
 */
#ifndef INK601_SVC_INK_SVC_BLE_H
#define INK601_SVC_INK_SVC_BLE_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_BLE_IDLE = 0,
    INK_BLE_ADVERTISING = 1,
    INK_BLE_CONNECTED = 2,
    INK_BLE_TRANSFERRING = 3
} ink_ble_state_t;

typedef struct {
    ink_ble_state_t state;
    uint32_t bytes_received;
    uint32_t total_bytes;
    uint16_t last_crc_ok; /* 断点续传游标 */
    char peer_name[24];
} ink_ble_status_t;

ink_err_t ink_ble_init(void);
ink_err_t ink_ble_start_adv(void);
ink_err_t ink_ble_stop_adv(void);
ink_err_t ink_ble_disconnect(void);
ink_ble_state_t ink_ble_state(void);
ink_err_t ink_ble_status(ink_ble_status_t *out);

/* 分块接收：每块带 CRC32（INK 自定 CRC），失败返回 INK_ERR_CRC，
 * 调用方据此请求重传（断点续传）。 */
ink_err_t ink_ble_on_chunk(uint32_t offset, const uint8_t *data, size_t len, uint32_t crc);

/* 时间同步：手机下发 UTC，固件写 RTC。 */
ink_err_t ink_ble_sync_time(uint64_t utc_s);

/* 绑定密钥：用设备密钥 AES 加密后存 nvm，绝不存明文（ADR-10）。 */
ink_err_t ink_ble_store_bond_key(const uint8_t *plain, size_t len);
ink_err_t ink_ble_load_bond_key(uint8_t *out, size_t cap, size_t *out_len);

#endif /* INK601_SVC_INK_SVC_BLE_H */
