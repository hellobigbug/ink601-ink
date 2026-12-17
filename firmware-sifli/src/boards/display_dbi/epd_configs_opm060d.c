#include <rtthread.h>
#include "epd_configs.h"
#include "mem_section.h"
#include "string.h"
#if defined(LCD_USING_OPM060D)

#ifndef EPD_WAVEFORM_USE_BIN
/* 官方同款 YZC085 波形：14 个温度档。
 * mode0 = GC16（32 帧，整屏清屏，会闪）；mode1 = GL16（32 帧，灰阶差分，
 * 未变化像素的对角项全为 0，不闪）。另保留 EPD_Reader 的 12 帧黑白表作“极速”。 */

static const int yzc085_temp_min[14] = {0,3,6,9,12,15,18,21,24,27,30,33,38,43};
static const int yzc085_temp_max[14] = {3,6,9,12,15,18,21,24,27,30,33,38,43,60};

/* 32 帧波形表来自官方 v2.4.1 CSV（WAVEFORM_FILE_LOAD_MODE=2）：
 *   full    <- /epdui/epdui_config/waveform/epd_waveform.csv
 *   partial <- /epdui/epdui_config/waveform/epd_waveform_partial32.csv
 * 由 tools/gen_wave_tables.py 自动生成，14 个温区内容一致。 */
#include "epd_wave_tables_32.h"

/* 快速差分表：12 帧窗口、尾对齐；极性 2=推向白(15)，1=推向黑(0)，0=不驱动。对角全 0。
 * 驱动层只把「纯黑白 → 纯黑白」的帧交给快速表（见 epd_display.c 的 fast_ok），
 * 所以这里真正被用到的是两条纯黑白过渡。
 *
 * bw10（默认）：纯黑白过渡直接取官方 partial32 表自身的脉冲标定——
 *   15→0：连续 10 个推黑脉冲，与官方表 15→0（Bx10@18..27）完全一致，黑位不打折；
 *   0→15：连续 10 个推白脉冲。官方表是 15 个（Wx15@13..27），但按它自己的步进标定
 *         （0→14 为 10W+10B+7W，即从黑出发 7 个推白脉冲已到灰 14），10 个脉冲落在
 *         灰 14 上下，与 15 的差别肉眼不可辨；每 10 次刷新一次的隐形全刷会把它补满。
 *   两条都占第 2..11 帧，纯黑白帧经首尾裁剪后固定 10 帧（官方 GL16 文本翻页 27 帧）。
 *
 * 旧压缩表（fastwave 1）：官方 partial24 结构的 4/7 压缩——推白 a(old) + 推黑 4 + 推白 b(new)，
 * 净驱动按 4/7 缩放且保号。15→0 只剩 4 个净推黑脉冲（官方 10 个），按官方表的脉冲标定
 * 属于欠驱动，黑位会明显发灰；保留仅供真机对照。
 * 灰阶条目两张表都沿用旧压缩表的算法，只是兜底：含灰阶的帧不会走快速表。 */
static uint8_t yzc085_wave_fast_bw[12][256];
static uint8_t yzc085_wave_fast_bw10[12][256];
static int g_fast_wave_built = 0;   /* bit0：旧压缩表已建；bit1：bw10 表已建 */

