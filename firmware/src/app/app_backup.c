/* app_backup.c —— 配置备份：设置 + 阅读记录索引 + 加密的蓝牙绑定密钥（ADR-23）
 *
 * 关于绑定密钥：导出时**不解密**，直接把 NVM 里那份「nonce + 密文」搬进备份；
 * 导入时原样写回。这样备份文件里从头到尾没有明文密钥，导出路径上也不存在
 * 「明文在 RAM 里躺过一瞬间」的窗口。代价是备份不能跨设备恢复绑定
 * （设备密钥不同）—— 这恰好是正确行为：绑定密钥本来就该是设备绑定的。
 *
 * 关于书签与笔记：**不进备份**。ADR-23 没写这一条，但 64 本 × 64 书签 × 60 B
 * = 245 KB 已经超过 INK_FS_MAX_FILE_BYTES(64 KB)，硬塞只能砍成「一半书签」，
 * 而「一半书签」会让用户以为书签都还在 —— 比不备份更糟。
 * 书签/笔记属于书籍元数据，随 `<book>.inkmeta` 走；导出路径不产生这两段，
 * 导入路径见到它们整份拒绝（INK_ERR_DENIED），见 ink_backup_tlv_forbidden()。
 */
#include "ink601/app/ink_app_backup.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/hal/ink_hal.h"

/* 设置段的线上长度 36 B。字段全部 4 字节对齐、互不重叠：
 * 早期版本把三个超时阶梯塞在偏移 21/24/28，后一个字段会盖住前一个的末字节，
 * 往返后 pm_light_ms 变成 0x60001388 这种「看着像随机数」的值。
 * 备份格式的错误必须在格式定义里就避免，不能靠测试去发现。 */
#define SETTINGS_WIRE_BYTES 36u
#define INDEX_ENTRY_MAX_BYTES (1u + INK_FS_PATH_MAX + 2u + 4u)

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

ink_err_t ink_backup_settings_encode(const ink_settings_t *s, uint8_t *out, size_t cap,
                                     size_t *out_len)
{
    if ((s == NULL) || (out == NULL) || (out_len == NULL)) {
        return INK_ERR_ARG;
    }
    if (cap < SETTINGS_WIRE_BYTES) {
        return INK_ERR_NOMEM;
    }
    /* 逐字段显式写入：结构体里有 padding，直接 memcpy 会把栈上的垃圾字节
     * 一起写进备份，让两次导出同一份设置得到两份不同的文件。 */
    put_u16(out + 0u, s->font_size);
    put_u16(out + 2u, s->line_height);
    put_u16(out + 4u, s->margin);
    out[6] = s->justify;
    out[7] = s->night_mode;
    put_u32(out + 8u, s->auto_page_ms);
    out[12] = s->language;
    out[13] = s->bl.cold;
    out[14] = s->bl.warm;
    out[15] = s->bl.bright;
    out[16] = s->bl.ct;
    out[17] = s->bl.gamma_tenths;
    out[18] = s->bl.curve;
    out[19] = s->bl.enabled ? 1u : 0u;
    out[20] = s->touch_wake;
    out[21] = 0u; /* 对齐填充：必须写 0，否则栈垃圾会让两次导出得到不同文件 */
    out[22] = 0u;
    out[23] = 0u;
    put_u32(out + 24u, s->pm_light_ms);
    put_u32(out + 28u, s->pm_deep_ms);
    put_u32(out + 32u, s->pm_standby_ms);
    *out_len = SETTINGS_WIRE_BYTES;
    return INK_OK;
}

