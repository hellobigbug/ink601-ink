/* svc_waveform.c —— 波形 bin 解析 + LUT 展开 + bin↔CSV（ADR-03/14）
 *
 * 解析时把「魔数错」「版本错」「结构越界」区分开：现场排查时，
 * 「刷花了」的原因可能是文件坏了、也可能是资源区版本对不上，
 * 一个笼统的 error 会让定位多花半天。
 */
#include "ink601/svc/ink_svc_waveform.h"
#include "ink601/svc/ink_svc_crc.h"

/* 14 温区（半开区间）。与契约文档逐项对齐；解析时还会校验 bin 里的实际边界
 * 是否与这张表一致 —— 波形文件被改过而固件没改，是「同一台机器两批屏表现不同」
 * 的常见原因。 */
const int16_t g_ink_wave_zone_min[INK_WAVE_ZONE_COUNT] = {0,  3,  6,  9,  12, 15, 18,
                                                          21, 24, 27, 30, 33, 38, 43};
const int16_t g_ink_wave_zone_max[INK_WAVE_ZONE_COUNT] = {3,  6,  9,  12, 15, 18, 21,
                                                          24, 27, 30, 33, 38, 43, 60};

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static ink_err_t parse_header(const uint8_t *p, ink_wave_header_t *h)
{
    h->magic = rd_u32(p);
    h->version = p[4];
    h->zone_count = p[5];
    h->drv_full = p[6];
    h->drv_partial = p[7];
    h->frame_bytes = rd_u32(p + 8);
    h->frames_full = rd_u32(p + 12);
    h->frames_partial = rd_u32(p + 16);
    h->frame_data_off = rd_u32(p + 20);

    if (h->magic != INK_WAVE_MAGIC) {
        return INK_ERR_FORMAT;
    }
    if (h->version != INK_WAVE_VERSION) {
        return INK_ERR_VERSION;
    }
    if (h->zone_count != INK_WAVE_ZONE_COUNT) {
        return INK_ERR_RANGE;
    }
    if (h->frame_bytes != INK_WAVE_FRAME_BYTES) {
        return INK_ERR_RANGE;
    }
    if ((h->drv_full != INK_WAVE_DRV_FULL) || (h->drv_partial != INK_WAVE_DRV_PARTIAL)) {
        return INK_ERR_FORMAT;
    }
    return INK_OK;
}