static void epd_wave_fast_build_one(uint8_t tbl[12][256], int bw10)
{
    static const uint8_t a[16] = {7,6,6,5,5,5,4,4,4,3,3,3,2,2,1,0};
    static const uint8_t b[16] = {0,1,1,2,2,2,3,3,3,4,4,4,5,5,7,9};
    for (int old_g = 0; old_g < 16; old_g++)
    for (int new_g = 0; new_g < 16; new_g++)
    {
        int idx = old_g * 16 + new_g;
        if (old_g == new_g) continue;   /* 对角全 0（static 已零初始化） */
        int seq[12]; int win = 0;
        const int pure_bw = (old_g == 0 || old_g == 15) && (new_g == 0 || new_g == 15);
        if (bw10 && pure_bw)
        {
            for (int i = 0; i < 10; i++) seq[win++] = (new_g == 15) ? 2 : 1;
        }
        else if (new_g == 15)
        {
            int n  = 9 - b[old_g];
            int np = (n * 8 + 7) / 14;          /* round(n*4/7)，n>=2 故 >=1 */
            int k  = (b[old_g] * 8 + 7) / 14;   /* round(b*4/7) */
            if (k < 1) k = 1;                   /* 保证推黑平衡脉冲 */
            for (int i = 0; i < k; i++)      seq[win++] = 1;
            for (int i = 0; i < np + k; i++) seq[win++] = 2;
        }
        else
        {
            int n  = a[old_g] + b[new_g] - 7;
            int an = n < 0 ? -n : n;
            int np = (n == 0) ? 0 : (an * 8 + 7) / 14;
            if (np < 1 && n != 0) np = 1;
            if (np > 4) np = 4;
            if (n < 0) np = -np;
            int ap = (a[old_g] * 8 + 7) / 14;   /* round(a*4/7) */
            int bp = np + 4 - ap;               /* 反解尾白，保证净驱动=np */
            int k  = 4;
            if (bp < 0) { ap += bp; bp = 0; }
            if (ap == 0 && bp == 0) { ap = 1; k = 5; }  /* 15->0：补推白平衡 */
            for (int i = 0; i < ap; i++) seq[win++] = 2;
            for (int i = 0; i < k;  i++) seq[win++] = 1;
            for (int i = 0; i < bp; i++) seq[win++] = 2;
        }
        int start = 12 - win;   /* 尾对齐，与官方时序一致 */
        for (int f = 0; f < win; f++)
            tbl[start + f][idx] = (uint8_t)seq[f];
    }
}

static const uint8_t *epd_wave_fast_build(int which)   /* 1 = 旧压缩表；2 = bw10 */
{
    if (which == 2)
    {
        if (!(g_fast_wave_built & 2))
        {
            epd_wave_fast_build_one(yzc085_wave_fast_bw10, 1);
            g_fast_wave_built |= 2;
        }
        return &yzc085_wave_fast_bw10[0][0];
    }
    if (!(g_fast_wave_built & 1))
    {
        epd_wave_fast_build_one(yzc085_wave_fast_bw, 0);
        g_fast_wave_built |= 1;
    }
    return &yzc085_wave_fast_bw[0][0];
}

static const uint8_t *p_current_wave_from = NULL;
static int g_use_fast_wave;

void epd_wave_set_fast(int on) { g_use_fast_wave = on; }

void epd_wave_table(void)
{
}

static int yzc085_pick_bucket(int temperature)
{
    for (int i = 0; i < 14; i++)
        if (temperature >= yzc085_temp_min[i] && temperature < yzc085_temp_max[i])
            return i;
    return 8;   /* 默认 24-27℃ */
}

int epd_wave_gl16_once;   /* 一次性 GL16 请求（tab 切换清灰阶残影） */
int epd_wave_first_frame = 0;   /* 本轮波形从第几帧开始送 */
int epd_wave_last_frame = 0;    /* 本轮波形送到第几帧为止（不含）= 最后一个有驱动的帧 + 1 */

/* 本轮画面里实际出现的「旧灰度→新灰度」过渡：256 bit，bit(o*16+n)。
 * 面板只执行这些过渡，帧范围必须按它们裁剪：
 *   - 某帧对所有出现的过渡都是 0（不驱动）时整帧跳过，电气上与整帧推送完全等价；
 *   - 只看“纯黑白过渡”是不够的：新帧纯黑白而旧帧残留灰阶时（翻页后的文字边缘），
 *     这些像素需要更早的驱动帧，按纯黑白裁剪会少驱动并留下残影。
 * 默认全 1（不裁剪），刷新前由 epd_display 填入本帧真实出现的过渡。 */
