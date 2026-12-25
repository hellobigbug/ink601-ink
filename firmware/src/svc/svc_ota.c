/* svc_ota.c —— INKP 包解析、A/B 槽选择、签名与防回滚（ADR-15）
 *
 * 硬约束（P3）：升级包**只包含系统区**。user / nvm 出现在清单里 → 直接拒绝。
 * 不做「跳过它继续升级」：那等于给攻击者一个「把用户书籍清空」的开关。
 *
 * 分区表也在这里定义（C 侧唯一真源），链接脚本与 OTA 共用同一份数值。
 */
#include "ink601/svc/ink_svc_ota.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/ink_version.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/linker/ink_partitions.h"

const ink_part_info_t g_ink_part_table[INK_PART_COUNT] = {
    {INK_PART_NONE, "none", 0u, 0u, false},
    {INK_PART_FTABLE, "ftable", INK_PART_ADDR_FTABLE, INK_PART_SIZE_FTABLE, true},
    {INK_PART_FTABLE_B, "ftable_b", INK_PART_ADDR_FTABLE_B, INK_PART_SIZE_FTABLE_B, true},
    /* bootloader 单槽且不可回滚：写坏即变砖，只允许走 sys 恢复镜像的专用通道升级，
     * 常规 OTA 包不接受它。 */
    {INK_PART_BOOTLOADER, "bootloader", INK_PART_ADDR_BOOTLOADER, INK_PART_SIZE_BOOTLOADER, false},
    {INK_PART_SYS, "sys", INK_PART_ADDR_SYS, INK_PART_SIZE_SYS, true},
    {INK_PART_APP_A, "app_a", INK_PART_ADDR_APP_A, INK_PART_SIZE_APP, true},
    {INK_PART_APP_B, "app_b", INK_PART_ADDR_APP_B, INK_PART_SIZE_APP, true},
    {INK_PART_SYSRES_A, "sysres_a", INK_PART_ADDR_SYSRES_A, INK_PART_SIZE_SYSRES, true},
    {INK_PART_SYSRES_B, "sysres_b", INK_PART_ADDR_SYSRES_B, INK_PART_SIZE_SYSRES, true},
    /* user / nvm / reserved：永不进升级包 —— OTA 失败或回滚都不影响书籍与进度。 */
    {INK_PART_USER, "user", INK_PART_ADDR_USER, INK_PART_SIZE_USER, false},
    {INK_PART_NVM, "nvm", INK_PART_ADDR_NVM, INK_PART_SIZE_NVM, false},
    {INK_PART_RESERVED, "reserved", INK_PART_ADDR_RESERVED, INK_PART_SIZE_RESERVED, false}};

const ink_part_info_t *ink_part_get(ink_part_id_t id)
{
    if (((int)id < 0) || ((int)id >= (int)INK_PART_COUNT)) {
        return NULL;
    }
    return &g_ink_part_table[(int)id];
}

const ink_part_info_t *ink_part_by_name(const char *name)
{
    int i;

    if (name == NULL) {
        return NULL;
    }
    for (i = 0; i < (int)INK_PART_COUNT; ++i) {
        if (ink_str_eq(g_ink_part_table[i].name, name)) {
            return &g_ink_part_table[i];
        }
    }
    return NULL;
}

