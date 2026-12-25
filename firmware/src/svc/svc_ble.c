/* svc_ble.c —— 蓝牙（LCPU IPC + BLE 传书 + 时间同步）
 *
 * 本文件是接口 + 桩：真实 BLE 协议栈跑在 LCPU，HCPU 侧只做 IPC 与业务。
 * 保留它的价值在于把 ADR-10 的安全约束固定在接口上：
 * 绑定密钥**加密后**存 nvm，调用方拿不到明文。
 */
#include "ink601/svc/ink_svc_ble.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/hal/ink_hal.h"

#define INK_BLE_BOND_MAX 32u
#define INK_BLE_BOND_KV_BYTES (4u + INK_BLE_BOND_MAX) /* nonce + 密文 */

static ink_ble_status_t s_status;
static uint8_t s_dev_key[32];
static bool s_dev_key_ready;

/* 密钥流派生（骨架实现）。
 * 目标上必须替换为 mbedtls AES-CTR；这里保留「nonce + 密文」的存储格式，
 * 让「不存明文」这条约束在骨架阶段就成立，但不提供密码学强度。 */
static void ks_derive(uint8_t *out, size_t len, uint32_t nonce)
{
    uint8_t blk[40];
    uint32_t ctr = 0u;
    size_t off = 0u;

    ink_mem_copy(blk, s_dev_key, 32u);
    blk[32] = (uint8_t)(nonce & 0xFFu);
    blk[33] = (uint8_t)((nonce >> 8) & 0xFFu);
    blk[34] = (uint8_t)((nonce >> 16) & 0xFFu);
    blk[35] = (uint8_t)((nonce >> 24) & 0xFFu);
    while (off < len) {
        uint32_t c;
        size_t k;

        blk[36] = (uint8_t)(ctr & 0xFFu);
        blk[37] = (uint8_t)((ctr >> 8) & 0xFFu);
        blk[38] = (uint8_t)((ctr >> 16) & 0xFFu);
        blk[39] = (uint8_t)((ctr >> 24) & 0xFFu);
        c = ink_crc32(blk, sizeof(blk));
        for (k = 0u; (k < 4u) && (off < len); ++k) {
            out[off++] = (uint8_t)((c >> (k * 8u)) & 0xFFu);
        }
        ++ctr;
    }
}

ink_err_t ink_ble_init(void)
{
    ink_err_t err;

    ink_mem_set(&s_status, 0, sizeof(s_status));
    s_status.state = INK_BLE_IDLE;
    if (!s_dev_key_ready) {
        /* 设备密钥：目标上应来自 OTP/efuse（与 OTA 公钥同源），
         * 这里用 TRNG 兜底，保证骨架可跑。 */
        err = ink_sec_random(s_dev_key, sizeof(s_dev_key));
        if (err != INK_OK) {
            return err;
        }
        s_dev_key_ready = true;
    }
    return INK_OK;
}

ink_err_t ink_ble_start_adv(void)
{
    if (s_status.state == INK_BLE_CONNECTED) {
        return INK_ERR_STATE;
    }
    s_status.state = INK_BLE_ADVERTISING;
    return INK_OK;
}

ink_err_t ink_ble_stop_adv(void)
{
    if (s_status.state == INK_BLE_ADVERTISING) {
        s_status.state = INK_BLE_IDLE;
    }
    return INK_OK;
}

ink_err_t ink_ble_disconnect(void)
{
    s_status.state = INK_BLE_IDLE;
    s_status.bytes_received = 0u;
    s_status.total_bytes = 0u;
    return INK_OK;
}

ink_ble_state_t ink_ble_state(void)
{
    return s_status.state;
}

ink_err_t ink_ble_status(ink_ble_status_t *out)
{
    if (out == NULL) {
        return INK_ERR_ARG;
    }
    *out = s_status;
    return INK_OK;
}

ink_err_t ink_ble_on_chunk(uint32_t offset, const uint8_t *data, size_t len, uint32_t crc)
{
    if ((data == NULL) || (len == 0u)) {
        return INK_ERR_ARG;
    }
    /* 分块 CRC 用 INK 自定 CRC32（MSB-first，非 zlib），与 OTA 保持同一套。 */
    if (ink_crc32(data, len) != crc) {
        s_status.last_crc_ok = 0u;
        return INK_ERR_CRC; /* 调用方据此请求重传（断点续传） */
    }
    s_status.last_crc_ok = 1u;
    s_status.bytes_received = offset + (uint32_t)len;
    s_status.state = INK_BLE_TRANSFERRING;
    return INK_OK;
}

ink_err_t ink_ble_sync_time(uint64_t utc_s)
{
    return ink_hal_rtc_set_now(utc_s);
}

ink_err_t ink_ble_store_bond_key(const uint8_t *plain, size_t len)
{
    uint8_t blob[INK_BLE_BOND_KV_BYTES];
    uint8_t ks[INK_BLE_BOND_MAX];
    uint32_t nonce = 0u;
    size_t i;

    if ((plain == NULL) || (len == 0u) || (len > INK_BLE_BOND_MAX)) {
        return INK_ERR_ARG;
    }
    if (!s_dev_key_ready) {
        return INK_ERR_STATE;
    }
    if (ink_sec_random(&nonce, sizeof(nonce)) != INK_OK) {
        return INK_ERR_IO;
    }
    ks_derive(ks, len, nonce);
    blob[0] = (uint8_t)(nonce & 0xFFu);
    blob[1] = (uint8_t)((nonce >> 8) & 0xFFu);
    blob[2] = (uint8_t)((nonce >> 16) & 0xFFu);
    blob[3] = (uint8_t)((nonce >> 24) & 0xFFu);
    for (i = 0; i < len; ++i) {
        blob[4u + i] = (uint8_t)(plain[i] ^ ks[i]);
    }
    /* 落盘的是 nonce + 密文。NVM 容器本身带 CRC，所以这里不需要额外校验。 */
    return ink_nvm_set(INK_KV_BLE_BOND, blob, (uint16_t)(4u + len));
}

ink_err_t ink_ble_load_bond_key(uint8_t *out, size_t cap, size_t *out_len)
{
    uint8_t blob[INK_BLE_BOND_KV_BYTES];
    uint8_t ks[INK_BLE_BOND_MAX];
    uint16_t got = 0u;
    uint32_t nonce;
    size_t n;
    size_t i;

    if (out == NULL) {
        return INK_ERR_ARG;
    }
    if (!s_dev_key_ready) {
        return INK_ERR_STATE;
    }
    if (ink_nvm_get(INK_KV_BLE_BOND, blob, sizeof(blob), &got) != INK_OK) {
        return INK_ERR_NOT_FOUND;
    }
    if (got <= 4u) {
        return INK_ERR_FORMAT;
    }
    n = (size_t)got - 4u;
    if (n > cap) {
        return INK_ERR_NOMEM;
    }
    nonce = (uint32_t)blob[0] | ((uint32_t)blob[1] << 8) | ((uint32_t)blob[2] << 16) |
            ((uint32_t)blob[3] << 24);
    ks_derive(ks, n, nonce);
    for (i = 0; i < n; ++i) {
        out[i] = (uint8_t)(blob[4u + i] ^ ks[i]);
    }
    if (out_len != NULL) {
        *out_len = n;
    }
    return INK_OK;
}