static uint32_t g_wave_trans[8] = {
    0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
    0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
};
static int g_wave_trim = 1;   /* 0 = 关闭帧裁剪，整表 32 帧照送（真机对照用） */

void epd_wave_set_transitions(const uint32_t *mask)
{
    if (g_wave_trim)
        memcpy(g_wave_trans, mask, sizeof(g_wave_trans));
    else
        memset(g_wave_trans, 0xFF, sizeof(g_wave_trans));
}

/* 按本轮出现的过渡找出帧范围 [first, last)：范围外的帧对它们全是 0，整帧跳过。 */
static void wave_frame_range(const uint8_t *tbl, int frames)
{
    int first = frames, last = 0;
    for (int f = 0; f < frames; f++)
    {
        const uint8_t *row = tbl + f * 256;
        int driven = 0;
        for (int w = 0; w < 8 && !driven; w++)
        {
            uint32_t present = g_wave_trans[w];
            while (present)
            {
                int bit = __builtin_ctz(present);
                present &= present - 1;
                if (row[w * 32 + bit]) { driven = 1; break; }
            }
        }
        if (driven)
        {
            if (first > f) first = f;
            last = f;
        }
    }
    epd_wave_first_frame = first;
    epd_wave_last_frame = (last + 1 > first) ? last + 1 : first;   /* 无驱动：空区间 */
}

/* 快速刷新波形来源：
 * 0 = 官方 partial32 表（32 帧）
 * 1 = 旧 12 帧 4/7 压缩表（黑位欠驱动，仅真机对照用）
 * 2 = bw10：纯黑白过渡按官方脉冲标定给足驱动，纯黑白帧固定 10 帧（默认）
 * 用 msh `fastwave 0|1|2` 切换做对照。 */
int epd_wave_fast_source = 2;

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode)
{
    /* 全刷（GC16 清残影）永远走 32 帧全刷表，不被快速波形覆盖 */
    if (g_use_fast_wave && mode != EPD_DRAW_MODE_FULL && !epd_wave_gl16_once
        && epd_wave_fast_source != 0)
    {
        p_current_wave_from = epd_wave_fast_build(epd_wave_fast_source);
        if (g_wave_trim) wave_frame_range(p_current_wave_from, 12);
        else { epd_wave_first_frame = 0; epd_wave_last_frame = 12; }
        return 12;
    }
    int b = yzc085_pick_bucket(temperature);
    if (EPD_DRAW_MODE_FULL == mode)
        p_current_wave_from = &yzc085_wave_full[b][0][0];
    else
        p_current_wave_from = &yzc085_wave_partial[b][0][0];
    if (g_wave_trim) wave_frame_range(p_current_wave_from, 32);
    else { epd_wave_first_frame = 0; epd_wave_last_frame = 32; }
    return 32;
}

void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num)
{
    const uint8_t *p_frame_wave = p_current_wave_from + (frame_num * 256);
    for (uint16_t i = 0; i < 256; i++)
        p_epic_lut[i] = p_frame_wave[i] << 3;
}

/* msh: fastwave <0|1|2> — 0=官方partial32(32帧) 1=旧12帧压缩表 2=bw10纯黑白10帧(默认) */
static int fastwave_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        int v = argv[1][0] - '0';
        if (v >= 0 && v <= 2) epd_wave_fast_source = v;
    }
    rt_kprintf("fastwave source=%d (%s)\n", epd_wave_fast_source,
               epd_wave_fast_source == 2 ? "bw10" :
               (epd_wave_fast_source == 1 ? "legacy-12f-compressed" : "official-partial32"));
    return 0;
}
MSH_CMD_EXPORT(fastwave_cmd, fastwave 0=official partial 1=legacy fast12 2=bw10);

