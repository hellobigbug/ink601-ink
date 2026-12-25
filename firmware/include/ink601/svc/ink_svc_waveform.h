/* ink_svc_waveform.h —— 波形 bin 解析与 LUT 展开（ADR-03 / ADR-14）
 *
 * bin 布局（沿用原厂结构，但由 INK601 自行解析并校验）：
 *
 *   偏移  长度  字段
 *   0     4     magic = 0xE9D7AB1E
 *   4     1     version = 0x11
 *   5     1     zone_count = 14
 *   6     1     tableA drv_str = 2（全刷）
 *   7     1     tableB drv_str = 3（局刷）
 *   8     4     frame_bytes = 64
 *   12    4     frames_full     （tableA 每温区最大帧数）
 *   16    4     frames_partial  （tableB 每温区最大帧数）
 *   20    4     frame_data_off  （帧数据区相对文件头的偏移）
 *   --- 温区表：14 × 16 B ---
 *   0     2     temp_min_c  (i16)
 *   2     2     temp_max_c  (i16)   半开区间 [min, max)
 *   4     2     off_full    （帧数据区内偏移，单位：帧）
 *   6     2     off_partial
 *   8     1     cnt_full
 *   9     1     cnt_partial
 *   10    1     drv_full
 *   11    1     drv_partial
 *   12    4     crc32（该温区帧数据）
 *   --- 帧数据区 ---
 *   每帧 64 B = 256 项 × 2 bit = 16(旧灰) × 16(新灰) 转移表
 *
 * 4:1 打包换算（bin ↔ CSV）：
 *   展开：lut[4i+0] = ((b >> 6) & 3) * 8
 *         lut[4i+1] = ((b >> 4) & 3) * 8
 *         lut[4i+2] = ((b >> 2) & 3) * 8
 *         lut[4i+3] = ( b       & 3) * 8
 *   打包：bin_byte(f,i) = csv[f][4i]<<6 | csv[f][4i+1]<<4 | csv[f][4i+2]<<2 | csv[f][4i+3]
 *   即 LUT 取值是 2bit 码 × 8 = 0 / 8 / 16 / 24 四档。原厂实测只用到 0..2
 *   （即 0/8/16），但 24 是格式允许的合法值，自定义波形可以用，解析层不能丢。
 */
#ifndef INK601_SVC_INK_SVC_WAVEFORM_H
#define INK601_SVC_INK_SVC_WAVEFORM_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t zone_count;
    uint8_t drv_full;
    uint8_t drv_partial;
    uint32_t frame_bytes;
    uint32_t frames_full;
    uint32_t frames_partial;
    uint32_t frame_data_off;
} ink_wave_header_t;

typedef struct {
    int16_t temp_min_c;
    int16_t temp_max_c;
    uint16_t off_full;
    uint16_t off_partial;
    uint8_t cnt_full;
    uint8_t cnt_partial;
    uint8_t drv_full;
    uint8_t drv_partial;
    uint32_t crc;
} ink_wave_zone_t;

typedef struct {
    ink_wave_header_t hdr;
    ink_wave_zone_t zones[INK_WAVE_ZONE_COUNT];
    const uint8_t *frames; /* 指向帧数据区（blob 内） */
    size_t frames_len;
    const uint8_t *blob;
    size_t blob_len;
} ink_wave_t;

/* 14 温区边界（半开区间），供解析器与测试共用同一份真源。 */
extern const int16_t g_ink_wave_zone_min[INK_WAVE_ZONE_COUNT];
extern const int16_t g_ink_wave_zone_max[INK_WAVE_ZONE_COUNT];

/* 解析整份 bin。错误码区分：
 *   INK_ERR_FORMAT  魔数不对 / 长度不足 / 结构自相矛盾
 *   INK_ERR_VERSION 版本不是 0x11
 *   INK_ERR_RANGE   温区数不是 14、帧大小不是 64、帧数据区越界
 *   INK_ERR_CRC     温区帧数据 CRC 不匹配（仅 ink_wave_verify_crc） */
ink_err_t ink_wave_parse(const void *blob, size_t len, ink_wave_t *out);

/* 逐温区校验帧数据 CRC。解析阶段不强制（容忍个别温区损坏），
 * 刷新前校验是为了避免用错波形把面板刷花。 */
ink_err_t ink_wave_verify_crc(const ink_wave_t *w, uint8_t zone_idx);

/* 温区选择：temp_c 落在哪个 [min,max) 就返回哪个下标。
 * 低于第一区或高于最后一区返回 INK_ERR_TEMP —— 不做「兜底档」，
 * 原厂那种「精确匹配 12/24/45，其余走兜底档」的做法正是残影与偏色的来源。 */
ink_err_t ink_wave_zone_index(const ink_wave_t *w, int16_t temp_c, uint8_t *out_idx);

/* 取某温区的帧序列。full=true 走 tableA（drv_str==2），否则 tableB（drv_str==3）。 */
ink_err_t ink_wave_get_frames(const ink_wave_t *w, int16_t temp_c, bool full,
                              const uint8_t **out_frames, uint8_t *out_count);

/* 64 B → 256 项 LUT（取值 0/8/16）。 */
void ink_wave_lut_unpack(const uint8_t frame[INK_WAVE_FRAME_BYTES],
                         uint16_t lut[INK_WAVE_LUT_ENTRIES]);

/* 256 项 LUT → 64 B。lut 里出现 0/8/16 之外的值会被量化到最近的 2bit 码。 */
void ink_wave_lut_pack(const uint16_t lut[INK_WAVE_LUT_ENTRIES],
                       uint8_t frame[INK_WAVE_FRAME_BYTES]);

/* 单点查表：old_gray/new_gray 取 0..15，返回 0/8/16；越界返回 0xFFFF。 */
uint16_t ink_wave_lut_lookup(const uint16_t lut[INK_WAVE_LUT_ENTRIES], uint8_t old_gray,
                             uint8_t new_gray);

/* bin → CSV：每个帧一行，256 个 0..3 的 2bit 码，逗号分隔。
 * out 用尽返回 INK_ERR_NOMEM。 */
ink_err_t ink_wave_bin_to_csv(const uint8_t *frames, uint8_t frame_count, char *out,
                              size_t out_cap, size_t *out_len);

/* CSV → bin：与上面互逆。行数超过 max_frames 返回 INK_ERR_OVERFLOW，
 * 出现 0..3 之外的码返回 INK_ERR_RANGE。 */
ink_err_t ink_wave_csv_to_bin(const char *csv, size_t csv_len, uint8_t *out_frames,
                              uint8_t max_frames, uint8_t *out_count);

#endif /* INK601_SVC_INK_SVC_WAVEFORM_H */
