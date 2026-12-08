/* svc_nvm.c —— TLV 容器（魔数 INKV）+ KV 设置（ADR-14）
 *
 * 容器带 CRC：NAND 上的一个翻转位如果不校验，会被当成「合法设置」读进来，
 * 表现为「亮度突然变成 0」「字号变成 65535」这类无法复现的怪现象。
 */
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/linker/ink_partitions.h"

#define INK_NVM_HOST_PATH "nvm/settings.inkv"
/* 落盘缓冲。最坏情况 = 头部 16 B + 128 项 × (4 B TLV 头 + 32 B 值) = 4624 B，
 * 原来按「一个 NAND 页（4096 B）」开，条目上限提到 128 之后必然放不下：
 * ink_nvm_flush() 会静默返回 INK_ERR_NOMEM，设置看起来「存上了」但一掉电就没了。
 * 开两个页（8192 B）留出余量，双备份各占一块（128 KB 块，远大于 8 KB）。 */
#define INK_NVM_STORE_BYTES 8192u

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

ink_err_t ink_nvm_tlv_build(const ink_tlv_t *items, uint16_t count, uint8_t *out, size_t cap,
                            size_t *out_len)
{
    size_t total = INK_NVM_HEADER_BYTES;
    size_t pos;
    uint16_t i;
    uint32_t crc;

    if ((out == NULL) || (out_len == NULL) || ((items == NULL) && (count > 0u))) {
        return INK_ERR_ARG;
    }
    for (i = 0; i < count; ++i) {
        total += 4u + (size_t)items[i].len;
    }
    if (total > cap) {
        return INK_ERR_NOMEM;
    }

    /* 魔数按字节写，不依赖主机字节序：'I','N','K','V'。 */
    out[0] = (uint8_t)'I';
    out[1] = (uint8_t)'N';
    out[2] = (uint8_t)'K';
    out[3] = (uint8_t)'V';
    put_u16(out + 4, INK_NVM_VERSION);
    put_u16(out + 6, count);
    put_u32(out + 8, (uint32_t)total);
    put_u32(out + 12, 0u); /* CRC 占位，下面再回填 */

    pos = INK_NVM_HEADER_BYTES;
    for (i = 0; i < count; ++i) {
        put_u16(out + pos, items[i].type);
        put_u16(out + pos + 2u, items[i].len);
        pos += 4u;
        if (items[i].len > 0u) {
            ink_mem_copy(out + pos, items[i].val, items[i].len);
            pos += items[i].len;
        }
    }

    /* CRC 覆盖头部前 12 字节 + 全部 TLV（不含 CRC 字段自身）。 */
    crc = ink_crc32_update(INK_CRC32_INIT, out, 12u);
    crc = ink_crc32_update(crc, out + INK_NVM_HEADER_BYTES, total - INK_NVM_HEADER_BYTES);
    put_u32(out + 12, crc);

    *out_len = total;
    return INK_OK;
}