/* msh: wavetrim <0|1> — 0=整表照送（32帧） 1=按本帧出现的过渡裁掉首尾零驱动帧 */
static int wavetrim_cmd(int argc, char **argv)
{
    if (argc >= 2)
        g_wave_trim = (argv[1][0] == '1') ? 1 : 0;
    rt_kprintf("wavetrim = %d (%s)\n", g_wave_trim,
               g_wave_trim ? "trim leading/trailing idle frames" : "send all frames");
    return 0;
}
MSH_CMD_EXPORT(wavetrim_cmd, wavetrim 0=all frames 1=trim idle frames);

#else /* EPD_WAVEFORM_USE_BIN */

#include "mem_map.h"
#include "epd_waveform_bin_reader.h"
#include "drv_flash.h"
#ifndef CUSTOM_EPD_WAVE_TABLE_START_ADDR
#error "CUSTOM_EPD_WAVE_TABLE_START_ADDR is not defined!!!"
#endif
void epd_wave_table(void)
{
    static uint8_t initialized = 0;

    if(0 == initialized)
    {
        int ret = waveform_bin_reader_init(CUSTOM_EPD_WAVE_TABLE_SIZE);

        if(ret != 0)
        {
            rt_kprintf("Failed to initialize custom EPD wave table reader! err=%d\n", ret);
        }
        else
        {
            initialized = 1;
        }
    }
}

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode)
{
    uint32_t frames;

    //Convert EpdDrawMode to WAVE_TABLE_MODE_T
    WAVE_TABLE_MODE_T wave_table_mode;
    switch(mode) {
        case EPD_DRAW_MODE_FULL:
            wave_table_mode = WAVE_MODE_FULL;
            break;
        case EPD_DRAW_MODE_PARTIAL:
            wave_table_mode = WAVE_MODE_PARTIAL;
            break;
        default:
            rt_kprintf("Unknown EPD draw mode: %d, use WAVE_MODE_FULL mode\n", mode);
            wave_table_mode = WAVE_MODE_FULL;
            break;
    }

    frames = waveform_bin_reader_get_frames(temperature, wave_table_mode);
    return frames;
}

void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num)
{
    waveform_bin_reader_fill_lut(p_epic_lut, frame_num);
}

int waveform_bin_reader_read_data(uint32_t offset, uint8_t *buf, uint32_t size)
{
    int read_size = 0;
    #ifdef BSP_USING_SPI_NAND
        read_size = rt_nand_read(CUSTOM_EPD_WAVE_TABLE_START_ADDR + offset,buf,size);
    #else
        read_size = rt_flash_read(CUSTOM_EPD_WAVE_TABLE_START_ADDR + offset,buf,size);
    #endif

    if (read_size != size) {
        rt_kprintf("Failed to read data at offset 0x%08X, expected %d bytes, got %zu bytes\n", offset, size, read_size);
        return -1;
    }

    return read_size;
}
void *waveform_bin_reader_malloc(size_t size)
{
    return rt_malloc(size);
}

void waveform_bin_reader_free(void *ptr)
{
    rt_free(ptr);
}

#endif /*EPD_WAVEFORM_USE_BIN*/

uint16_t epd_get_vcom_voltage(void)
{
#if defined(LCD_USING_EPD_R7D005)
    return 2100;
#else
    return 1050;
#endif
}


const EPD_TimingConfig *epd_get_timing_config(void)
{
    static const EPD_TimingConfig timing_config = {
        .sclk_freq = 24,
#ifdef LCD_USING_EPD_R7D005
        .SDMODE = 1,
#else
        .SDMODE = 0,
#endif
        .LSL = 0,
        .LBL = 0,
        .LDL = LCD_HOR_RES_MAX/4,
        .LEL = 1,

        .fclk_freq = 83,
        .FSL = 1,
        .FBL = 3,
        .FDL = LCD_VER_RES_MAX,
        .FEL = 5,
    };

    return &timing_config;
}

#endif /*LCD_USING_OPM060D*/
