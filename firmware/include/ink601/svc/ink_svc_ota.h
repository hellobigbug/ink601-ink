/* ink_svc_ota.h —— OTA：INKP 包解析、A/B 槽、签名与防回滚（ADR-15）
 *
 * INKP 布局：
 *   0   4  magic = 'I','N','K','P'
 *   4   2  format_version
 *   6   2  part_count
 *   8   4  security_counter   （防回滚，单调递增）
 *   12  4  manifest_len
 *   16  4  manifest_crc32     （覆盖清单区）
 *   20  4  total_len
 *   24  64 signature (ECDSA-P256, r||s)，覆盖 0..23 + 清单区
 *   88  .. 清单：part_count × 28 B
 *        u32 part_id | u32 addr | u32 raw_len | u32 comp_len |
 *        u32 crc_raw | u32 block_count | u16 flags | u16 reserved
 *   ..  分区块：block_count × (16 B 头 + comp_len 数据)
 *        u32 magic 'INKB' | u32 comp_len | u32 raw_len | u32 crc_comp
 *
 * 硬约束（P3）：升级包**只包含系统区**。user / nvm 出现在清单里 → 直接拒绝，
 * 不做「跳过它继续」——那等于给了攻击者一个「把用户数据清空」的开关。
 */
#ifndef INK601_SVC_INK_SVC_OTA_H
#define INK601_SVC_INK_SVC_OTA_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/linker/ink_partitions.h"

#define INK_OTA_HEADER_BYTES 88u
#define INK_OTA_PART_ENTRY_BYTES 28u
#define INK_OTA_BLOCK_HEADER_BYTES 16u

#define INK_OTA_FLAG_COMPRESSED (1u << 0)
#define INK_OTA_FLAG_SIGNED (1u << 1)

typedef struct {
    uint32_t magic;
    uint16_t format_version;
    uint16_t part_count;
    uint32_t security_counter;
    uint32_t manifest_len;
    uint32_t manifest_crc32;
    uint32_t total_len;
    uint8_t signature[INK_OTA_SIG_BYTES];
} ink_ota_header_t;

typedef struct {
    uint32_t part_id;
    uint32_t addr;
    uint32_t raw_len;
    uint32_t comp_len;
    uint32_t crc_raw;
    uint32_t block_count;
    uint16_t flags;
    uint16_t reserved;
} ink_ota_part_t;

typedef struct {
    uint32_t magic;
    uint32_t comp_len;
    uint32_t raw_len;
    uint32_t crc_comp;
} ink_ota_block_hdr_t;

typedef struct {
    ink_ota_header_t hdr;
    ink_ota_part_t parts[INK_OTA_MAX_PARTS];
    const uint8_t *pkg;
    size_t pkg_len;
    size_t manifest_off;
    size_t blocks_off;
} ink_ota_pkg_t;

/* 解析包头 + 清单。错误码：
 *   INK_ERR_FORMAT  魔数/结构不对
 *   INK_ERR_VERSION 格式版本不符
 *   INK_ERR_CRC     清单 CRC 不匹配
 *   INK_ERR_DENIED  清单里出现 user / nvm（策略禁止） */
ink_err_t ink_ota_parse(const uint8_t *pkg, size_t len, ink_ota_pkg_t *out);

/* 纯函数：分区是否允许进升级包。 */
bool ink_ota_part_allowed(uint32_t part_id);

/* 清单校验：CRC + 签名。签名走 svc_sec（ECDSA-P256）。
 * 设备未烧录公钥时返回 INK_ERR_SIGNATURE —— 不做原厂那种假密钥回落。 */
ink_err_t ink_ota_verify(const ink_ota_pkg_t *pkg);

/* 防回滚：包内计数 < 本机计数 → INK_ERR_ROLLBACK；**相等放行**（同版本重刷是
 * 合法运维操作，写成 <= 会把救砖路径断掉）。 */
ink_err_t ink_ota_check_rollback(uint32_t pkg_counter, uint32_t device_counter);

/* A/B 槽选择：写非活动槽。返回目标槽分区号。 */
ink_part_id_t ink_ota_target_slot(ink_part_id_t active_slot);
ink_part_id_t ink_ota_target_sysres(ink_part_id_t active_sysres);

/* 应用升级：写非活动槽 → 逐分区校验 crc_raw → 原子切 FTABLE 槽位指针
 * 并递增 security_counter。active_slot / active_sysres 决定 A/B 往哪一槽写。 */
ink_err_t ink_ota_apply(const ink_ota_pkg_t *pkg, ink_part_id_t active_slot,
                        ink_part_id_t active_sysres, uint32_t device_counter,
                        uint32_t *out_new_counter);

/* 单块解包：校验块头 CRC，返回解压后的原始数据指针与长度。 */
ink_err_t ink_ota_block_get(const ink_ota_pkg_t *pkg, const ink_ota_part_t *part, uint32_t blk,
                            const uint8_t **out_data, uint32_t *out_comp_len,
                            uint32_t *out_raw_len);

#endif /* INK601_SVC_INK_SVC_OTA_H */
