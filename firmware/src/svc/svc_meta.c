/* svc_meta.c —— <book>.inkmeta 单文件多段容器（ADR-14）
 *
 * 为什么单文件多段：每本书原本要 4 个文件（排版缓存 / 进度 / 书签 / 笔记），
 * 文件数一多，导入导出、备份、掉电一致性都变复杂；合成一个容器后，
 * 「写完」是一个原子动作（配合 ink_fs_write_atomic），不会出现
 * 「进度更新了但书签没落盘」的中间态。
 */
#include "ink601/svc/ink_svc_meta.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/hal/ink_hal.h"

#define META_LAYOUT_PAYLOAD 20u
#define META_PROGRESS_PAYLOAD 20u
#define META_BM_ENTRY 60u
#define META_NOTE_ENTRY 136u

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

void ink_meta_init(ink_meta_t *m)
{
    if (m == NULL) {
        return;
    }
    ink_mem_set(m, 0, sizeof(*m));
}

/* 写段头并返回负载起始偏移；负载写完后由 seg_finish 回填 CRC。 */
static size_t seg_begin(uint8_t *out, size_t pos, uint16_t type, uint32_t payload_len)
{
    out[pos + 0u] = (uint8_t)'I';
    out[pos + 1u] = (uint8_t)'N';
    out[pos + 2u] = (uint8_t)'K';
    out[pos + 3u] = (uint8_t)'S';
    put_u16(out + pos + 4u, type);
    put_u16(out + pos + 6u, 0u);
    put_u32(out + pos + 8u, payload_len);
    put_u32(out + pos + 12u, 0u);
    return pos + INK_META_SEG_HEADER_BYTES;
}

static void seg_finish(uint8_t *out, size_t hdr_pos, uint32_t payload_len)
{
    uint32_t crc = ink_crc32(out + hdr_pos + INK_META_SEG_HEADER_BYTES, (size_t)payload_len);
    put_u32(out + hdr_pos + 12u, crc);
}

