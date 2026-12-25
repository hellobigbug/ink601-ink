/* test_svc.c —— CRC / 波形 / 残影预算 / UTF-8 的单元测试
 *
 * 覆盖 ADR-15（自定 CRC32）、ADR-03/14（波形 bin 与 LUT）、ADR-04（分区残影预算）、
 * ADR-05 的第一段（UTF-8 解码与归一化）。禁则与分页在 test_layout.c。
 */
#include "test_framework.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_refresh.h"
#include "ink601/svc/ink_svc_text.h"
#include "ink601/svc/ink_svc_waveform.h"

/* ---- CRC32 ---- */

void ink_test_run_crc(void)
{
    static const char k_vec[] = "123456789";

    INK_TEST_BEGIN("crc32: 已知向量（MPEG-2 参数，非 zlib）");
    /* CRC-32/MPEG-2 的标准校验值；zlib 对同一输入给的是 0xCBF43926。 */
    INK_CHECK_EQ(ink_crc32(k_vec, 9u), (int64_t)0x0376E6E7u);
    INK_CHECK(ink_crc32(k_vec, 9u) != (int64_t)0xCBF43926u);
    INK_CHECK_EQ(ink_crc32(k_vec, 0u), (int64_t)INK_CRC32_INIT);
    INK_TEST_END();

    INK_TEST_BEGIN("crc32: bitwise / fast / 分块续算一致");
    INK_CHECK_EQ(ink_crc32_bitwise(k_vec, 9u), ink_crc32(k_vec, 9u));
    INK_CHECK_EQ(ink_crc32_fast(k_vec, 9u), ink_crc32(k_vec, 9u));
    {
        uint32_t c = ink_crc32_update(INK_CRC32_INIT, k_vec, 4u);
        c = ink_crc32_update(c, k_vec + 4, 5u);
        INK_CHECK_EQ(c, ink_crc32(k_vec, 9u));
    }
    /* 硬件 CRC 入口（主机是软件实现）必须给出同一个值，否则目标上会校验失败。 */
    INK_CHECK_EQ(ink_hal_crc32(k_vec, 9u, INK_CRC32_INIT), ink_crc32(k_vec, 9u));
    INK_TEST_END();
}

/* ---- 波形 ---- */

#define WAVE_BLOB_BYTES                                                                \
    (INK_WAVE_HEADER_BYTES + (INK_WAVE_ZONE_COUNT * INK_WAVE_ZONE_ENTRY_BYTES) +        \
     (INK_WAVE_ZONE_COUNT * 2u * INK_WAVE_FRAME_BYTES))

static uint8_t s_wave_ok[WAVE_BLOB_BYTES];
static uint8_t s_wave_bad[WAVE_BLOB_BYTES];

static void wput16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wput32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wave_build(uint8_t *blob)
{
    uint8_t *ztab = blob + INK_WAVE_HEADER_BYTES;
    uint8_t *data = ztab + (INK_WAVE_ZONE_COUNT * INK_WAVE_ZONE_ENTRY_BYTES);
    uint32_t i;
    uint32_t j;

    wput32(blob + 0u, INK_WAVE_MAGIC);
    blob[4] = INK_WAVE_VERSION;
    blob[5] = INK_WAVE_ZONE_COUNT;
    blob[6] = INK_WAVE_DRV_FULL;
    blob[7] = INK_WAVE_DRV_PARTIAL;
    wput32(blob + 8u, INK_WAVE_FRAME_BYTES);
    wput32(blob + 12u, 1u);
    wput32(blob + 16u, 1u);
    wput32(blob + 20u, (uint32_t)(data - blob));
    for (i = 0; i < INK_WAVE_ZONE_COUNT; ++i) {
        uint8_t *e = ztab + (i * INK_WAVE_ZONE_ENTRY_BYTES);
        uint8_t *full = data + ((i * 2u) * INK_WAVE_FRAME_BYTES);
        uint8_t *part = data + (((i * 2u) + 1u) * INK_WAVE_FRAME_BYTES);
        for (j = 0; j < INK_WAVE_FRAME_BYTES; ++j) {
            full[j] = (uint8_t)((i * 37u) + j);
            part[j] = (uint8_t)((i * 11u) ^ j);
        }
        wput16(e + 0u, (uint16_t)g_ink_wave_zone_min[i]);
        wput16(e + 2u, (uint16_t)g_ink_wave_zone_max[i]);
        wput16(e + 4u, (uint16_t)(i * 2u));
        wput16(e + 6u, (uint16_t)((i * 2u) + 1u));
        e[8] = 1u;
        e[9] = 1u;
        e[10] = INK_WAVE_DRV_FULL;
        e[11] = INK_WAVE_DRV_PARTIAL;
        wput32(e + 12u, ink_crc32(full, INK_WAVE_FRAME_BYTES));
    }
}

