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

/* 快速差分表：官方 partial24（24帧）波形的 12 帧平衡压缩。
 * 官方结构：推白 a(old) + 公共推黑 7 + 推白 b(new)，尾对齐；new=15 为推黑 b(old)+推白 9。
 * 净驱动 = a(old)+b(new)-7（new=15: 9-b(old)）。压缩：黑相 7->4，白相与净驱动按 4/7
 * 缩放且保号（非零至少±1），窗口<=12 帧，尾对齐。对角全 0；每个非对角转移均含
 * 推黑+推白两相（平衡驱动，无 DC 累积->无残影）。桶内小灰度差净 0 平衡抖动，同官方。
 * 极性沿用：2=推向白(15)，1=推向黑(0)，0=不驱动。 */
static uint8_t yzc085_wave_fast_bw[12][256];
static int g_fast_wave_built = 0;

static void epd_wave_fast_build(void)
{
    static const uint8_t a[16] = {7,6,6,5,5,5,4,4,4,3,3,3,2,2,1,0};
    static const uint8_t b[16] = {0,1,1,2,2,2,3,3,3,4,4,4,5,5,7,9};
    if (g_fast_wave_built) return;
    for (int old_g = 0; old_g < 16; old_g++)
    for (int new_g = 0; new_g < 16; new_g++)
    {
        int idx = old_g * 16 + new_g;
        if (old_g == new_g) continue;   /* 对角全 0（static 已零初始化） */
        int seq[12]; int win = 0;
        if (new_g == 15)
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
            yzc085_wave_fast_bw[start + f][idx] = (uint8_t)seq[f];
    }
    g_fast_wave_built = 1;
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
static int g_wave_bw_only = 1;  /* 本帧新旧像素都只有纯黑白 */
void epd_wave_set_bw_only(int on) { g_wave_bw_only = on; }

/* 找到本轮第一帧“有驱动”的帧号，之前的帧对用到的过渡全是 0（不驱动），可以整帧跳过。
 * 纯黑白界面只用 0<->15 这几个过渡，官方 32 帧表里它们只在第 7~27 帧（全刷）/第 13~27 帧
 * （局刷）有驱动，第 28~31 帧恒为 0。只送有驱动的帧：驱动强度与官方完全一致（不留残影）。 */
static int wave_first_frame(const uint8_t *tbl, int frames)
{
    for (int f = 0; f < frames; f++)
    {
        const uint8_t *row = tbl + f * 256;
        for (int i = 0; i < 256; i++)
        {
            if (g_wave_bw_only)
            {
                int o = i >> 4, n = i & 15;
                if ((o != 0 && o != 15) || (n != 0 && n != 15)) continue;
            }
            if (row[i]) return f;
        }
    }
    return frames;
}

/* 快速刷新波形来源：
 * 0 = 官方 partial32 表（32 帧，无行末残影，慢）
 * 1 = 自造 12 帧平衡表（快）
 * 用 msh `fastwave 0|1` 切换做对照。默认用 12 帧快速表：底栏“行末印子”的真因是面板
 * 局刷复制带（976–995 行被复制到屏幕最底部），已通过把底栏/工具栏移到 975 行以上规避，
 * 不再需要牺牲速度。 */
int epd_wave_fast_source = 1;

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode)
{
    /* 全刷（GC16 清残影）永远走 32 帧全刷表，不被快速波形覆盖 */
    if (g_use_fast_wave && mode != EPD_DRAW_MODE_FULL && !epd_wave_gl16_once
        && epd_wave_fast_source == 1)
    {
        epd_wave_fast_build();
        p_current_wave_from = &yzc085_wave_fast_bw[0][0];
        epd_wave_first_frame = wave_first_frame(&yzc085_wave_fast_bw[0][0], 12);
        return 12;
    }
    int b = yzc085_pick_bucket(temperature);
    if (EPD_DRAW_MODE_FULL == mode)
        p_current_wave_from = &yzc085_wave_full[b][0][0];
    else
        p_current_wave_from = &yzc085_wave_partial[b][0][0];
    epd_wave_first_frame = wave_first_frame(p_current_wave_from, 32);
    return 32;
}

void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num)
{
    const uint8_t *p_frame_wave = p_current_wave_from + (frame_num * 256);
    for (uint16_t i = 0; i < 256; i++)
        p_epic_lut[i] = p_frame_wave[i] << 3;
}

/* msh: fastwave <0|1> — 0=官方partial32(32帧,无残影) 1=自造12帧(快但有行末残影) */
static int fastwave_cmd(int argc, char **argv)
{
    if (argc >= 2)
        epd_wave_fast_source = (argv[1][0] == '1') ? 1 : 0;
    rt_kprintf("fastwave source=%d (%s)\n", epd_wave_fast_source,
               epd_wave_fast_source ? "12frames-fast" : "official-partial32");
    return 0;
}
MSH_CMD_EXPORT(fastwave_cmd, fastwave 0=official partial 1=fast12);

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
