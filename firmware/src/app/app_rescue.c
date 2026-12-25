/* app_rescue.c —— 救砖通道的 INKF 容器：解析 + 强制验签（ADR-23 / ADR-10）
 *
 * 这个文件只做「这份镜像是不是我们自己的、是不是完整的」这件事，
 * 不写 Flash：真正落盘由 BSP 的刷机通道（WebSerial / SD）完成，
 * 但**验签关卡在这里**，两条通道都必须先过它。
 *
 * 与 svc_ota.c 的分工：
 *   INKP（应用包 OTA）—— 只含系统区，user/nvm/reserved 出现在清单里就整包作废，
 *                        part_count ≤ 8。这两条约束一个字节都不改。
 *   INKF（整片镜像）  —— 覆盖全部分区，分区数与地址由镜像自己描述，
 *                        但仍然必须验签。
 * 两者魔数不同，解析器不会把 INKP 当成整片镜像；即便有人改了魔数，
 * 「清单 addr 必须等于分区表地址」这条也会把「写到地址 0」拦下来
 * （分区表里没有任何分区的起始地址是 0）。
 */
#include "ink601/app/ink_app_rescue.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/ink_version.h"

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ink_rescue_part_allowed(uint32_t part_id)
{
    /* 与 ink_ota_part_allowed() 刻意相反：整片镜像就是要写 user / nvm / reserved。
     * 只排除「不存在的分区号」，0（INK_PART_NONE）不是分区。 */
    return (part_id != (uint32_t)INK_PART_NONE) && (part_id < (uint32_t)INK_PART_COUNT);
}

bool ink_rescue_is_full_image(const uint8_t *img, size_t len)
{
    if ((img == NULL) || (len < 4u)) {
        return false;
    }
    return get_u32(img) == INK_RESCUE_MAGIC_LE;
}