bool ink_part_is_ota_writable(ink_part_id_t id)
{
    const ink_part_info_t *p = ink_part_get(id);

    return (p != NULL) ? p->ota_writable : false;
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ink_ota_part_allowed(uint32_t part_id)
{
    if ((part_id == 0u) || (part_id >= (uint32_t)INK_PART_COUNT)) {
        return false;
    }
    return ink_part_is_ota_writable((ink_part_id_t)part_id);
}

ink_err_t ink_ota_parse(const uint8_t *pkg, size_t len, ink_ota_pkg_t *out)
{
    uint16_t part_count;
    uint32_t manifest_len;
    uint16_t i;

    if ((pkg == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < INK_OTA_HEADER_BYTES) {
        return INK_ERR_FORMAT;
    }
    ink_mem_set(out, 0, sizeof(*out));

    out->hdr.magic = get_u32(pkg);
    if (out->hdr.magic != INK_OTA_MAGIC) {
        return INK_ERR_FORMAT;
    }
    out->hdr.format_version = get_u16(pkg + 4u);
    if (out->hdr.format_version != INK_FMT_VERSION) {
        return INK_ERR_VERSION;
    }
    part_count = get_u16(pkg + 6u);
    if ((part_count == 0u) || (part_count > INK_OTA_MAX_PARTS)) {
        return INK_ERR_RANGE;
    }
    out->hdr.part_count = part_count;
    out->hdr.security_counter = get_u32(pkg + 8u);
    manifest_len = get_u32(pkg + 12u);
    out->hdr.manifest_crc32 = get_u32(pkg + 16u);
    out->hdr.total_len = get_u32(pkg + 20u);
    ink_mem_copy(out->hdr.signature, pkg + 24u, INK_OTA_SIG_BYTES);

    if (manifest_len != ((uint32_t)part_count * INK_OTA_PART_ENTRY_BYTES)) {
        return INK_ERR_RANGE;
    }
    if ((size_t)out->hdr.total_len > len) {
        return INK_ERR_RANGE;
    }
    out->manifest_off = INK_OTA_HEADER_BYTES;
    if ((out->manifest_off + (size_t)manifest_len) > len) {
        return INK_ERR_RANGE;
    }
    if (ink_crc32(pkg + out->manifest_off, (size_t)manifest_len) != out->hdr.manifest_crc32) {
        return INK_ERR_CRC;
    }
    out->blocks_off = out->manifest_off + (size_t)manifest_len;
    out->pkg = pkg;
    out->pkg_len = len;
    out->hdr.manifest_len = manifest_len;

    for (i = 0; i < part_count; ++i) {
        const uint8_t *e = pkg + out->manifest_off + ((size_t)i * INK_OTA_PART_ENTRY_BYTES);
        ink_ota_part_t *p = &out->parts[i];

        p->part_id = get_u32(e);
        p->addr = get_u32(e + 4u);
        p->raw_len = get_u32(e + 8u);
        p->comp_len = get_u32(e + 12u);
        p->crc_raw = get_u32(e + 16u);
        p->block_count = get_u32(e + 20u);
        p->flags = get_u16(e + 24u);
        p->reserved = get_u16(e + 26u);

        /* ★ 策略关卡：user / nvm 出现在清单里 → 整个包作废。 */
        if (!ink_ota_part_allowed(p->part_id)) {
            return INK_ERR_DENIED;
        }
    }
    return INK_OK;
}

ink_err_t ink_ota_verify(const ink_ota_pkg_t *pkg)
{
    uint8_t msg[24u + (INK_OTA_MAX_PARTS * INK_OTA_PART_ENTRY_BYTES)];
    uint8_t pub[INK_OTA_PUBKEY_BYTES];
    size_t n;

    if ((pkg == NULL) || (pkg->pkg == NULL)) {
        return INK_ERR_ARG;
    }
    if (pkg->hdr.manifest_len > (INK_OTA_MAX_PARTS * INK_OTA_PART_ENTRY_BYTES)) {
        return INK_ERR_RANGE;
    }
    /* 设备未烧录公钥 → 拒绝升级，不做假密钥回落（ADR-10）。 */
    if (!ink_sec_pubkey_present()) {
        return INK_ERR_SIGNATURE;
    }
    if (ink_sec_get_pubkey(pub) != INK_OK) {
        return INK_ERR_SIGNATURE;
    }
    /* 签名覆盖包头前 24 字节 + 清单区。 */
    ink_mem_copy(msg, pkg->pkg, 24u);
    n = 24u;
    ink_mem_copy(msg + n, pkg->pkg + pkg->manifest_off, pkg->hdr.manifest_len);
    n += pkg->hdr.manifest_len;
    return ink_sec_ecdsa_verify(msg, n, pkg->hdr.signature, pub);
}

ink_err_t ink_ota_check_rollback(uint32_t pkg_counter, uint32_t device_counter)
{
    return ink_sec_rollback_check(pkg_counter, device_counter);
}

ink_part_id_t ink_ota_target_slot(ink_part_id_t active_slot)
{
    /* 永远写非活动槽：写坏了旧槽还在，bootloader 校验失败可以直接回退。 */
    return (active_slot == INK_PART_APP_A) ? INK_PART_APP_B : INK_PART_APP_A;
}

ink_part_id_t ink_ota_target_sysres(ink_part_id_t active_sysres)
{
    return (active_sysres == INK_PART_SYSRES_A) ? INK_PART_SYSRES_B : INK_PART_SYSRES_A;
}

ink_err_t ink_ota_block_get(const ink_ota_pkg_t *pkg, const ink_ota_part_t *part, uint32_t blk,
                            const uint8_t **out_data, uint32_t *out_comp_len,
                            uint32_t *out_raw_len)
{
    size_t pos;
    uint16_t pi;
    uint32_t bi;

    if ((pkg == NULL) || (part == NULL) || (out_data == NULL) || (pkg->pkg == NULL)) {
        return INK_ERR_ARG;
    }
    /* 块没有索引表，只能顺序扫。调用方应按分区顺序取块，避免重复扫描。 */
    pos = pkg->blocks_off;
    for (pi = 0; pi < pkg->hdr.part_count; ++pi) {
        const ink_ota_part_t *p = &pkg->parts[pi];
        for (bi = 0; bi < p->block_count; ++bi) {
            uint32_t magic;
            uint32_t comp;
            uint32_t raw;
            uint32_t crc;

            if ((pos + INK_OTA_BLOCK_HEADER_BYTES) > pkg->pkg_len) {
                return INK_ERR_RANGE;
            }
            magic = get_u32(pkg->pkg + pos);
            comp = get_u32(pkg->pkg + pos + 4u);
            raw = get_u32(pkg->pkg + pos + 8u);
            crc = get_u32(pkg->pkg + pos + 12u);
            if (magic != INK_OTA_BLOCK_MAGIC) {
                return INK_ERR_FORMAT;
            }
            if ((pos + INK_OTA_BLOCK_HEADER_BYTES + (size_t)comp) > pkg->pkg_len) {
                return INK_ERR_RANGE;
            }
            if ((p == part) && (bi == blk)) {
                if (ink_crc32(pkg->pkg + pos + INK_OTA_BLOCK_HEADER_BYTES, (size_t)comp) != crc) {
                    return INK_ERR_CRC;
                }
                *out_data = pkg->pkg + pos + INK_OTA_BLOCK_HEADER_BYTES;
                if (out_comp_len != NULL) {
                    *out_comp_len = comp;
                }
                if (out_raw_len != NULL) {
                    *out_raw_len = raw;
                }
                return INK_OK;
            }
            pos += INK_OTA_BLOCK_HEADER_BYTES + (size_t)comp;
        }
    }
    return INK_ERR_NOT_FOUND;
}

static ink_err_t apply_part(const ink_ota_pkg_t *pkg, const ink_ota_part_t *part,
                            uint32_t target_addr)
{
    uint8_t *raw;
    uint32_t blk;
    uint32_t crc = INK_CRC32_INIT;
    uint32_t written = 0u;
    ink_err_t err = INK_OK;

#if defined(INK_HOST)
    /* 主机构建不写 NAND（没有真实分区），只验证解压 + CRC 校验这条链。 */
    INK_UNUSED(target_addr);
#endif

    raw = (uint8_t *)ink_hal_psram_alloc(INK_OTA_BLOCK_BYTES);
    if (raw == NULL) {
        return INK_ERR_NOMEM;
    }
    for (blk = 0; blk < part->block_count; ++blk) {
        const uint8_t *data = NULL;
        uint32_t comp = 0u;
        uint32_t rawlen = 0u;

        err = ink_ota_block_get(pkg, part, blk, &data, &comp, &rawlen);
        if (err != INK_OK) {
            break;
        }
        if (rawlen > INK_OTA_BLOCK_BYTES) {
            err = INK_ERR_NOMEM;
            break;
        }
        if ((part->flags & INK_OTA_FLAG_COMPRESSED) != 0u) {
            /* EZIP 硬件 deflate（基址 0x50006000）。 */
            err = ink_hal_ezip_inflate(data, (size_t)comp, raw, (size_t)rawlen);
            if (err != INK_OK) {
                break;
            }
        } else {
            if (comp != rawlen) {
                err = INK_ERR_FORMAT;
                break;
            }
            ink_mem_copy(raw, data, (size_t)rawlen);
        }
        crc = ink_crc32_update(crc, raw, (size_t)rawlen);
#if !defined(INK_HOST)
        err = ink_hal_nand_write(target_addr + written, raw, (size_t)rawlen);
        if (err != INK_OK) {
            break;
        }
#endif
        written += rawlen;
    }
    if ((err == INK_OK) && (written != part->raw_len)) {
        err = INK_ERR_FORMAT;
    }
    /* 逐分区校验 crc_raw：全部通过才允许切槽位指针。 */
    if ((err == INK_OK) && (crc != part->crc_raw)) {
        err = INK_ERR_CRC;
    }
    ink_hal_psram_free(raw);
    return err;
}

ink_err_t ink_ota_apply(const ink_ota_pkg_t *pkg, ink_part_id_t active_slot,
                        ink_part_id_t active_sysres, uint32_t device_counter,
                        uint32_t *out_new_counter)
{
    uint16_t i;
    ink_err_t err;

    if ((pkg == NULL) || (out_new_counter == NULL)) {
        return INK_ERR_ARG;
    }
    err = ink_ota_verify(pkg);
    if (err != INK_OK) {
        return err;
    }
    err = ink_ota_check_rollback(pkg->hdr.security_counter, device_counter);
    if (err != INK_OK) {
        return err;
    }

    for (i = 0; i < pkg->hdr.part_count; ++i) {
        const ink_ota_part_t *p = &pkg->parts[i];
        uint32_t addr = p->addr;

        if ((p->part_id == (uint32_t)INK_PART_APP_A) ||
            (p->part_id == (uint32_t)INK_PART_APP_B)) {
            addr = ink_part_get(ink_ota_target_slot(active_slot))->addr;
        } else if ((p->part_id == (uint32_t)INK_PART_SYSRES_A) ||
                   (p->part_id == (uint32_t)INK_PART_SYSRES_B)) {
            addr = ink_part_get(ink_ota_target_sysres(active_sysres))->addr;
        }
        err = apply_part(pkg, p, addr);
        if (err != INK_OK) {
            return err; /* 失败即中止：旧槽完全没被动过，bootloader 会继续用旧槽 */
        }
    }

#if !defined(INK_HOST)
    {
        /* 全部校验通过 → 原子切换 FTABLE 槽位指针并递增防回滚计数。
         * 主机分支不写 NAND（没有真实分区），只验证整条策略链。 */
        uint8_t ftable[16];
        ink_mem_set(ftable, 0, sizeof(ftable));
        ftable[0] = (uint8_t)(active_slot == INK_PART_APP_A ? INK_PART_APP_B : INK_PART_APP_A);
        ftable[1] = (uint8_t)(active_sysres == INK_PART_SYSRES_A ? INK_PART_SYSRES_B
                                                                 : INK_PART_SYSRES_A);
        ftable[4] = (uint8_t)(pkg->hdr.security_counter & 0xFFu);
        ftable[5] = (uint8_t)((pkg->hdr.security_counter >> 8) & 0xFFu);
        ftable[6] = (uint8_t)((pkg->hdr.security_counter >> 16) & 0xFFu);
        ftable[7] = (uint8_t)((pkg->hdr.security_counter >> 24) & 0xFFu);
        {
            uint32_t c = ink_crc32(ftable, 12u);
            ftable[12] = (uint8_t)(c & 0xFFu);
            ftable[13] = (uint8_t)((c >> 8) & 0xFFu);
            ftable[14] = (uint8_t)((c >> 16) & 0xFFu);
            ftable[15] = (uint8_t)((c >> 24) & 0xFFu);
        }
        (void)ink_hal_nand_erase(INK_PART_ADDR_FTABLE, INK_HW_NAND_BLOCK_SIZE);
        err = ink_hal_nand_write(INK_PART_ADDR_FTABLE, ftable, sizeof(ftable));
        if (err != INK_OK) {
            return err;
        }
    }
#endif

    *out_new_counter = pkg->hdr.security_counter;
    return INK_OK;
}
