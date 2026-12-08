/* ink_svc_sec.h —— 安全基线（ADR-10）
 *
 *   CRC32      复用 ink_crc32（MSB-first，非 zlib）
 *   签名       ECDSA-P256 + SHA-256，公钥存 OTP/efuse；未烧录公钥 → 拒绝升级
 *   防回滚     security_counter 单调递增
 *   路径安全   所有路径拼接走 ink_path_join_safe()，拒绝 .. / 绝对路径 / NUL 截断
 *   原子写     ink_fs_write_atomic()：tmp + fsync + rename，掉电不留半个文件
 *   熵源       硬件 TRNG，全固件禁用 rand()/srand()
 */
#ifndef INK601_SVC_INK_SVC_SEC_H
#define INK601_SVC_INK_SVC_SEC_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

/* ---- 签名 ---- */
/* 设备是否已烧录公钥。未烧录时 OTA 一律拒绝，不做假密钥回落（ADR-10）。 */
bool ink_sec_pubkey_present(void);
ink_err_t ink_sec_get_pubkey(uint8_t out[INK_OTA_PUBKEY_BYTES]);
/* 写入公钥（目标上由启动阶段从 OTP/efuse 读出后调用）。 */
ink_err_t ink_sec_set_pubkey(const uint8_t pub[INK_OTA_PUBKEY_BYTES], bool present);

/* ECDSA-P256 验签。msg 是被签名的原文（清单区），sig 是 r||s。
 * 目标构建链接 mbedtls；主机构建用 svc_sec.c 内的桩（仅验证调用链与策略分支，
 * 不提供密码学强度）。 */
ink_err_t ink_sec_ecdsa_verify(const uint8_t *msg, size_t msg_len,
                               const uint8_t sig[INK_OTA_SIG_BYTES],
                               const uint8_t pub[INK_OTA_PUBKEY_BYTES]);

/* SHA-256（目标走 mbedtls，主机桩返回 CRC 派生的 32 字节摘要）。 */
ink_err_t ink_sec_sha256(const uint8_t *msg, size_t len, uint8_t out[32]);

/* ---- 防回滚 ---- */
ink_err_t ink_sec_rollback_check(uint32_t pkg_counter, uint32_t device_counter);

/* ---- 熵 ---- */
ink_err_t ink_sec_random(void *buf, size_t len);

/* ---- 路径安全 ---- */
/* 单个路径是否安全：不允许出现 ".." 段、不允许以 '/' 之外的盘符/根逃逸、
 * 不允许 NUL 截断（路径长度必须等于 strlen）、不允许控制字符。 */
bool ink_path_is_safe(const char *path);

/* 安全拼接 base + rel。rel 出现 ".."、绝对路径、或拼接后超长都返回 INK_ERR_PATH。 */
ink_err_t ink_path_join_safe(const char *base, const char *rel, char *out, size_t cap);

/* ---- 原子写 ---- */
/* tmp + fsync + rename。失败时清理 tmp，原文件保持不变。 */
ink_err_t ink_fs_write_atomic(const char *path, const void *data, size_t len);

/* 主机测试钩子：设置/清除「已烧录公钥」状态。 */
void ink_sec_host_set_pubkey(bool present);
void ink_sec_host_set_pubkey_bytes(const uint8_t pub[INK_OTA_PUBKEY_BYTES]);

#endif /* INK601_SVC_INK_SVC_SEC_H */