ink_err_t ink_meta_encode(const ink_meta_t *m, uint8_t *out, size_t cap, size_t *out_len)
{
    size_t pos = INK_META_HEADER_BYTES;
    uint16_t segs = 0;
    uint32_t crc;
    uint16_t i;

    if ((m == NULL) || (out == NULL) || (out_len == NULL)) {
        return INK_ERR_ARG;
    }
    if (cap < INK_META_HEADER_BYTES) {
        return INK_ERR_NOMEM;
    }

    if (m->has_layout) {
        size_t hdr = pos;
        size_t p;
        if ((pos + INK_META_SEG_HEADER_BYTES + META_LAYOUT_PAYLOAD) > cap) {
            return INK_ERR_NOMEM;
        }
        p = seg_begin(out, pos, INK_META_SEG_LAYOUT, META_LAYOUT_PAYLOAD);
        put_u32(out + p, m->layout.style_hash);
        put_u16(out + p + 4u, m->layout.chapter);
        put_u16(out + p + 6u, m->layout.page_count);
        put_u32(out + p + 8u, m->layout.page_index_off);
        put_u32(out + p + 12u, m->layout.chapter_off);
        put_u32(out + p + 16u, m->layout.payload_len);
        seg_finish(out, hdr, META_LAYOUT_PAYLOAD);
        pos = p + META_LAYOUT_PAYLOAD;
        ++segs;
    }

    if (m->has_progress) {
        size_t hdr = pos;
        size_t p;
        if ((pos + INK_META_SEG_HEADER_BYTES + META_PROGRESS_PAYLOAD) > cap) {
            return INK_ERR_NOMEM;
        }
        p = seg_begin(out, pos, INK_META_SEG_PROGRESS, META_PROGRESS_PAYLOAD);
        put_u16(out + p, m->progress.chapter);
        put_u16(out + p + 2u, m->progress.page);
        put_u16(out + p + 4u, m->progress.anchor_line);
        put_u16(out + p + 6u, m->progress.anchor_col);
        put_u32(out + p + 8u, m->progress.timestamp);
        put_u16(out + p + 12u, m->progress.percent_x10);
        put_u16(out + p + 14u, m->progress.flags);
        put_u32(out + p + 16u, 0u); /* 预留：后续加「阅读时长」等字段时不破坏格式 */
        seg_finish(out, hdr, META_PROGRESS_PAYLOAD);
        pos = p + META_PROGRESS_PAYLOAD;
        ++segs;
    }

    if (m->bm_count > 0u) {
        size_t hdr = pos;
        size_t p;
        uint32_t plen = 4u + ((uint32_t)m->bm_count * META_BM_ENTRY);
        if ((pos + INK_META_SEG_HEADER_BYTES + (size_t)plen) > cap) {
            return INK_ERR_NOMEM;
        }
        p = seg_begin(out, pos, INK_META_SEG_BOOKMARK, plen);
        put_u16(out + p, m->bm_count);
        put_u16(out + p + 2u, 0u);
        for (i = 0; i < m->bm_count; ++i) {
            uint8_t *e = out + p + 4u + ((size_t)i * META_BM_ENTRY);
            put_u16(e, m->bm[i].chapter);
            put_u16(e + 2u, m->bm[i].page);
            put_u16(e + 4u, m->bm[i].anchor_line);
            put_u16(e + 6u, m->bm[i].anchor_off);
            put_u32(e + 8u, m->bm[i].timestamp);
            ink_mem_copy(e + 12u, m->bm[i].note, INK_META_NOTE_LEN);
        }
        seg_finish(out, hdr, plen);
        pos = p + (size_t)plen;
        ++segs;
    }

    if (m->note_count > 0u) {
        size_t hdr = pos;
        size_t p;
        uint32_t plen = 4u + ((uint32_t)m->note_count * META_NOTE_ENTRY);
        if ((pos + INK_META_SEG_HEADER_BYTES + (size_t)plen) > cap) {
            return INK_ERR_NOMEM;
        }
        p = seg_begin(out, pos, INK_META_SEG_NOTE, plen);
        put_u16(out + p, m->note_count);
        put_u16(out + p + 2u, 0u);
        for (i = 0; i < m->note_count; ++i) {
            uint8_t *e = out + p + 4u + ((size_t)i * META_NOTE_ENTRY);
            put_u16(e, m->notes[i].page);
            put_u16(e + 2u, m->notes[i].anchor_line);
            put_u32(e + 4u, m->notes[i].timestamp);
            ink_mem_copy(e + 8u, m->notes[i].text, INK_META_TEXT_LEN);
        }
        seg_finish(out, hdr, plen);
        pos = p + (size_t)plen;
        ++segs;
    }

    out[0] = (uint8_t)'I';
    out[1] = (uint8_t)'N';
    out[2] = (uint8_t)'K';
    out[3] = (uint8_t)'M';
    put_u16(out + 4, INK_META_VERSION);
    put_u16(out + 6, segs);
    put_u32(out + 8, (uint32_t)pos);
    crc = ink_crc32_update(INK_CRC32_INIT, out, 12u);
    crc = ink_crc32_update(crc, out + INK_META_HEADER_BYTES, pos - INK_META_HEADER_BYTES);
    put_u32(out + 12, crc);

    *out_len = pos;
    return INK_OK;
}

static ink_err_t decode_layout(const uint8_t *p, uint32_t len, ink_meta_t *m)
{
    if (len < META_LAYOUT_PAYLOAD) {
        return INK_ERR_RANGE;
    }
    m->has_layout = true;
    m->layout.style_hash = get_u32(p);
    m->layout.chapter = get_u16(p + 4u);
    m->layout.page_count = get_u16(p + 6u);
    m->layout.page_index_off = get_u32(p + 8u);
    m->layout.chapter_off = get_u32(p + 12u);
    m->layout.payload_len = get_u32(p + 16u);
    return INK_OK;
}

static ink_err_t decode_progress(const uint8_t *p, uint32_t len, ink_meta_t *m)
{
    if (len < META_PROGRESS_PAYLOAD) {
        return INK_ERR_RANGE;
    }
    m->has_progress = true;
    m->progress.chapter = get_u16(p);
    m->progress.page = get_u16(p + 2u);
    m->progress.anchor_line = get_u16(p + 4u);
    m->progress.anchor_col = get_u16(p + 6u);
    m->progress.timestamp = get_u32(p + 8u);
    m->progress.percent_x10 = get_u16(p + 12u);
    m->progress.flags = get_u16(p + 14u);
    return INK_OK;
}