ink_err_t ink_wave_parse(const void *blob, size_t len, ink_wave_t *out)
{
    const uint8_t *p = (const uint8_t *)blob;
    size_t zone_table_off;
    size_t zone_table_end;
    uint32_t need_frames = 0;
    uint8_t i;
    ink_err_t err;

    if ((blob == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len < INK_WAVE_HEADER_BYTES) {
        return INK_ERR_FORMAT;
    }
    err = parse_header(p, &out->hdr);
    if (err != INK_OK) {
        return err;
    }
    if (len > INK_WAVE_MAX_FILE_BYTES) {
        return INK_ERR_RANGE;
    }

    zone_table_off = INK_WAVE_HEADER_BYTES;
    zone_table_end = zone_table_off + ((size_t)INK_WAVE_ZONE_COUNT * INK_WAVE_ZONE_ENTRY_BYTES);
    if (len < zone_table_end) {
        return INK_ERR_FORMAT;
    }
    if ((size_t)out->hdr.frame_data_off < zone_table_end) {
        return INK_ERR_RANGE;
    }
    if ((size_t)out->hdr.frame_data_off > len) {
        return INK_ERR_RANGE;
    }

    for (i = 0; i < INK_WAVE_ZONE_COUNT; ++i) {
        const uint8_t *e = p + zone_table_off + ((size_t)i * INK_WAVE_ZONE_ENTRY_BYTES);
        ink_wave_zone_t *z = &out->zones[i];

        z->temp_min_c = (int16_t)rd_u16(e);
        z->temp_max_c = (int16_t)rd_u16(e + 2);
        z->off_full = rd_u16(e + 4);
        z->off_partial = rd_u16(e + 6);
        z->cnt_full = e[8];
        z->cnt_partial = e[9];
        z->drv_full = e[10];
        z->drv_partial = e[11];
        z->crc = rd_u32(e + 12);

        /* 温区边界必须与契约表一致，且单调递增。 */
        if ((z->temp_min_c != g_ink_wave_zone_min[i]) ||
            (z->temp_max_c != g_ink_wave_zone_max[i])) {
            return INK_ERR_RANGE;
        }
        if (z->drv_full != INK_WAVE_DRV_FULL || z->drv_partial != INK_WAVE_DRV_PARTIAL) {
            return INK_ERR_FORMAT;
        }
        if ((z->cnt_full == 0u) || (z->cnt_partial == 0u)) {
            return INK_ERR_RANGE;
        }
        {
            uint32_t end_full = (uint32_t)z->off_full + (uint32_t)z->cnt_full;
            uint32_t end_part = (uint32_t)z->off_partial + (uint32_t)z->cnt_partial;
            if (end_full > need_frames) {
                need_frames = end_full;
            }
            if (end_part > need_frames) {
                need_frames = end_part;
            }
        }
    }

    out->blob = p;
    out->blob_len = len;
    out->frames = p + out->hdr.frame_data_off;
    out->frames_len = len - (size_t)out->hdr.frame_data_off;
    if (out->frames_len < ((size_t)need_frames * INK_WAVE_FRAME_BYTES)) {
        return INK_ERR_RANGE;
    }
    return INK_OK;
}

ink_err_t ink_wave_verify_crc(const ink_wave_t *w, uint8_t zone_idx)
{
    const ink_wave_zone_t *z;
    const uint8_t *data;
    size_t len;

    if ((w == NULL) || (zone_idx >= INK_WAVE_ZONE_COUNT)) {
        return INK_ERR_ARG;
    }
    z = &w->zones[zone_idx];
    /* 两个表共用同一片帧数据区，按各自偏移取。 */
    data = w->frames + ((size_t)z->off_full * INK_WAVE_FRAME_BYTES);
    len = (size_t)z->cnt_full * INK_WAVE_FRAME_BYTES;
    if (((size_t)z->off_full * INK_WAVE_FRAME_BYTES) + len > w->frames_len) {
        return INK_ERR_RANGE;
    }
    if (ink_crc32(data, len) != z->crc) {
        return INK_ERR_CRC;
    }
    return INK_OK;
}

ink_err_t ink_wave_zone_index(const ink_wave_t *w, int16_t temp_c, uint8_t *out_idx)
{
    uint8_t i;

    if ((w == NULL) || (out_idx == NULL)) {
        return INK_ERR_ARG;
    }
    for (i = 0; i < INK_WAVE_ZONE_COUNT; ++i) {
        if ((temp_c >= w->zones[i].temp_min_c) && (temp_c < w->zones[i].temp_max_c)) {
            *out_idx = i;
            return INK_OK;
        }
    }
    /* 不做「兜底档」：原厂那种「精确匹配 12/24/45，其余走兜底档」的做法
     * 正是残影与偏色的来源。越界就明确报错，让上层决定是否拒绝刷新。 */
    return INK_ERR_TEMP;
}

/* 刷新路径用的容错温区查找：越界时钳到首/末区，而不是拒绝刷新。
 * 严格接口 ink_wave_zone_index 保持返回 INK_ERR_TEMP，供工具与单测断言。
 * 理由：温度来自 FP9931 读数，最后一区是 [43,60)，60 °C 及以上在格式上越界，
 * 但「因为读数 60 °C 就不刷屏」是不可接受的产品行为；钳位后仍然会走末区波形，
 * 与原厂「其余全走兜底档」相比至少有明确的档位语义。 */
static uint8_t wave_zone_index_clamped(const ink_wave_t *w, int16_t temp_c)
{
    uint8_t idx = 0u;

    if (ink_wave_zone_index(w, temp_c, &idx) == INK_OK) {
        return idx;
    }
    if (temp_c < w->zones[0].temp_min_c) {
        return 0u;
    }
    return (uint8_t)(INK_WAVE_ZONE_COUNT - 1u);
}

ink_err_t ink_wave_get_frames(const ink_wave_t *w, int16_t temp_c, bool full,
                              const uint8_t **out_frames, uint8_t *out_count)
{
    uint8_t idx = 0;
    const ink_wave_zone_t *z;
    uint16_t off;
    uint8_t cnt;

    if ((w == NULL) || (out_frames == NULL) || (out_count == NULL)) {
        return INK_ERR_ARG;
    }
    idx = wave_zone_index_clamped(w, temp_c);
    z = &w->zones[idx];
    off = full ? z->off_full : z->off_partial;
    cnt = full ? z->cnt_full : z->cnt_partial;
    if (((size_t)off + (size_t)cnt) * INK_WAVE_FRAME_BYTES > w->frames_len) {
        return INK_ERR_RANGE;
    }
    *out_frames = w->frames + ((size_t)off * INK_WAVE_FRAME_BYTES);
    *out_count = cnt;
    return INK_OK;
}

void ink_wave_lut_unpack(const uint8_t frame[INK_WAVE_FRAME_BYTES],
                         uint16_t lut[INK_WAVE_LUT_ENTRIES])
{
    uint32_t i;

    for (i = 0; i < INK_WAVE_FRAME_BYTES; ++i) {
        uint8_t b = frame[i];
        /* 2bit 码 × 8 → 电压档位 0 / 8 / 16 / 24。
         * 格式允许 4 档（码值 0..3），原厂实测只用到 0..2（即 0/8/16），
         * 但 24 是合法取值，自定义波形可以用，不要在解析层把它丢掉。 */
        lut[(4u * i) + 0u] = (uint16_t)(((uint32_t)(b >> 6) & 3u) * 8u);
        lut[(4u * i) + 1u] = (uint16_t)(((uint32_t)(b >> 4) & 3u) * 8u);
        lut[(4u * i) + 2u] = (uint16_t)(((uint32_t)(b >> 2) & 3u) * 8u);
        lut[(4u * i) + 3u] = (uint16_t)(((uint32_t)b & 3u) * 8u);
    }
}

static uint8_t lut_code_of(uint16_t v)
{
    uint32_t c;

    if (v > 24u) {
        v = 24u;
    }
    c = ((uint32_t)v + 4u) / 8u;
    if (c > 3u) {
        c = 3u;
    }
    return (uint8_t)c;
}

void ink_wave_lut_pack(const uint16_t lut[INK_WAVE_LUT_ENTRIES],
                       uint8_t frame[INK_WAVE_FRAME_BYTES])
{
    uint32_t i;

    for (i = 0; i < INK_WAVE_FRAME_BYTES; ++i) {
        uint8_t b = 0;
        b |= (uint8_t)(lut_code_of(lut[(4u * i) + 0u]) << 6);
        b |= (uint8_t)(lut_code_of(lut[(4u * i) + 1u]) << 4);
        b |= (uint8_t)(lut_code_of(lut[(4u * i) + 2u]) << 2);
        b |= (uint8_t)(lut_code_of(lut[(4u * i) + 3u]));
        frame[i] = b;
    }
}

uint16_t ink_wave_lut_lookup(const uint16_t lut[INK_WAVE_LUT_ENTRIES], uint8_t old_gray,
                             uint8_t new_gray)
{
    if ((old_gray > 15u) || (new_gray > 15u)) {
        return 0xFFFFu;
    }
    /* 转移表索引 = 旧灰 × 16 + 新灰。 */
    return lut[((uint32_t)old_gray * 16u) + (uint32_t)new_gray];
}

ink_err_t ink_wave_bin_to_csv(const uint8_t *frames, uint8_t frame_count, char *out, size_t out_cap,
                              size_t *out_len)
{
    size_t pos = 0;
    uint32_t f;
    uint32_t i;

    if ((frames == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    for (f = 0; f < (uint32_t)frame_count; ++f) {
        const uint8_t *fr = frames + ((size_t)f * INK_WAVE_FRAME_BYTES);
        for (i = 0; i < INK_WAVE_LUT_ENTRIES; ++i) {
            uint8_t byte = fr[i / 4u];
            uint32_t shift = 6u - (2u * (i % 4u));
            uint8_t code = (uint8_t)(((uint32_t)byte >> shift) & 3u);
            /* 数字 + 分隔符 + 结尾 NUL，至少留 3 字节。 */
            if ((pos + 3u) > out_cap) {
                return INK_ERR_NOMEM;
            }
            out[pos++] = (char)('0' + code);
            out[pos++] = (i == (INK_WAVE_LUT_ENTRIES - 1u)) ? '\n' : ',';
        }
    }
    if ((pos + 1u) > out_cap) {
        return INK_ERR_NOMEM;
    }
    out[pos] = '\0';
    if (out_len != NULL) {
        *out_len = pos;
    }
    return INK_OK;
}

ink_err_t ink_wave_csv_to_bin(const char *csv, size_t csv_len, uint8_t *out_frames,
                              uint8_t max_frames, uint8_t *out_count)
{
    uint8_t cur[INK_WAVE_FRAME_BYTES];
    uint32_t n_val = 0;
    uint8_t frames = 0;
    bool pending = false;
    uint8_t pending_val = 0;
    size_t i;

    if ((csv == NULL) || (out_frames == NULL) || (out_count == NULL)) {
        return INK_ERR_ARG;
    }
    ink_mem_set(cur, 0, sizeof(cur));

    for (i = 0; i <= csv_len; ++i) {
        char c = (i < csv_len) ? csv[i] : ',';
        if ((c >= '0') && (c <= '9')) {
            if (c > '3') {
                return INK_ERR_RANGE; /* 2bit 码只能是 0..3 */
            }
            if (pending) {
                return INK_ERR_FORMAT; /* 一个码只允许一位 */
            }
            pending_val = (uint8_t)(c - '0');
            pending = true;
        } else if ((c == ',') || (c == ' ') || (c == '\t') || (c == '\r') || (c == '\n')) {
            if (pending) {
                uint32_t shift;
                if (n_val >= INK_WAVE_LUT_ENTRIES) {
                    return INK_ERR_FORMAT;
                }
                shift = 6u - (2u * (n_val % 4u));
                cur[n_val / 4u] |= (uint8_t)((uint32_t)pending_val << shift);
                ++n_val;
                pending = false;
                if (n_val == INK_WAVE_LUT_ENTRIES) {
                    if (frames >= max_frames) {
                        return INK_ERR_OVERFLOW;
                    }
                    ink_mem_copy(out_frames + ((size_t)frames * INK_WAVE_FRAME_BYTES), cur,
                                 INK_WAVE_FRAME_BYTES);
                    ++frames;
                    n_val = 0;
                    ink_mem_set(cur, 0, sizeof(cur));
                }
            }
        } else {
            return INK_ERR_FORMAT;
        }
    }
    if (n_val != 0u) {
        return INK_ERR_FORMAT; /* 最后一帧不完整 */
    }
    *out_count = frames;
    return INK_OK;
}
