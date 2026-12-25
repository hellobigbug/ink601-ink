/* ink_svc_nvm.h —— NVM：TLV 容器（魔数 INKV）与 KV 设置（ADR-14）
 *
 * TLV 容器布局：
 *   0   4  magic  = 'I','N','K','V'
 *   4   2  version
 *   6   2  count
 *   8   4  total_len（整份容器字节数，含头部 16 B）
 *   12  4  crc32（覆盖 0..11 与全部 TLV 负载）
 *   16  ..  TLV × count
 *
 * TLV：u16 type | u16 len | uint8_t value[len]
 *
 * 与原厂 0x5A5A5A5E 同思路但独立：魔数、版本、CRC 全部自定，
 * 不追求读原厂设置（ADR-02 理由 4）。
 */
#ifndef INK601_SVC_INK_SVC_NVM_H
#define INK601_SVC_INK_SVC_NVM_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

#define INK_NVM_MAGIC_BYTES "INKV"
#define INK_NVM_MAGIC_LE 0x564B4E49u
#define INK_NVM_HEADER_BYTES 16u
#define INK_NVM_VERSION 1u
/* KV 条数上限。
 *
 * 为什么从 64 提到 128：已定义的键是 23 个，ADR-17~23 还会再落 27 个，
 * 合计 50 个 —— 64 槽只剩 14 个余量，而「设置项加一个键」是产品迭代里
 * 最便宜也最频繁的改动；一旦写满，ink_nvm_set() 会返回 INK_ERR_OVERFLOW，
 * 表现是「新设置存不上」，用户和开发者都很难把它和容量联系起来。
 * 128 槽的代价是运行期镜像 128 × 36 B = 4.5 KB SRAM 与落盘缓冲 8 KB，
 * 在 400 KB 的 SRAM 预算里可以接受。 */
#define INK_NVM_MAX_ITEMS 128u
/* KV 单值上限。壁纸这类「想存路径」的值因此存不下，
 * 必须改成引用形态（序号 + CRC32），见 ink_config.h 的
 * INK_LOCKSCREEN_WALLPAPER_REF_BYTES。 */
#define INK_KV_MAX_VAL 32u

typedef struct {
    uint16_t type;
    uint16_t len;
    const uint8_t *val;
} ink_tlv_t;

/* 打包 TLV 容器。cap 不足返回 INK_ERR_NOMEM。 */
ink_err_t ink_nvm_tlv_build(const ink_tlv_t *items, uint16_t count, uint8_t *out, size_t cap,
                            size_t *out_len);

/* 解析 + 校验 magic / version / CRC / 长度自洽。
 *   INK_ERR_FORMAT  魔数不对
 *   INK_ERR_VERSION 版本不符
 *   INK_ERR_CRC     CRC 不匹配
 *   INK_ERR_RANGE   长度自相矛盾 */
ink_err_t ink_nvm_tlv_parse(const uint8_t *buf, size_t len, ink_tlv_t *out, uint16_t max_items,
                            uint16_t *out_count);

const ink_tlv_t *ink_nvm_tlv_find(const ink_tlv_t *items, uint16_t count, uint16_t type);

/* ---- KV（全局设置）：key + 定长值，同样落进 TLV 容器 ---- */
typedef struct {
    uint16_t key;
    uint16_t len;
    uint8_t val[INK_KV_MAX_VAL];
} ink_kv_t;

ink_err_t ink_kv_pack(const ink_kv_t *kvs, uint16_t count, uint8_t *out, size_t cap,
                      size_t *out_len);
ink_err_t ink_kv_unpack(const uint8_t *buf, size_t len, ink_kv_t *out, uint16_t max_items,
                        uint16_t *out_count);

/* 设置键（ADR-08/09/11 用到的部分）。 */
#define INK_KV_FONT_SIZE 0x0101u
#define INK_KV_LINE_HEIGHT 0x0102u
#define INK_KV_MARGIN 0x0103u
#define INK_KV_JUSTIFY 0x0104u
#define INK_KV_NIGHT_MODE 0x0105u
#define INK_KV_AUTO_PAGE_MS 0x0106u
#define INK_KV_FONT_FAMILY 0x0107u
#define INK_KV_LANGUAGE 0x0108u
#define INK_KV_BL_COLD 0x0201u
#define INK_KV_BL_WARM 0x0202u
#define INK_KV_BL_GAMMA_TENTHS 0x0203u
#define INK_KV_BL_CT 0x0204u
#define INK_KV_TOUCH_WAKE 0x0301u
#define INK_KV_PM_TIMEOUT_LIGHT 0x0302u
#define INK_KV_PM_TIMEOUT_DEEP 0x0303u
#define INK_KV_PM_TIMEOUT_STANDBY 0x0304u
#define INK_KV_GHOST_G_FULL 0x0401u
#define INK_KV_GHOST_G_MEAN 0x0402u
#define INK_KV_GHOST_N_FULL 0x0403u
#define INK_KV_SECURITY_COUNTER 0x0501u
#define INK_KV_ACTIVE_SLOT 0x0502u
#define INK_KV_ACTIVE_SYSRES 0x0503u
#define INK_KV_BLE_BOND 0x0601u /* 绑定密钥：nonce + 密文，绝不存明文 */

/* ADR-17 首页组件桌面。契约写的是 `home_widget_*` 命名前缀，
 * 但本仓库的 KV 键是 u16（见本文件上方），所以落在 0x07xx 段并保持
 * 「一个键一个 home_ 概念」的映射关系，不引入字符串键。 */
#define INK_KV_HOME_DUAL 0x0701u      /* 单组件 / 双组件 */
#define INK_KV_HOME_SLOT_LEFT 0x0702u /* 左槽组件类型 */
#define INK_KV_HOME_SLOT_RIGHT 0x0703u
#define INK_KV_HOME_SWAPPED 0x0704u /* 左右是否交换 */
#define INK_KV_HOME_BG 0x0705u      /* 底色：白 / 浅灰 */
#define INK_KV_HOME_SIGNATURE 0x0706u /* 状态栏签名，空串 = 不显示 */

/* ADR-18 书架外观（材质主题）。 */
#define INK_KV_LIB_SHELF_STYLE 0x0710u

/* ADR-19 锁屏样式 + 自选壁纸。 */
#define INK_KV_STANDBY_STYLE 0x0801u
#define INK_KV_STANDBY_WALLPAPER 0x0802u

/* ADR-21 电源键长按是否触发手动全刷（可配）。 */
#define INK_KV_POWER_LONG_FULL 0x0803u

/* ---- 运行期 KV 存储（内存镜像 + 落盘） ----
 * 读全部走内存镜像，写完调 ink_nvm_flush() 才落盘，
 * 这样「改设置」不会每次都擦写 NAND（Flash 寿命与响应速度都要考虑）。 */
ink_err_t ink_nvm_set(uint16_t key, const void *val, uint16_t len);
ink_err_t ink_nvm_get(uint16_t key, void *out, uint16_t cap, uint16_t *out_len);
uint16_t ink_nvm_count(void);
void ink_nvm_reset(void);

/* NVM 落盘（双备份 + CRC）。目标上写 nvm 分区，主机上写文件。 */
ink_err_t ink_nvm_flush(void);
ink_err_t ink_nvm_load(void);

#endif /* INK601_SVC_INK_SVC_NVM_H */