ink_err_t ink_rescue_parse(const uint8_t *img, size_t len, ink_rescue_img_t *out)
{
    uint32_t manifest_len;
    uint16_t part_count;
    uint16_t i;

    if ((img == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < INK_RESCUE_HEADER_BYTES) {
        return INK_ERR_FORMAT;
    }
    ink_mem_set(out, 0, sizeof(*out));

    out->hdr.magic = get_u32(img);
    if (out->hdr.magic != INK_RESCUE_MAGIC_LE) {
        /* INKP 应用包会走到这里：它的魔数是 'INKP'。
         * 「把应用包当完整镜像写到地址 0」这条契约靠这一句 + 下面的地址校验双重拦住。 */
        return INK_ERR_FORMAT;
    }
    out->hdr.format_version = get_u16(img + 4u);
    if (out->hdr.format_version != INK_FMT_VERSION) {
        return INK_ERR_VERSION;
    }
    part_count = get_u16(img + 6u);
    if ((part_count == 0u) || (part_count > INK_RESCUE_MAX_PARTS)) {
        return INK_ERR_RANGE;
    }
    out->hdr.part_count = part_count;
    manifest_len = get_u32(img + 8u);
    out->hdr.manifest_len = manifest_len; /* 验签要按它取清单区，漏赋值会让签名只覆盖头部 */
    out->hdr.manifest_crc32 = get_u32(img + 12u);
    out->hdr.total_len = get_u32(img + 16u);
    out->hdr.flags = get_u32(img + 20u);
    ink_mem_copy(out->hdr.signature, img + 24u, INK_OTA_SIG_BYTES);

    if (manifest_len != ((uint32_t)part_count * INK_RESCUE_PART_ENTRY_BYTES)) {
        return INK_ERR_RANGE;
    }
    if ((size_t)out->hdr.total_len > len) {
        return INK_ERR_RANGE;
    }
    out->manifest_off = INK_RESCUE_HEADER_BYTES;
    if ((out->manifest_off + (size_t)manifest_len) > (size_t)out->hdr.total_len) {
        return INK_ERR_RANGE;
    }
    if (ink_crc32(img + out->manifest_off, (size_t)manifest_len) != out->hdr.manifest_crc32) {
        return INK_ERR_CRC;
    }
    out->data_off = out->manifest_off + (size_t)manifest_len;
    out->img = img;
    out->img_len = (size_t)out->hdr.total_len;

    for (i = 0u; i < part_count; ++i) {
        const uint8_t *e = img + out->manifest_off + ((size_t)i * INK_RESCUE_PART_ENTRY_BYTES);
        ink_rescue_part_t *p = &out->parts[i];
        const ink_part_info_t *info;

        p->part_id = get_u32(e);
        p->addr = get_u32(e + 4u);
        p->raw_len = get_u32(e + 8u);
        p->crc_raw = get_u32(e + 12u);
        p->reserved0 = get_u32(e + 16u);
        p->reserved1 = get_u32(e + 20u);

        if (!ink_rescue_part_allowed(p->part_id)) {
            return INK_ERR_RANGE;
        }
        info = ink_part_get((ink_part_id_t)p->part_id);
        if (info == NULL) {
            return INK_ERR_RANGE;
        }
        /* 地址必须等于分区表里该分区的起始地址，且不许越过分区大小。
         * 这一条是「不要把应用包当完整镜像写到地址 0」的可执行形式：
         * 分区表里没有任何分区的地址是 0，写 0 的清单在这里就被拒。 */
        if (p->addr != info->addr) {
            return INK_ERR_RANGE;
        }
        if (p->raw_len > info->size) {
            return INK_ERR_RANGE;
        }
    }
    return INK_OK;
}

ink_err_t ink_rescue_verify(const ink_rescue_img_t *img)
{
    uint8_t msg[24u + (INK_RESCUE_MAX_PARTS * INK_RESCUE_PART_ENTRY_BYTES)];
    uint8_t pub[INK_OTA_PUBKEY_BYTES];
    size_t n;

    if ((img == NULL) || (img->img == NULL)) {
        return INK_ERR_ARG;
    }
    if (img->hdr.manifest_len > (INK_RESCUE_MAX_PARTS * INK_RESCUE_PART_ENTRY_BYTES)) {
        return INK_ERR_RANGE;
    }
    /* 设备未烧录公钥 → 拒绝。不做原厂那种假密钥回落（ADR-10）。
     * 救砖通道尤其不能放松：设备已经不正常了，此时放行等于把唯一的门槛拆掉。 */
    if (!ink_sec_pubkey_present()) {
        return INK_ERR_SIGNATURE;
    }
    if (ink_sec_get_pubkey(pub) != INK_OK) {
        return INK_ERR_SIGNATURE;
    }
    /* 签名覆盖头部前 24 字节 + 清单区（与 INKP 一致）。 */
    ink_mem_copy(msg, img->img, 24u);
    n = 24u;
    ink_mem_copy(msg + n, img->img + img->manifest_off, img->hdr.manifest_len);
    n += img->hdr.manifest_len;
    return ink_sec_ecdsa_verify(msg, n, img->hdr.signature, pub);
}

ink_err_t ink_rescue_part_data(const ink_rescue_img_t *img, uint16_t idx, const uint8_t **out_data,
                               uint32_t *out_len)
{
    size_t pos;
    uint16_t i;

    if ((img == NULL) || (img->img == NULL) || (out_data == NULL)) {
        return INK_ERR_ARG;
    }
    if (idx >= img->hdr.part_count) {
        return INK_ERR_RANGE;
    }
    /* 数据区按清单顺序紧密排列，所以要先累加前面各分区的长度。 */
    pos = img->data_off;
    for (i = 0u; i < idx; ++i) {
        pos += (size_t)img->parts[i].raw_len;
    }
    if ((pos + (size_t)img->parts[idx].raw_len) > img->img_len) {
        return INK_ERR_RANGE;
    }
    if (ink_crc32(img->img + pos, (size_t)img->parts[idx].raw_len) != img->parts[idx].crc_raw) {
        return INK_ERR_CRC;
    }
    *out_data = img->img + pos;
    if (out_len != NULL) {
        *out_len = img->parts[idx].raw_len;
    }
    return INK_OK;
}