static ink_err_t decode_bookmarks(const uint8_t *p, uint32_t len, ink_meta_t *m)
{
    uint16_t cnt;
    uint16_t i;

    if (len < 4u) {
        return INK_ERR_RANGE;
    }
    cnt = get_u16(p);
    if (cnt > INK_META_MAX_BOOKMARKS) {
        return INK_ERR_RANGE;
    }
    if ((4u + ((uint32_t)cnt * META_BM_ENTRY)) > len) {
        return INK_ERR_RANGE;
    }
    for (i = 0; i < cnt; ++i) {
        const uint8_t *e = p + 4u + ((size_t)i * META_BM_ENTRY);
        m->bm[i].chapter = get_u16(e);
        m->bm[i].page = get_u16(e + 2u);
        m->bm[i].anchor_line = get_u16(e + 4u);
        m->bm[i].anchor_off = get_u16(e + 6u);
        m->bm[i].timestamp = get_u32(e + 8u);
        ink_mem_copy(m->bm[i].note, e + 12u, INK_META_NOTE_LEN);
        m->bm[i].note[INK_META_NOTE_LEN - 1u] = '\0';
    }
    m->bm_count = cnt;
    return INK_OK;
}

static ink_err_t decode_notes(const uint8_t *p, uint32_t len, ink_meta_t *m)
{
    uint16_t cnt;
    uint16_t i;

    if (len < 4u) {
        return INK_ERR_RANGE;
    }
    cnt = get_u16(p);
    if (cnt > INK_META_MAX_NOTES) {
        return INK_ERR_RANGE;
    }
    if ((4u + ((uint32_t)cnt * META_NOTE_ENTRY)) > len) {
        return INK_ERR_RANGE;
    }
    for (i = 0; i < cnt; ++i) {
        const uint8_t *e = p + 4u + ((size_t)i * META_NOTE_ENTRY);
        m->notes[i].page = get_u16(e);
        m->notes[i].anchor_line = get_u16(e + 2u);
        m->notes[i].timestamp = get_u32(e + 4u);
        ink_mem_copy(m->notes[i].text, e + 8u, INK_META_TEXT_LEN);
        m->notes[i].text[INK_META_TEXT_LEN - 1u] = '\0';
    }
    m->note_count = cnt;
    return INK_OK;
}