void ink_test_run_waveform(void)
{
    static ink_wave_t w;
    static uint16_t lut[INK_WAVE_LUT_ENTRIES];
    static char csv[1024];
    uint8_t frame[INK_WAVE_FRAME_BYTES];
    uint8_t back[INK_WAVE_FRAME_BYTES * 2u];
    uint8_t back_cnt = 0u;
    const uint8_t *frames = NULL;
    uint8_t cnt = 0u;
    uint8_t idx = 0xFFu;
    size_t csv_len = 0u;
    uint32_t i;

    wave_build(s_wave_ok);
    ink_mem_copy(s_wave_bad, s_wave_ok, sizeof(s_wave_ok));

    INK_TEST_BEGIN("waveform: 合法 bin 解析 + 逐温区 CRC");
    INK_CHECK_EQ(ink_wave_parse(s_wave_ok, sizeof(s_wave_ok), &w), INK_OK);
    INK_CHECK_EQ(w.hdr.magic, (int64_t)INK_WAVE_MAGIC);
    INK_CHECK_EQ(w.hdr.version, INK_WAVE_VERSION);
    INK_CHECK_EQ(w.hdr.zone_count, INK_WAVE_ZONE_COUNT);
    INK_CHECK_EQ(w.hdr.frame_bytes, INK_WAVE_FRAME_BYTES);
    for (i = 0; i < INK_WAVE_ZONE_COUNT; ++i) {
        INK_CHECK_EQ(ink_wave_verify_crc(&w, (uint8_t)i), INK_OK);
    }
    INK_CHECK_EQ(ink_wave_verify_crc(&w, INK_WAVE_ZONE_COUNT), INK_ERR_ARG);
    INK_TEST_END();

    INK_TEST_BEGIN("waveform: 魔数错 → FORMAT / 版本错 → VERSION");
    s_wave_bad[0] ^= 0xFFu;
    INK_CHECK_EQ(ink_wave_parse(s_wave_bad, sizeof(s_wave_bad), &w), INK_ERR_FORMAT);
    ink_mem_copy(s_wave_bad, s_wave_ok, sizeof(s_wave_ok));
    s_wave_bad[4] = 0x12u;
    INK_CHECK_EQ(ink_wave_parse(s_wave_bad, sizeof(s_wave_bad), &w), INK_ERR_VERSION);
    ink_mem_copy(s_wave_bad, s_wave_ok, sizeof(s_wave_ok));
    INK_CHECK_EQ(ink_wave_parse(s_wave_ok, 10u, &w), INK_ERR_FORMAT);
    INK_TEST_END();

    INK_TEST_BEGIN("waveform: 温区边界（半开区间 [min,max)）");
    INK_CHECK_EQ(ink_wave_parse(s_wave_ok, sizeof(s_wave_ok), &w), INK_OK);
    INK_CHECK_EQ(ink_wave_zone_index(&w, 0, &idx), INK_OK);
    INK_CHECK_EQ(idx, 0);
    INK_CHECK_EQ(ink_wave_zone_index(&w, 3, &idx), INK_OK);
    INK_CHECK_EQ(idx, 1); /* t=3 落 [3,6) */
    INK_CHECK_EQ(ink_wave_zone_index(&w, 59, &idx), INK_OK);
    INK_CHECK_EQ(idx, 13); /* 最后一区 [43,60) */
    INK_CHECK_EQ(ink_wave_zone_index(&w, -1, &idx), INK_ERR_TEMP);
    INK_CHECK_EQ(ink_wave_zone_index(&w, 60, &idx), INK_ERR_TEMP); /* 上界开区间 */
    INK_CHECK_EQ(ink_wave_zone_index(&w, 61, &idx), INK_ERR_TEMP);
    INK_CHECK_EQ(ink_wave_get_frames(&w, 25, true, &frames, &cnt), INK_OK);
    INK_CHECK_EQ(cnt, 1);
    /* 严格接口报错，但刷新路径必须容错：越界钳到首/末区，不能拒绝刷屏。 */
    INK_CHECK_EQ(ink_wave_get_frames(&w, 61, true, &frames, &cnt), INK_OK);
    INK_CHECK_EQ(ink_wave_get_frames(&w, -1, true, &frames, &cnt), INK_OK);
    INK_TEST_END();

    INK_TEST_BEGIN("waveform: LUT 值域 {0,8,16,24} 与 pack/unpack 往返");
    INK_CHECK_EQ(ink_wave_get_frames(&w, 25, true, &frames, &cnt), INK_OK);
    ink_wave_lut_unpack(frames, lut);
    {
        bool ok = true;
        for (i = 0; i < INK_WAVE_LUT_ENTRIES; ++i) {
            if ((lut[i] != 0u) && (lut[i] != 8u) && (lut[i] != 16u) && (lut[i] != 24u)) {
                ok = false;
            }
        }
        INK_CHECK(ok);
    }
    INK_CHECK_EQ(ink_wave_lut_lookup(lut, 0u, 0u), lut[0]);
    INK_CHECK_EQ(ink_wave_lut_lookup(lut, 15u, 15u), lut[255]);
    INK_CHECK_EQ(ink_wave_lut_lookup(lut, 16u, 0u), 0xFFFF);
    INK_CHECK_EQ(ink_wave_lut_lookup(lut, 0u, 16u), 0xFFFF);
    ink_wave_lut_pack(lut, frame);
    INK_CHECK_EQ(ink_mem_cmp(frame, frames, INK_WAVE_FRAME_BYTES), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("waveform: bin <-> CSV 往返");
    INK_CHECK_EQ(ink_wave_bin_to_csv(frames, 1u, csv, sizeof(csv), &csv_len), INK_OK);
    INK_CHECK(csv_len > 0u);
    INK_CHECK_EQ(ink_wave_csv_to_bin(csv, csv_len, back, 2u, &back_cnt), INK_OK);
    INK_CHECK_EQ(back_cnt, 1);
    INK_CHECK_EQ(ink_mem_cmp(back, frames, INK_WAVE_FRAME_BYTES), 0);
    INK_CHECK_EQ(ink_wave_csv_to_bin(csv, csv_len, back, 0u, &back_cnt), INK_ERR_OVERFLOW);
    INK_CHECK_EQ(ink_wave_bin_to_csv(frames, 1u, csv, 16u, &csv_len), INK_ERR_NOMEM);
    INK_TEST_END();
}

/* ---- 残影预算 ---- */

void ink_test_run_ghost(void)
{
    static ink_ghost_t g; /* 12 KB，静态避免爆测试栈 */
    ink_rect_t rect = ink_rect_make(0, 0, 64, 64);
    ink_refresh_req_t req;
    uint32_t i;

    req.hints = 0u;
    req.temp_c = 25;
    req.g_full = INK_GHOST_G_FULL;
    req.g_mean = INK_GHOST_G_MEAN;
    req.n_full = INK_GHOST_N_FULL;

    INK_TEST_BEGIN("ghost: 均匀累积到 G_FULL=96 触发区域全刷");
    ink_ghost_init(&g);
    INK_CHECK_EQ(ink_ghost_decide(&g, &rect, &req), INK_REFRESH_PARTIAL);
    for (i = 0; i < 4u; ++i) {
        ink_ghost_accumulate_uniform(&g, &rect, 24u, ink_ghost_k_temp_x10(25));
    }
    INK_CHECK_EQ(ink_ghost_dirty_max(&g, &rect), 96);
    INK_CHECK_EQ(ink_ghost_decide(&g, &rect, &req), INK_REFRESH_REGION_FULL);
    INK_TEST_END();

    INK_TEST_BEGIN("ghost: note_full 归零 + N_FULL=64 触发整屏全刷");
    ink_ghost_note_full(&g);
    INK_CHECK_EQ(ink_ghost_dirty_max(&g, &rect), 0);
    INK_CHECK_EQ(g.pages_since_full, 0);
    for (i = 0; i < INK_GHOST_N_FULL; ++i) {
        ink_ghost_note_page(&g);
    }
    INK_CHECK_EQ(g.pages_since_full, INK_GHOST_N_FULL);
    INK_CHECK_EQ(ink_ghost_decide(&g, &rect, &req), INK_REFRESH_FULL);
    ink_ghost_note_full(&g);
    INK_CHECK_EQ(ink_ghost_decide(&g, &rect, &req), INK_REFRESH_PARTIAL);
    INK_TEST_END();

    INK_TEST_BEGIN("ghost: 强制全刷提示 + 低温 k_temp ×1.5 + mean 阈值");
    req.hints = INK_HINT_LANGUAGE;
    INK_CHECK_EQ(ink_ghost_decide(&g, &rect, &req), INK_REFRESH_FULL);
    req.hints = 0u;
    INK_CHECK_EQ(ink_ghost_k_temp_x10(25), 10);
    INK_CHECK_EQ(ink_ghost_k_temp_x10(5), 10);
    INK_CHECK_EQ(ink_ghost_k_temp_x10(4), 15);
    INK_CHECK_EQ(ink_ghost_k_temp_x10(-10), 15);
    INK_CHECK_EQ(ink_ghost_delta(100u, 10u), 100);
    INK_CHECK_EQ(ink_ghost_delta(100u, 15u), 150);
    INK_CHECK_EQ(ink_ghost_delta(255u, 15u), 255); /* 饱和 */
    /* 3 × 20 = 60：max(60) < 96，但 mean(60) >= 48 → 仍然是区域全刷。 */
    ink_ghost_init(&g);
    for (i = 0; i < 3u; ++i) {
        ink_ghost_accumulate_uniform(&g, &rect, 20u, 10u);
    }
    INK_CHECK_EQ(ink_ghost_dirty_max(&g, &rect), 60);
    INK_CHECK_EQ(ink_ghost_dirty_mean(&g, &rect), 60);
    INK_CHECK_EQ(ink_ghost_apply(&g, &rect, &req), INK_REFRESH_REGION_FULL);
    INK_CHECK_EQ(ink_ghost_dirty_max(&g, &rect), 0); /* 区域全刷后清零 */
    INK_TEST_END();
}

/* ---- UTF-8 ---- */

void ink_test_run_utf8(void)
{
    static const uint8_t s_han[] = {0xE4u, 0xB8u, 0xADu};
    static const uint8_t s_emoji[] = {0xF0u, 0x9Fu, 0x98u, 0x80u};
    static const uint8_t s_overlong[] = {0xC0u, 0x80u};
    static const uint8_t s_surrogate[] = {0xEDu, 0xA0u, 0x80u};
    static const uint8_t s_lone[] = {0x80u};
    static const uint8_t s_trunc[] = {0xE4u};
    static const uint8_t s_bom[] = {0xEFu, 0xBBu, 0xBFu, 'A'};
    static const uint8_t s_crlf[] = {'a', 0x0Du, 0x0Au, 'b', 0x0Du, 'c', 0x0Au};
    uint8_t dst[16];
    uint32_t cp = 0u;
    size_t off = 0u;
    char enc[8];

    INK_TEST_BEGIN("utf8: 合法序列 / 4 字节码点 / 编码往返");
    off = 0u;
    INK_CHECK_EQ(ink_utf8_decode(s_han, sizeof(s_han), &off, &cp), INK_OK);
    INK_CHECK_EQ(cp, 0x4E2D);
    INK_CHECK_EQ(off, 3);
    off = 0u;
    INK_CHECK_EQ(ink_utf8_decode(s_emoji, sizeof(s_emoji), &off, &cp), INK_OK);
    INK_CHECK_EQ(cp, 0x1F600);
    INK_CHECK_EQ(off, 4);
    INK_CHECK_EQ(ink_utf8_encode(0x1F600u, enc, sizeof(enc)), 4);
    INK_CHECK_EQ(ink_mem_cmp(enc, s_emoji, 4u), 0);
    INK_CHECK_EQ(ink_utf8_validate(s_han, sizeof(s_han)), sizeof(s_han));
    INK_CHECK_EQ(ink_utf8_decode(s_han, sizeof(s_han), &off, &cp), INK_ERR_EOF);
    INK_TEST_END();

    INK_TEST_BEGIN("utf8: 非法序列与越界");
    off = 0u;
    INK_CHECK_EQ(ink_utf8_decode(s_overlong, sizeof(s_overlong), &off, &cp), INK_ERR_FORMAT);
    INK_CHECK_EQ(off, 1); /* 必须推进，否则调用方死循环 */
    off = 0u;
    INK_CHECK_EQ(ink_utf8_decode(s_surrogate, sizeof(s_surrogate), &off, &cp), INK_ERR_FORMAT);
    off = 0u;
    INK_CHECK_EQ(ink_utf8_decode(s_lone, sizeof(s_lone), &off, &cp), INK_ERR_FORMAT);
    off = 0u;
    INK_CHECK_EQ(ink_utf8_decode(s_trunc, sizeof(s_trunc), &off, &cp), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_utf8_validate(s_overlong, sizeof(s_overlong)), 0);
    INK_CHECK_EQ(ink_utf8_encode(0x110000u, enc, sizeof(enc)), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("utf8: BOM 剥离与 CRLF 归一");
    INK_CHECK_EQ(ink_text_strip_bom(s_bom, sizeof(s_bom)), 3);
    INK_CHECK_EQ(ink_text_strip_bom(s_han, sizeof(s_han)), 0);
    INK_CHECK_EQ(ink_text_normalize_crlf(s_crlf, sizeof(s_crlf), dst, sizeof(dst)), 6);
    INK_CHECK_EQ(ink_mem_cmp(dst, "a\nb\nc\n", 6u), 0);
    INK_CHECK_EQ(ink_text_normalize_crlf(s_crlf, sizeof(s_crlf), dst, 3u), 0);
    INK_TEST_END();
}