ink_err_t ink_backup_settings_decode(const uint8_t *buf, size_t len, ink_settings_t *out)
{
    if ((buf == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < SETTINGS_WIRE_BYTES) {
        return INK_ERR_FORMAT;
    }
    ink_settings_default(out);
    out->font_size = get_u16(buf + 0u);
    out->line_height = get_u16(buf + 2u);
    out->margin = get_u16(buf + 4u);
    out->justify = buf[6];
    out->night_mode = buf[7];
    out->auto_page_ms = get_u32(buf + 8u);
    out->language = buf[12];
    out->bl.cold = buf[13];
    out->bl.warm = buf[14];
    out->bl.bright = buf[15];
    out->bl.ct = buf[16];
    out->bl.gamma_tenths = buf[17];
    out->bl.curve = buf[18];
    out->bl.enabled = (buf[19] != 0u);
    out->touch_wake = buf[20];
    out->pm_light_ms = get_u32(buf + 24u);
    out->pm_deep_ms = get_u32(buf + 28u);
    out->pm_standby_ms = get_u32(buf + 32u);
    return INK_OK;
}

ink_err_t ink_backup_index_encode(const ink_backup_index_t *idx, uint8_t *out, size_t cap,
                                  size_t *out_len)
{
    size_t pos = 2u;
    uint16_t i;

    if ((idx == NULL) || (out == NULL) || (out_len == NULL)) {
        return INK_ERR_ARG;
    }
    if (idx->count > INK_BACKUP_INDEX_MAX) {
        return INK_ERR_RANGE;
    }
    if (cap < 2u) {
        return INK_ERR_NOMEM;
    }
    put_u16(out, idx->count);
    for (i = 0; i < idx->count; ++i) {
        size_t n = ink_str_len(idx->items[i].path);
        if (n >= INK_FS_PATH_MAX) {
            n = INK_FS_PATH_MAX - 1u;
        }
        if ((pos + 1u + n + 6u) > cap) {
            return INK_ERR_NOMEM;
        }
        out[pos++] = (uint8_t)n;
        ink_mem_copy(out + pos, idx->items[i].path, n);
        pos += n;
        put_u16(out + pos, idx->items[i].percent_x10);
        pos += 2u;
        put_u32(out + pos, idx->items[i].mtime);
        pos += 4u;
    }
    *out_len = pos;
    return INK_OK;
}

ink_err_t ink_backup_index_decode(const uint8_t *buf, size_t len, ink_backup_index_t *out)
{
    size_t pos = 2u;
    uint16_t count;
    uint16_t i;

    if ((buf == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < 2u) {
        return INK_ERR_FORMAT;
    }
    count = get_u16(buf);
    if (count > INK_BACKUP_INDEX_MAX) {
        return INK_ERR_RANGE;
    }
    ink_mem_set(out, 0, sizeof(*out));
    for (i = 0; i < count; ++i) {
        uint8_t n;
        if ((pos + 1u) > len) {
            return INK_ERR_FORMAT;
        }
        n = buf[pos++];
        /* 路径长度必须自洽：越界就整体拒绝，绝不「尽力解析」——
         * 半个书架索引比没有索引更糟。 */
        if ((n >= INK_FS_PATH_MAX) || ((pos + (size_t)n + 6u) > len)) {
            return INK_ERR_FORMAT;
        }
        ink_mem_copy(out->items[i].path, buf + pos, n);
        out->items[i].path[n] = '\0';
        pos += (size_t)n;
        out->items[i].percent_x10 = get_u16(buf + pos);
        pos += 2u;
        out->items[i].mtime = get_u32(buf + pos);
        pos += 4u;
    }
    out->count = count;
    return INK_OK;
}

bool ink_backup_tlv_forbidden(uint16_t type)
{
    /* 书签与笔记不进配置备份：64 本 × 64 书签 × 60 B = 245 KB，
     * 超过 INK_FS_MAX_FILE_BYTES(64 KB)，只能砍成「一半书签」，
     * 而「一半书签」比没有书签更糟 —— 用户会以为书签都还在。 */
    return (type == INK_BACKUP_TLV_BOOKMARK) || (type == INK_BACKUP_TLV_NOTE);
}

ink_err_t ink_backup_parse(const uint8_t *buf, size_t len, ink_settings_t *out_set,
                           ink_backup_index_t *out_idx, bool *out_has_bond, uint8_t *out_bond,
                           size_t bond_cap, size_t *out_bond_len)
{
    ink_tlv_t items[INK_NVM_MAX_ITEMS];
    uint16_t n = 0u;
    const ink_tlv_t *t;
    uint16_t i;
    ink_err_t err;

    if (out_has_bond != NULL) {
        *out_has_bond = false;
    }
    if (out_bond_len != NULL) {
        *out_bond_len = 0u;
    }
    /* 魔数 / 版本 / CRC 三种失败在这里分流：
     * INK_ERR_FORMAT / INK_ERR_VERSION / INK_ERR_CRC。 */
    err = ink_nvm_tlv_parse(buf, len, items, INK_NVM_MAX_ITEMS, &n);
    if (err != INK_OK) {
        return err;
    }
    /* 书签 / 笔记段一律拒绝：备份的边界是「设置 + 索引 + 绑定密钥」。
     * 见到这两个类型说明这份文件不是本固件导出的（或是被改过的），
     * 「尽力解析」会让人以为书签被恢复了。 */
    for (i = 0u; i < n; ++i) {
        if (ink_backup_tlv_forbidden(items[i].type)) {
            return INK_ERR_DENIED;
        }
    }
    t = ink_nvm_tlv_find(items, n, INK_BACKUP_TLV_SETTINGS);
    if ((t == NULL) || (out_set == NULL)) {
        return INK_ERR_FORMAT; /* 没有设置段的备份不是本固件的备份 */
    }
    err = ink_backup_settings_decode(t->val, t->len, out_set);
    if (err != INK_OK) {
        return err;
    }
    t = ink_nvm_tlv_find(items, n, INK_BACKUP_TLV_READ_INDEX);
    if ((t != NULL) && (out_idx != NULL)) {
        err = ink_backup_index_decode(t->val, t->len, out_idx);
        if (err != INK_OK) {
            return err;
        }
    }
    t = ink_nvm_tlv_find(items, n, INK_BACKUP_TLV_BLE_BOND);
    if ((t != NULL) && (out_bond != NULL) && (t->len <= bond_cap)) {
        ink_mem_copy(out_bond, t->val, t->len);
        if (out_has_bond != NULL) {
            *out_has_bond = true;
        }
        if (out_bond_len != NULL) {
            *out_bond_len = t->len;
        }
    }
    return INK_OK;
}

ink_err_t ink_settings_export(const char *path)
{
    uint8_t *buf;
    uint8_t set_wire[40];
    uint8_t bond[INK_KV_MAX_VAL];
    uint16_t bond_len = 0u;
    size_t set_len = 0u;
    size_t idx_len = 0u;
    size_t total = 0u;
    ink_tlv_t items[3];
    uint16_t n = 0u;
    ink_settings_t set;
    ink_backup_index_t *idx;
    ink_err_t err;

    if ((path == NULL) || !ink_path_is_safe(path)) {
        return INK_ERR_PATH;
    }
    /* 16 KB 放 PSRAM：一份 64 本的索引最大约 7 KB，栈上放不下。 */
    buf = (uint8_t *)ink_hal_psram_alloc(INK_BACKUP_MAX_BYTES);
    idx = (ink_backup_index_t *)ink_hal_psram_alloc(sizeof(ink_backup_index_t));
    if ((buf == NULL) || (idx == NULL)) {
        if (buf != NULL) {
            ink_hal_psram_free(buf);
        }
        if (idx != NULL) {
            ink_hal_psram_free(idx);
        }
        return INK_ERR_NOMEM;
    }
    ink_mem_set(idx, 0, sizeof(*idx));

    if (ink_settings_load(&set) == INK_ERR_EMPTY) {
        ink_settings_default(&set);
    }
    err = ink_backup_settings_encode(&set, set_wire, sizeof(set_wire), &set_len);
    if (err == INK_OK) {
        items[n].type = INK_BACKUP_TLV_SETTINGS;
        items[n].len = (uint16_t)set_len;
        items[n].val = set_wire;
        ++n;
    }
    /* 索引骨架阶段是空的：书架扫描未接入（README 已知限制）。
     * 段仍然写进去，让导入端能区分「没有索引」与「索引为空」。 */
    if (err == INK_OK) {
        err = ink_backup_index_encode(idx, buf + INK_BACKUP_MAX_BYTES - 8192u, 8192u, &idx_len);
    }
    if (err == INK_OK) {
        items[n].type = INK_BACKUP_TLV_READ_INDEX;
        items[n].len = (uint16_t)idx_len;
        items[n].val = buf + INK_BACKUP_MAX_BYTES - 8192u;
        ++n;
    }
    /* 绑定密钥：原样搬 NVM 里的 nonce + 密文，不解密、不重加密。 */
    if ((err == INK_OK) && (ink_nvm_get(INK_KV_BLE_BOND, bond, sizeof(bond), &bond_len) == INK_OK)) {
        items[n].type = INK_BACKUP_TLV_BLE_BOND;
        items[n].len = bond_len;
        items[n].val = bond;
        ++n;
    }
    /* 导出路径只可能产生上面三段；书签 / 笔记段在这里被显式断言掉：
     * 以后谁加了第四段，这道关卡会立刻把「写了禁写类型」变成编译期之外的运行期拒绝。 */
    if (err == INK_OK) {
        uint16_t i;
        for (i = 0u; i < n; ++i) {
            if (ink_backup_tlv_forbidden(items[i].type)) {
                err = INK_ERR_DENIED;
            }
        }
    }
    if (err == INK_OK) {
        err = ink_nvm_tlv_build(items, n, buf, INK_BACKUP_MAX_BYTES, &total);
    }
    if (err == INK_OK) {
        err = ink_fs_write_atomic(path, buf, total);
    }
    ink_hal_psram_free(idx);
    ink_hal_psram_free(buf);
    return err;
}

ink_err_t ink_settings_import(const char *path)
{
    uint8_t *buf;
    ink_settings_t set;
    ink_backup_index_t *idx;
    uint8_t bond[INK_KV_MAX_VAL];
    size_t bond_len = 0u;
    size_t n = 0u;
    bool has_bond = false;
    ink_err_t err;

    if ((path == NULL) || !ink_path_is_safe(path)) {
        return INK_ERR_PATH;
    }
    buf = (uint8_t *)ink_hal_psram_alloc(INK_BACKUP_MAX_BYTES);
    idx = (ink_backup_index_t *)ink_hal_psram_alloc(sizeof(ink_backup_index_t));
    if ((buf == NULL) || (idx == NULL)) {
        if (buf != NULL) {
            ink_hal_psram_free(buf);
        }
        if (idx != NULL) {
            ink_hal_psram_free(idx);
        }
        return INK_ERR_NOMEM;
    }
    err = ink_fs_read_file(path, buf, INK_BACKUP_MAX_BYTES, &n);
    if (err == INK_OK) {
        err = ink_backup_parse(buf, n, &set, idx, &has_bond, bond, sizeof(bond), &bond_len);
    }
    /* 全部校验通过之后才落 NVM：一份坏备份不该把好设置覆盖掉。 */
    if (err == INK_OK) {
        err = ink_settings_save(&set);
    }
    if ((err == INK_OK) && has_bond && (bond_len > 0u)) {
        err = ink_nvm_set(INK_KV_BLE_BOND, bond, (uint16_t)bond_len);
        if (err == INK_OK) {
            err = ink_nvm_flush();
        }
    }
    ink_hal_psram_free(idx);
    ink_hal_psram_free(buf);
    return err;
}