ink_err_t ink_meta_decode(const uint8_t *buf, size_t len, ink_meta_t *out)
{
    uint16_t segs;
    uint32_t total;
    uint32_t crc_stored;
    uint32_t crc;
    size_t pos;
    uint16_t i;

    if ((buf == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < INK_META_HEADER_BYTES) {
        return INK_ERR_FORMAT;
    }
    if ((buf[0] != (uint8_t)'I') || (buf[1] != (uint8_t)'N') || (buf[2] != (uint8_t)'K') ||
        (buf[3] != (uint8_t)'M')) {
        return INK_ERR_FORMAT;
    }
    if (get_u16(buf + 4) != INK_META_VERSION) {
        return INK_ERR_VERSION;
    }
    segs = get_u16(buf + 6);
    total = get_u32(buf + 8);
    if ((total < INK_META_HEADER_BYTES) || ((size_t)total > len)) {
        return INK_ERR_RANGE;
    }
    crc_stored = get_u32(buf + 12);
    crc = ink_crc32_update(INK_CRC32_INIT, buf, 12u);
    crc = ink_crc32_update(crc, buf + INK_META_HEADER_BYTES, (size_t)total - INK_META_HEADER_BYTES);
    if (crc != crc_stored) {
        return INK_ERR_CRC;
    }

    ink_meta_init(out);
    pos = INK_META_HEADER_BYTES;
    for (i = 0; i < segs; ++i) {
        uint16_t type;
        uint32_t plen;
        uint32_t scrc;
        ink_err_t err;

        if ((pos + INK_META_SEG_HEADER_BYTES) > (size_t)total) {
            return INK_ERR_RANGE;
        }
        if ((buf[pos] != (uint8_t)'I') || (buf[pos + 1u] != (uint8_t)'N') ||
            (buf[pos + 2u] != (uint8_t)'K') || (buf[pos + 3u] != (uint8_t)'S')) {
            return INK_ERR_FORMAT;
        }
        type = get_u16(buf + pos + 4u);
        plen = get_u32(buf + pos + 8u);
        scrc = get_u32(buf + pos + 12u);
        pos += INK_META_SEG_HEADER_BYTES;
        if ((pos + (size_t)plen) > (size_t)total) {
            return INK_ERR_RANGE;
        }
        /* 每段独立校验 CRC：任何一个段损坏都整体拒绝，绝不「尽力解析」。 */
        if (ink_crc32(buf + pos, (size_t)plen) != scrc) {
            return INK_ERR_CRC;
        }
        switch (type) {
        case INK_META_SEG_LAYOUT:
            err = decode_layout(buf + pos, plen, out);
            break;
        case INK_META_SEG_PROGRESS:
            err = decode_progress(buf + pos, plen, out);
            break;
        case INK_META_SEG_BOOKMARK:
            err = decode_bookmarks(buf + pos, plen, out);
            break;
        case INK_META_SEG_NOTE:
            err = decode_notes(buf + pos, plen, out);
            break;
        default:
            err = INK_OK; /* 未知段类型跳过（向前兼容），但 CRC 已经校验过 */
            break;
        }
        if (err != INK_OK) {
            return err;
        }
        pos += (size_t)plen;
    }
    return INK_OK;
}

ink_err_t ink_meta_save(const char *path, const ink_meta_t *m)
{
    uint8_t *buf;
    size_t n = 0;
    ink_err_t err;

    if ((path == NULL) || (m == NULL)) {
        return INK_ERR_ARG;
    }
    buf = (uint8_t *)ink_hal_psram_alloc(INK_META_MAX_BYTES);
    if (buf == NULL) {
        return INK_ERR_NOMEM;
    }
    err = ink_meta_encode(m, buf, INK_META_MAX_BYTES, &n);
    if (err == INK_OK) {
        /* 走原子写：tmp + fsync + rename，掉电不会留下半个 .inkmeta。 */
        err = ink_fs_write_atomic(path, buf, n);
    }
    ink_hal_psram_free(buf);
    return err;
}

ink_err_t ink_meta_load(const char *path, ink_meta_t *out)
{
    uint8_t *buf;
    size_t n = 0;
    ink_err_t err;

    if ((path == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    buf = (uint8_t *)ink_hal_psram_alloc(INK_META_MAX_BYTES);
    if (buf == NULL) {
        return INK_ERR_NOMEM;
    }
    err = ink_fs_read_file(path, buf, INK_META_MAX_BYTES, &n);
    if (err == INK_OK) {
        err = ink_meta_decode(buf, n, out);
    }
    ink_hal_psram_free(buf);
    return err;
}

ink_err_t ink_meta_bm_add(ink_meta_t *m, const ink_meta_bookmark_t *bm)
{
    if ((m == NULL) || (bm == NULL)) {
        return INK_ERR_ARG;
    }
    if (m->bm_count >= INK_META_MAX_BOOKMARKS) {
        return INK_ERR_OVERFLOW;
    }
    m->bm[m->bm_count] = *bm;
    m->bm[m->bm_count].note[INK_META_NOTE_LEN - 1u] = '\0';
    m->bm_count++;
    return INK_OK;
}

ink_err_t ink_meta_bm_del(ink_meta_t *m, uint16_t idx)
{
    uint16_t i;

    if (m == NULL) {
        return INK_ERR_ARG;
    }
    if (idx >= m->bm_count) {
        return INK_ERR_RANGE;
    }
    for (i = idx; (i + 1u) < m->bm_count; ++i) {
        m->bm[i] = m->bm[i + 1u];
    }
    m->bm_count--;
    return INK_OK;
}

void ink_meta_set_progress(ink_meta_t *m, uint16_t chapter, uint16_t page, uint16_t line,
                           uint16_t col, uint32_t timestamp, uint16_t percent_x10)
{
    if (m == NULL) {
        return;
    }
    m->has_progress = true;
    m->progress.chapter = chapter;
    m->progress.page = page;
    m->progress.anchor_line = line;
    m->progress.anchor_col = col;
    m->progress.timestamp = timestamp;
    m->progress.percent_x10 = percent_x10;
}

