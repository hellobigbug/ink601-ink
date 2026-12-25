/* ink_app_rescue.h —— 救砖通道：网页刷机 + SD 整片镜像（ADR-23）
 *
 * ADR-23 列了三条救砖通道，门槛从低到高：网页刷机（WebSerial）、SD 卡整片镜像、
 * sys 恢复镜像。前两条都要往 Flash 里写「不是本机自己产生的」数据，
 * 而 ADR-10 的基线是「任何升级包必须验签」—— 救砖包不是例外。
 *
 * **裁定 1：网页刷机与 SD 整片镜像都必须验签**（ECDSA-P256，公钥与 OTA 同一把）。
 * 救砖路径恰恰是「设备已经不正常」的时候，此时跳过验签等于给攻击者留了
 * 一条「只要把设备搞砖就能刷任意固件」的捷径。
 *
 * **裁定 2：整片镜像用独立容器 `INKF`，不走 INKP 的两条约束。**
 *   - INKP 的 `part_count ≤ 8` 是应用包 OTA 的约束（一次升级只动系统区）；
 *     整片镜像要覆盖全部分区，包括 user / nvm / reserved，分区数与内容都由
 *     镜像自己描述。
 *   - INKP 的「拒绝 user / nvm / reserved」白名单是 P3 策略（OTA 不碰用户数据）；
 *     救砖的**目的**就是把整片写回去，套用白名单会让救砖永远失败。
 *   两条约束在 INKP 侧**保持不变**（svc_ota.c 一个字都不改）。
 *
 * **裁定 3：不要把应用包当完整镜像写到地址 0。**
 * ADR-23 已经写明「网页刷机与 SD 整片镜像不是同一种包」。这里把它变成可执行的
 * 约束：清单里每一项的 addr 必须等于分区表里该分区的起始地址，
 * 而分区表里没有任何分区的地址是 0 —— 把 INKP 的应用包当整片镜像写地址 0，
 * 在解析阶段就会被拒绝。魔数也不同（INKP vs INKF），双重保险。
 *
 * INKF 布局：
 *   0   4  magic = 'I','N','K','F'
 *   4   2  format_version（= INK_FMT_VERSION）
 *   6   2  part_count（**不受 INKP 的 ≤8 约束**，上限 INK_RESCUE_MAX_PARTS）
 *   8   4  manifest_len（= part_count × 24）
 *   12  4  manifest_crc32（覆盖清单区）
 *   16  4  total_len
 *   20  4  flags（bit0 = 必须验签；本实现无条件验签，这个位只做自描述）
 *   24  64 signature（ECDSA-P256, r||s），覆盖 0..23 + 清单区
 *   88  .. 清单：part_count × 24 B
 *        u32 part_id | u32 addr | u32 raw_len | u32 crc_raw | u32 reserved | u32 reserved
 *   ..  数据区：按清单顺序，各分区原始字节紧密排列（整片镜像不做分块压缩，
 *        救砖路径上「少一层解压」比省几 MB 重要）
 */
#ifndef INK601_APP_INK_APP_RESCUE_H
#define INK601_APP_INK_APP_RESCUE_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/linker/ink_partitions.h"

#define INK_RESCUE_MAGIC_LE 0x464B4E49u /* 'INKF' 小端 */
#define INK_RESCUE_HEADER_BYTES 88u
#define INK_RESCUE_PART_ENTRY_BYTES 24u
/* 整片镜像要能描述全部分区（ADR-02 一共 11 个真实分区），所以上限比 INKP 宽。 */
#define INK_RESCUE_MAX_PARTS 16u

typedef struct {
    uint32_t magic;
    uint16_t format_version;
    uint16_t part_count;
    uint32_t manifest_len;
    uint32_t manifest_crc32;
    uint32_t total_len;
    uint32_t flags;
    uint8_t signature[INK_OTA_SIG_BYTES];
} ink_rescue_header_t;

typedef struct {
    uint32_t part_id;
    uint32_t addr;
    uint32_t raw_len;
    uint32_t crc_raw;
    uint32_t reserved0;
    uint32_t reserved1;
} ink_rescue_part_t;

typedef struct {
    ink_rescue_header_t hdr;
    ink_rescue_part_t parts[INK_RESCUE_MAX_PARTS];
    const uint8_t *img;
    size_t img_len;
    size_t manifest_off;
    size_t data_off;
} ink_rescue_img_t;

/* 解析镜像头 + 清单。错误码：
 *   INK_ERR_FORMAT   魔数不对（把 INKP 当整片镜像传进来就是这里）
 *   INK_ERR_VERSION  格式版本不符
 *   INK_ERR_RANGE    part_count 越界 / 长度自相矛盾 / addr 与分区表不符
 *   INK_ERR_CRC      清单 CRC 不匹配
 * 与 INKP 的关键差异：这里**不**按 OTA 白名单拒绝分区。 */
ink_err_t ink_rescue_parse(const uint8_t *img, size_t len, ink_rescue_img_t *out);

/* 验签（强制）。公钥未烧录 → INK_ERR_SIGNATURE，不做假密钥回落（ADR-10）。
 * 签名覆盖头部 0..23 + 清单区，与 INKP 的覆盖范围一致。 */
ink_err_t ink_rescue_verify(const ink_rescue_img_t *img);

/* 纯函数：整片镜像里这个分区是否允许出现。
 * 与 ink_ota_part_allowed() 的语义**相反**：user / nvm / reserved 全部放行，
 * 因为救砖就是要把整片写回去。 */
bool ink_rescue_part_allowed(uint32_t part_id);

/* 纯函数：这串字节是不是 INKF 整片镜像（魔数判断）。
 * 用途：SD 卡上放的是 INKP 应用包时，必须在这里就被判成「不是整片镜像」，
 * 绝不能拿它去写地址 0。 */
bool ink_rescue_is_full_image(const uint8_t *img, size_t len);

/* 取第 idx 个分区的数据指针与长度，并校验该分区的 crc_raw。 */
ink_err_t ink_rescue_part_data(const ink_rescue_img_t *img, uint16_t idx, const uint8_t **out_data,
                               uint32_t *out_len);

#endif /* INK601_APP_INK_APP_RESCUE_H */