ink_err_t ink_nvm_tlv_parse(const uint8_t *buf, size_t len, ink_tlv_t *out, uint16_t max_items,
                            uint16_t *out_count)
{
    uint16_t version;
    uint16_t count;
    uint32_t total;
    uint32_t crc_stored;
    uint32_t crc;
    size_t pos;
    uint16_t i;

    if ((buf == NULL) || (out == NULL) || (out_count == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < INK_NVM_HEADER_BYTES) {
        return INK_ERR_FORMAT;
    }
    if ((buf[0] != (uint8_t)'I') || (buf[1] != (uint8_t)'N') || (buf[2] != (uint8_t)'K') ||
        (buf[3] != (uint8_t)'V')) {
        return INK_ERR_FORMAT;
    }
    version = get_u16(buf + 4);
    if (version != INK_NVM_VERSION) {
        return INK_ERR_VERSION;
    }
    count = get_u16(buf + 6);
    total = get_u32(buf + 8);
    if ((total < INK_NVM_HEADER_BYTES) || ((size_t)total > len)) {
        return INK_ERR_RANGE;
    }
    crc_stored = get_u32(buf + 12);
    crc = ink_crc32_update(INK_CRC32_INIT, buf, 12u);
    crc = ink_crc32_update(crc, buf + INK_NVM_HEADER_BYTES, (size_t)total - INK_NVM_HEADER_BYTES);
    if (crc != crc_stored) {
        return INK_ERR_CRC;
    }
    if (count > max_items) {
        return INK_ERR_OVERFLOW;
    }

    pos = INK_NVM_HEADER_BYTES;
    for (i = 0; i < count; ++i) {
        uint16_t tlen;
        if ((pos + 4u) > (size_t)total) {
            return INK_ERR_RANGE;
        }
        tlen = get_u16(buf + pos + 2u);
        pos += 4u;
        if ((pos + (size_t)tlen) > (size_t)total) {
            return INK_ERR_RANGE;
        }
        /* val 直接指向调用方缓冲，调用方要保证 buf 在使用期间不被释放。 */
        out[i].type = get_u16(buf + pos - 4u);
        out[i].len = tlen;
        out[i].val = buf + pos;
        pos += (size_t)tlen;
    }
    *out_count = count;
    return INK_OK;
}

const ink_tlv_t *ink_nvm_tlv_find(const ink_tlv_t *items, uint16_t count, uint16_t type)
{
    uint16_t i;

    if (items == NULL) {
        return NULL;
    }
    for (i = 0; i < count; ++i) {
        if (items[i].type == type) {
            return &items[i];
        }
    }
    return NULL;
}

ink_err_t ink_kv_pack(const ink_kv_t *kvs, uint16_t count, uint8_t *out, size_t cap,
                      size_t *out_len)
{
    ink_tlv_t items[INK_NVM_MAX_ITEMS];
    uint16_t i;

    if ((kvs == NULL) && (count > 0u)) {
        return INK_ERR_ARG;
    }
    if (count > INK_NVM_MAX_ITEMS) {
        return INK_ERR_OVERFLOW;
    }
    for (i = 0; i < count; ++i) {
        items[i].type = kvs[i].key;
        items[i].len = kvs[i].len;
        items[i].val = kvs[i].val;
    }
    return ink_nvm_tlv_build(items, count, out, cap, out_len);
}

ink_err_t ink_kv_unpack(const uint8_t *buf, size_t len, ink_kv_t *out, uint16_t max_items,
                        uint16_t *out_count)
{
    ink_tlv_t items[INK_NVM_MAX_ITEMS];
    uint16_t n = 0;
    uint16_t i;
    ink_err_t err;

    if ((out == NULL) || (out_count == NULL)) {
        return INK_ERR_ARG;
    }
    err = ink_nvm_tlv_parse(buf, len, items, INK_NVM_MAX_ITEMS, &n);
    if (err != INK_OK) {
        return err;
    }
    if (n > max_items) {
        return INK_ERR_OVERFLOW;
    }
    for (i = 0; i < n; ++i) {
        if (items[i].len > INK_KV_MAX_VAL) {
            return INK_ERR_RANGE;
        }
        out[i].key = items[i].type;
        out[i].len = items[i].len;
        ink_mem_copy(out[i].val, items[i].val, items[i].len);
    }
    *out_count = n;
    return INK_OK;
}

/* ---- 运行期 KV 镜像 ---- */

/* 128 × 36 B = 4.5 KB 常驻 .bss。放静态而不是栈：nvm 读写可能在 svc / pm
 * 多个线程上发生，4 KB 的 pm 线程栈放不下这张表。
 * ink_kv_pack/unpack 内部还有一张 128 × 8 B = 1 KB 的 TLV 影子表，
 * 它们只在落盘/载入路径上用（svc 线程 16 KB 栈），别挪到 pm 线程调用。 */
static ink_kv_t s_kv[INK_NVM_MAX_ITEMS];
static uint16_t s_kv_count;
static uint8_t s_store[INK_NVM_STORE_BYTES];
static ink_hal_mutex_t s_nvm_lock; /* ADR-13 的 ink_nvm_mutex */

void ink_nvm_reset(void)
{
    ink_hal_mutex_lock(&s_nvm_lock);
    ink_mem_set(s_kv, 0, sizeof(s_kv));
    s_kv_count = 0u;
    ink_hal_mutex_unlock(&s_nvm_lock);
}

uint16_t ink_nvm_count(void)
{
    return s_kv_count;
}

ink_err_t ink_nvm_set(uint16_t key, const void *val, uint16_t len)
{
    uint16_t i;

    if ((val == NULL) || (len == 0u) || (len > INK_KV_MAX_VAL)) {
        return INK_ERR_ARG;
    }
    ink_hal_mutex_lock(&s_nvm_lock);
    for (i = 0; i < s_kv_count; ++i) {
        if (s_kv[i].key == key) {
            s_kv[i].len = len;
            ink_mem_copy(s_kv[i].val, val, len);
            ink_hal_mutex_unlock(&s_nvm_lock);
            return INK_OK;
        }
    }
    if (s_kv_count >= INK_NVM_MAX_ITEMS) {
        ink_hal_mutex_unlock(&s_nvm_lock);
        return INK_ERR_OVERFLOW;
    }
    s_kv[s_kv_count].key = key;
    s_kv[s_kv_count].len = len;
    ink_mem_copy(s_kv[s_kv_count].val, val, len);
    s_kv_count++;
    ink_hal_mutex_unlock(&s_nvm_lock);
    return INK_OK;
}

ink_err_t ink_nvm_get(uint16_t key, void *out, uint16_t cap, uint16_t *out_len)
{
    uint16_t i;

    if (out == NULL) {
        return INK_ERR_ARG;
    }
    for (i = 0; i < s_kv_count; ++i) {
        if (s_kv[i].key == key) {
            if (cap < s_kv[i].len) {
                return INK_ERR_NOMEM;
            }
            ink_mem_copy(out, s_kv[i].val, s_kv[i].len);
            if (out_len != NULL) {
                *out_len = s_kv[i].len;
            }
            return INK_OK;
        }
    }
    return INK_ERR_NOT_FOUND;
}

ink_err_t ink_nvm_flush(void)
{
    size_t n = 0;
    ink_err_t err;

    ink_hal_mutex_lock(&s_nvm_lock);
    err = ink_kv_pack(s_kv, s_kv_count, s_store, sizeof(s_store), &n);
    if (err == INK_OK) {
#if defined(INK_HOST)
        err = ink_fs_write_atomic(INK_NVM_HOST_PATH, s_store, n);
#else
        /* 目标：nvm 分区（0x68500000）主副本 + 下一块做备份副本。
         * 双备份是为了容忍 NAND 坏块 —— 只写一份的话，一次坏块就丢全部设置。 */
        (void)ink_hal_nand_erase(INK_PART_ADDR_NVM, INK_HW_NAND_BLOCK_SIZE);
        err = ink_hal_nand_write(INK_PART_ADDR_NVM, s_store, n);
        if (err == INK_OK) {
            (void)ink_hal_nand_erase(INK_PART_ADDR_NVM + INK_HW_NAND_BLOCK_SIZE,
                                     INK_HW_NAND_BLOCK_SIZE);
            err = ink_hal_nand_write(INK_PART_ADDR_NVM + INK_HW_NAND_BLOCK_SIZE, s_store, n);
        }
#endif
    }
    ink_hal_mutex_unlock(&s_nvm_lock);
    return err;
}

ink_err_t ink_nvm_load(void)
{
    size_t n = 0;
    uint16_t cnt = 0;
    ink_err_t err;

    ink_hal_mutex_lock(&s_nvm_lock);
#if defined(INK_HOST)
    err = ink_fs_read_file(INK_NVM_HOST_PATH, s_store, sizeof(s_store), &n);
#else
    err = ink_hal_nand_read(INK_PART_ADDR_NVM, s_store, sizeof(s_store));
    n = sizeof(s_store);
#endif
    if (err == INK_OK) {
        err = ink_kv_unpack(s_store, n, s_kv, INK_NVM_MAX_ITEMS, &cnt);
    }
#if !defined(INK_HOST)
    if (err != INK_OK) {
        /* 主副本坏了就试备份 —— 这正是双备份存在的意义。 */
        err = ink_hal_nand_read(INK_PART_ADDR_NVM + INK_HW_NAND_BLOCK_SIZE, s_store,
                                sizeof(s_store));
        if (err == INK_OK) {
            err = ink_kv_unpack(s_store, sizeof(s_store), s_kv, INK_NVM_MAX_ITEMS, &cnt);
        }
    }
#endif
    if (err == INK_OK) {
        s_kv_count = cnt;
    }
    ink_hal_mutex_unlock(&s_nvm_lock);
    return err;
}
