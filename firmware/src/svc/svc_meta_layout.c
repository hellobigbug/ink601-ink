/* svc_meta_layout.c —— 排版缓存的唯一权威源与旧 `.inkl` 只读迁移（ADR-05 × ADR-14）
 *
 * 单独成文件：svc_meta.c 是 `.inkmeta` 容器本体（编码 / 解码 / 书签 / 进度），
 * 而这里是「两份载体之间谁说了算」的裁定与兼容层。
 * 混在一起时，「迁移要不要覆盖坏文件」这种策略问题会被埋在 TLV 编解码中间。
 *
 * 裁定：`.inkmeta` 的 type=1 段是唯一权威，独立 `.inkl` 废弃。
 *   - 写：只写 `.inkmeta`（与进度、书签同一次原子写，掉电不会只丢一半）；
 *   - 读：权威源有 type=1 段 → 直接用；没有 → 回退读 `.inkl`，成功后立刻迁移；
 *   - 迁移后不写也不删 `.inkl`（删文件是导入/书架的职责）。
 * `ink_layout_legacy_encode()` 只给单测造夹具用，固件运行期没有任何 `.inkl` 写入路径。
 */
#include "ink601/svc/ink_svc_meta.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_fs.h"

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

ink_err_t ink_layout_legacy_encode(const ink_meta_layout_t *l, uint8_t *out, size_t cap,
                                   size_t *out_len)
{
    uint32_t crc;

    if ((l == NULL) || (out == NULL) || (out_len == NULL)) {
        return INK_ERR_ARG;
    }
    if (cap < INK_LAYOUT_LEGACY_TOTAL_BYTES) {
        return INK_ERR_NOMEM;
    }
    out[0] = (uint8_t)'I';
    out[1] = (uint8_t)'N';
    out[2] = (uint8_t)'K';
    out[3] = (uint8_t)'L';
    put_u16(out + 4u, INK_LAYOUT_LEGACY_VERSION);
    put_u16(out + 6u, 0u);
    put_u32(out + 8u, 0u); /* CRC 占位 */
    /* 负载字段与 type=1 段逐项相同，所以迁移只是「搬 20 B」，不做语义转换。 */
    put_u32(out + 12u, l->style_hash);
    put_u16(out + 16u, l->chapter);
    put_u16(out + 18u, l->page_count);
    put_u32(out + 20u, l->page_index_off);
    put_u32(out + 24u, l->chapter_off);
    put_u32(out + 28u, l->payload_len);
    crc = ink_crc32(out + INK_LAYOUT_LEGACY_HEADER_BYTES, INK_LAYOUT_LEGACY_PAYLOAD_BYTES);
    put_u32(out + 8u, crc);
    *out_len = INK_LAYOUT_LEGACY_TOTAL_BYTES;
    return INK_OK;
}

ink_err_t ink_layout_legacy_decode(const uint8_t *buf, size_t len, ink_meta_layout_t *out)
{
    if ((buf == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < INK_LAYOUT_LEGACY_TOTAL_BYTES) {
        return INK_ERR_FORMAT;
    }
    if ((buf[0] != (uint8_t)'I') || (buf[1] != (uint8_t)'N') || (buf[2] != (uint8_t)'K') ||
        (buf[3] != (uint8_t)'L')) {
        return INK_ERR_FORMAT;
    }
    if (get_u16(buf + 4u) != INK_LAYOUT_LEGACY_VERSION) {
        return INK_ERR_VERSION;
    }
    if (ink_crc32(buf + INK_LAYOUT_LEGACY_HEADER_BYTES, INK_LAYOUT_LEGACY_PAYLOAD_BYTES) !=
        get_u32(buf + 8u)) {
        return INK_ERR_CRC;
    }
    out->style_hash = get_u32(buf + 12u);
    out->chapter = get_u16(buf + 16u);
    out->page_count = get_u16(buf + 18u);
    out->page_index_off = get_u32(buf + 20u);
    out->chapter_off = get_u32(buf + 24u);
    out->payload_len = get_u32(buf + 28u);
    return INK_OK;
}

ink_err_t ink_meta_layout_load(const char *meta_path, const char *legacy_path, ink_meta_t *m,
                               bool *out_migrated)
{
    uint8_t buf[INK_LAYOUT_LEGACY_TOTAL_BYTES];
    size_t n = 0u;
    ink_err_t meta_err;
    ink_err_t err;

    if ((meta_path == NULL) || (m == NULL)) {
        return INK_ERR_ARG;
    }
    if (out_migrated != NULL) {
        *out_migrated = false;
    }

    meta_err = ink_meta_load(meta_path, m);
    if ((meta_err == INK_OK) && m->has_layout) {
        return INK_OK; /* 权威源里有，直接用 */
    }
    /* 权威源里没有 type=1 段（或压根没有 .inkmeta）：回退读旧 .inkl。 */
    if (legacy_path == NULL) {
        return (meta_err == INK_OK) ? INK_ERR_NOT_FOUND : meta_err;
    }
    err = ink_fs_read_file(legacy_path, buf, sizeof(buf), &n);
    if (err != INK_OK) {
        /* 旧文件也没有：.inkmeta 损坏就上抛它的错误码，否则统一报「没有缓存」。 */
        return (meta_err == INK_OK) ? INK_ERR_NOT_FOUND : meta_err;
    }
    if (meta_err != INK_OK) {
        /* .inkmeta 读不出来（不存在或损坏）却还想迁移：
         * 损坏的 .inkmeta 里可能有进度与书签，覆盖它等于丢数据 —— 不迁移。 */
        return meta_err;
    }
    err = ink_layout_legacy_decode(buf, n, &m->layout);
    if (err != INK_OK) {
        return err;
    }
    m->has_layout = true;
    /* 读成功就立刻迁进权威源：下一次打开这本书不再需要 .inkl，
     * 而 .inkl 本身一个字节都不写（写路径已废弃）。 */
    err = ink_meta_save(meta_path, m);
    if (err != INK_OK) {
        return err;
    }
    if (out_migrated != NULL) {
        *out_migrated = true;
    }
    return INK_OK;
}
