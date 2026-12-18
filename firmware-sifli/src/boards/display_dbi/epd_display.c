/**
  ******************************************************************************
  * @file   epd_display.c
  * @author Sifli software development team
  * @brief   This file includes the LCD driver for epd_display LCD.
  * @attention
  ******************************************************************************
*/
/**
 * @attention
 * Copyright (c) 2019 - 2022,  Sifli Technology
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 *    list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form, except as embedded into a Sifli integrated circuit
 *    in a product or a software update for such product, must reproduce the above
 *    copyright notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of Sifli nor the names of its contributors may be used to endorse
 *    or promote products derived from this software without specific prior written permission.
 *
 * 4. This software, with or without modification, must only be used with a
 *    Sifli integrated circuit.
 *
 * 5. Any software provided in binary form under this license must not be reverse
 *    engineered, decompiled, modified and/or disassembled.
 *
 * THIS SOFTWARE IS PROVIDED BY SIFLI TECHNOLOGY "AS IS" AND ANY EXPRESS
 * OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL SIFLI TECHNOLOGY OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
 * GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
 * OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 */
#include "rtthread.h"
#include "string.h"
#include <stdlib.h>
#include "board.h"
#include "drv_lcd.h"
#include "drv_epic.h"
#include "epd_pin_defs.h"
#include "epd_configs.h"
#include "epd_wipe.h"
#include "epd_tps.h"
#include "mem_section.h"


#define  DBG_LEVEL            DBG_INFO  //DBG_LOG //

#define LOG_TAG                "epd_display"
#include "log.h"

#define LCD_ID                  0x85


/* 面板源极共 1032 列（1024 可视 + 8 哑列）。原厂每行送 1032 个像素码 =
 * 258 字节（4 像素/字节），LCDC 层宽也是 258。可视 1024 像素占前 256 字节，
 * 末尾 8 个哑像素补 2 字节 0。 */
#define DISPLAY_LINE_CLOCKS   ((LCD_HOR_RES_MAX + 8) / 4)   /* 258 字节/行 */
#define DISPLAY_ROWS   LCD_VER_RES_MAX
#define DISPLAY_LINE_CLOCKS_ALIGNED  ((DISPLAY_LINE_CLOCKS + 7) & ~0x07) // 264：兼容 32bit 双写


static LCDC_InitTypeDef lcdc_int_cfg =
{
    .lcd_itf = LCDC_INTF_DBI_8BIT_B,
    .freq = 0, //Overridden by 'epd_get_timing_config()->sclk_freq'
    .color_mode = LCDC_PIXEL_FORMAT_RGB332,

    .cfg = {
        .dbi = {
            .syn_mode = HAL_LCDC_SYNC_DISABLE,
            .vsyn_polarity = 0,
            .vsyn_delay_us = 0,
            .hsyn_num = 0,
        },
    },
};

static uint8_t  lcdc_input_idx = 0;
ALIGN(4) static uint8_t  lcdc_input_buffer[2][DISPLAY_LINE_CLOCKS_ALIGNED];
static uint32_t wait_lcd_ticks;
static uint32_t dirty_rows_skipped;
static uint32_t single_ticks;   /* LCDC 单时钟命令的等待时间（诊断） */
static int s_frame_has_gray;   /* 本帧新像素中的灰阶像素个数 */
/* 4 个半字节（各占一字节的低 4 位）里是否有既不是 0 也不是 15 的值 */
static inline int nib_has_gray(uint32_t x)
{
    x &= 0x0F0F0F0Fu;   /* 也用于单个半字节 */
    uint32_t m = x & 0x08888888u;
    uint32_t e = ((m >> 1) | (m >> 2) | (m >> 3)) & 0x07777777u;
    return ((x ^ e) & 0x07777777u) != 0;
}
extern int epd_wave_first_frame;
extern int epd_wave_last_frame;
extern void epd_wave_set_transitions(const uint32_t *mask);

/* 本轮出现的「旧灰度→新灰度」过渡（256 bit，bit = old*16+new），供波形层裁掉零驱动帧 */
static uint32_t s_wave_trans[8];
static uint32_t s_wave_trans_last_group;
static int s_wave_trans_have_last;
/* 把一组 4 像素（每字节 = 旧<<4 | 新）登记进过渡集合；与上一组完全相同时跳过 */
static inline void wave_trans_add_group(uint32_t combined)
{
    if (s_wave_trans_have_last && combined == s_wave_trans_last_group) return;
    s_wave_trans_have_last = 1;
    s_wave_trans_last_group = combined;
    for (int k = 0; k < 4; k++)
    {
        uint32_t idx = (combined >> (k * 8)) & 0xFFu;
        s_wave_trans[idx >> 5] |= 1u << (idx & 31);
    }
}
static inline void wave_trans_reset(void)
{
    memset(s_wave_trans, 0, sizeof(s_wave_trans));
    s_wave_trans_have_last = 0;
}

static uint16_t epic_out_buffer_idx = 0;
static uint16_t epic_out_buffer[2][LCD_HOR_RES_MAX];
static uint32_t lut_copy_ticks;

static int g_part_disp_times = 40;      // 官方默认 FULL_REFRESH_PAGE_COUNT=40
static int reflesh_times = 0;   // Total number of refreshes performed
static int g_fast_mode;         /* 1: 极速黑白局刷（12 帧） */
extern int epd_panel_temperature;   /* 由 bc601_epd_power.c 在 FP9931 初始化时读取，默认 26℃ */
/*
Define a mixed grey framebuffer on PSRAM
high 4 bits for old pixel and low 4 bits for new pixel in every byte.
*/
L2_NON_RET_BSS_SECT_BEGIN(frambuf)
L2_NON_RET_BSS_SECT(frambuf, ALIGN(4) static uint8_t mixed_framebuffer[LCD_HOR_RES_MAX * LCD_VER_RES_MAX]);
L2_NON_RET_BSS_SECT_END

/* 诊断用：访问混合帧缓冲（每字节 = 旧灰度<<4 | 新灰度） */
const uint8_t *epd_display_mixed_buffer(void) { return mixed_framebuffer; }
uint32_t epd_display_mixed_size(void) { return LCD_HOR_RES_MAX * LCD_VER_RES_MAX; }

/* 诊断/调优：on=1 时每次刷新都用全刷波形（GC16，30 帧），否则局刷 9 次再全刷 1 次 */
extern void epd_wave_set_fast(int on);
void epd_display_set_always_full(int on)
{
    g_fast_mode = 0;
    epd_wave_set_fast(0);
    g_part_disp_times = on ? 1 : 40;
    reflesh_times = 0;
}

/* UI 侧检测到本帧含灰阶（文字抗锯齿/图片）时，请求下一次刷新走全刷波形 */
static int force_full_next;
void epd_display_request_full(void)
{
    force_full_next = 1;
}

/* 一次性 GL16 灰阶差分（不闪、清灰阶残影）：tab 切换等大面积内容变化用 */
static int force_gl16_next;
void epd_display_request_gl16(void)
{
    force_gl16_next = 1;
}

/* 覆盖层等交互界面请求下一次刷新走局刷（快，灰阶换速度） */
static int force_partial_next;
void epd_display_request_partial(void)
{
    force_partial_next = 1;
}

/* 隐形全刷：刷新时把每个像素的“旧状态”伪造成目标的反色，再走官方局刷波形。
 * 官方表会把每个像素当作一次完整的黑<->白过渡来驱动，于是所有像素（包括没变化的）
 * 都被重新推到目标状态、残影被清除，但像素直接奔向目标，不会先整屏变黑。 */
static int force_reinforce_next;
/* 动效方向只在扫描缓冲已独占、提交目标帧之前写入。 */
static int force_wipe_next;
static volatile uint32_t g_wipe_completed;
uint32_t epd_display_wipe_completed(void) { return g_wipe_completed; }
/* 快照提交时刻（tick 即毫秒），用于统计“提交→扫描开始”的排队延迟 */
static volatile uint32_t g_submit_tick;
void epd_display_note_submit(void) { g_submit_tick = (uint32_t)rt_tick_get(); }
static volatile int g_epd_scan_active;
static volatile int g_epd_power_off_pending;
int epd_display_scan_busy(void) { return g_epd_scan_active; }
void epd_display_request_wipe(int direction) { force_wipe_next = direction > 0 ? 1 : -1; }
void epd_display_cancel_wipe(void) { force_wipe_next = 0; }
void epd_display_request_reinforce(void)
{
    force_reinforce_next = 1;
}

/* 「全局官方刷新」：打开后禁用自造快速表，界面与阅读一律走官方波形 */
static int g_official_only;
/* 极速模式下连续未清残影的刷新次数；超过上限由驱动兜底做一次隐形全刷 */
static int g_fast_streak;
#define FAST_CLEAN_LIMIT 32
/* 上一帧按驱动记录的新像素里是否含灰阶（决定本帧能否走纯黑白快速表） */
static int s_prev_frame_gray;

extern void epd_wave_set_fast(int on);
void epd_display_set_official_only(int on)
{
    g_official_only = on ? 1 : 0;
    epd_wave_set_fast(g_fast_mode && !g_official_only);
}

/* 电源常驻标志：上电后置 1，下电清 0 */
static int g_epd_power_on;
static int g_epd_power_hold;          /* 1: 连续刷新之间不上下电 */
static rt_tick_t g_epd_last_refresh;  /* 最近一次刷新结束时刻 */

static void epd_power_force_down(void)
{
    LCD_DRIVER_DELAY_MS(10);
    oedtps_vcom_disable();
    LCD_DRIVER_DELAY_MS(10);
    oedtps_source_gate_disable();
    g_epd_power_on = 0;
}

void epd_display_power_down(void)
{
    /* 扫描中的 VCOM 不能被 UI 线程提前关闭；完成后 epd_power_down 自行下电。 */
    rt_uint32_t level = rt_hw_interrupt_disable();
    const int active = g_epd_scan_active;
    if (active) g_epd_power_off_pending = 1;
    rt_hw_interrupt_enable(level);
    if (active) return;
    if (g_epd_power_on) epd_power_force_down();
}

/* 电源常驻（可选）：连续刷新之间不再上下电，省 80ms/次。
 * 默认关闭：电源轨持续带电曾被观察到干扰触摸感应，开启后必须实测触摸。
 * 闲置超过 20s 仍会断电。 */
void epd_display_set_power_hold(int on)
{
    if (g_epd_power_hold == on) return;
    g_epd_power_hold = on;
    if (!on) epd_display_power_down();
}
int epd_display_get_power_hold(void) { return g_epd_power_hold; }

static void epd_power_up(void)
{
    if (g_epd_power_hold && g_epd_power_on)
    {
        if (rt_tick_get() - g_epd_last_refresh < rt_tick_from_millisecond(20000)) return;
        epd_power_force_down();
    }
    oedtps_source_gate_enable();
    LCD_DRIVER_DELAY_MS(50);
    oedtps_vcom_enable();
    LCD_DRIVER_DELAY_MS(10);
    g_epd_power_on = 1;
}

static void epd_power_down(void)
{
    if (g_epd_power_hold && g_epd_power_on)
    {
        g_epd_last_refresh = rt_tick_get();
        return;
    }
    epd_power_force_down();
}

/**
  * @brief  Power on the LCD.
  * @param  None
  * @retval None
  */
static void LCD_Init(LCDC_HandleTypeDef *hlcdc)
{
    uint8_t   parameter[14];

    lcdc_int_cfg.freq = epd_get_timing_config()->sclk_freq * 1000*1000; //Set the clock frequency
    /* Initialize LCD low level bus layer ----------------------------------*/
    memcpy(&hlcdc->Init, &lcdc_int_cfg, sizeof(LCDC_InitTypeDef));
    HAL_LCDC_Init(hlcdc);

    //Initialize power supply chip
    oedtps_init(epd_get_vcom_voltage());


    hlcdc->Instance->LAYER0_CONFIG = (4   << LCD_IF_LAYER0_CONFIG_FORMAT_Pos) |       //RGB332
                                     (1   << LCD_IF_LAYER0_CONFIG_ALPHA_SEL_Pos) |     // use layer alpha
                                     (255 << LCD_IF_LAYER0_CONFIG_ALPHA_Pos) |         // layer alpha value is 255
                                     (0   << LCD_IF_LAYER0_CONFIG_FILTER_EN_Pos) |     // disable filter
                                     (DISPLAY_LINE_CLOCKS << LCD_IF_LAYER0_CONFIG_WIDTH_Pos) |         // layer line width
                                     (0   << LCD_IF_LAYER0_CONFIG_PREFETCH_EN_Pos) |   // prefetch enable
                                     (1   << LCD_IF_LAYER0_CONFIG_ACTIVE_Pos);         // layer is active

    hlcdc->Instance->LAYER0_TL_POS = (0  << LCD_IF_LAYER0_TL_POS_X0_Pos);
    hlcdc->Instance->LAYER0_BR_POS = ((DISPLAY_LINE_CLOCKS - 1) << LCD_IF_LAYER0_BR_POS_X1_Pos);
    // canvas area
    hlcdc->Instance->CANVAS_TL_POS = (0 << LCD_IF_CANVAS_TL_POS_X0_Pos);
    hlcdc->Instance->CANVAS_BR_POS = ((DISPLAY_LINE_CLOCKS - 1) << LCD_IF_CANVAS_BR_POS_X1_Pos);

    hlcdc->Instance->LCD_WR = 0;

    oedtps_vcom_disable();
    oedtps_source_gate_disable();

    epd_wave_table();

}

/**
  * @brief  Disables the Display.
  * @param  None
  * @retval LCD Register Value.
  */
static uint32_t LCD_ReadID(LCDC_HandleTypeDef *hlcdc)
{
    return LCD_ID;
}

/**
  * @brief  Enables the Display.
  * @param  None
  * @retval None
  */
static void LCD_DisplayOn(LCDC_HandleTypeDef *hlcdc)
{
    /* Display On */
    
}

/**
  * @brief  Disables the Display.
  * @param  None
  * @retval None
  */
static void LCD_DisplayOff(LCDC_HandleTypeDef *hlcdc)
{
    /* Display Off */
 
}

static void LCD_SetRegion(LCDC_HandleTypeDef *hlcdc, uint16_t Xpos0, uint16_t Ypos0, uint16_t Xpos1, uint16_t Ypos1)
{

}


static void lock_epic(void)
{
    EPIC_LayerConfigTypeDef input_layer;
    EPIC_LayerConfigTypeDef output_canvas;
    drv_gpu_open();

    //Configure layer registers by blending a dummy line.
    HAL_EPIC_LayerConfigInit(&input_layer);
    input_layer.data = (uint8_t *)&mixed_framebuffer[0];
    input_layer.color_mode = EPIC_INPUT_L8;
    input_layer.total_width = LCD_HOR_RES_MAX >> 1;
    input_layer.height = 2;
    input_layer.width = input_layer.total_width;
    input_layer.lookup_table = (uint8_t *)&epic_out_buffer[0]; //Any LUT for dummy blending

    HAL_EPIC_LayerConfigInit(&output_canvas);
    output_canvas.data = (uint8_t *)&epic_out_buffer[0];
    output_canvas.color_mode = EPIC_OUTPUT_RGB565;
    output_canvas.width = input_layer.width;
    output_canvas.total_width = input_layer.total_width;
    output_canvas.height = input_layer.height;

    //Flush cache
    mpu_dcache_clean(&mixed_framebuffer[0], sizeof(mixed_framebuffer));
    drv_gpu_take(500);

    RT_ASSERT(HAL_OK == HAL_EPIC_BlendStartEx(drv_get_epic_handle(), &input_layer, 1, &output_canvas));
}

static void unlock_epic(void)
{
    drv_gpu_release();
}


/* 以下三个函数是每帧 × 758 行的热路径：放内部 RAM 执行，避免 Flash XIP 取指拖慢逐行推帧 */
L1_RET_CODE_SECT(epd_codes, static int prepare_epic_lut(uint8_t frame))
{
    HAL_RCC_EnableModule(RCC_MOD_EPIC);
    hwp_epic->L0_CFG |= (1 << EPIC_L0_CFG_ACTIVE_Pos) | (1 << EPIC_L0_CFG_ALPHA_SEL_Pos);
    hwp_epic->L0_CFG &= ~(1 << EPIC_L0_CFG_ALPHA_BLEND_Pos);

    uint32_t start_tick = HAL_DBG_DWT_GetCycles();
    /* 水波纹逐条带切换 LUT：换表前必须等 EPIC 上一行转换完成 */
    while (hwp_epic->STATUS != 0);
    epd_wave_table_fill_lut((uint32_t *)drv_get_epic_handle()->LTab[0], frame);
    lut_copy_ticks += HAL_GetElapsedTick(start_tick, HAL_DBG_DWT_GetCycles());
    return 0;
}


L1_RET_CODE_SECT(epd_codes, static uint16_t *mixed_gray_to_epic_out(unsigned char *gray_buffer, uint32_t gray_buffer_size))
{
    uint16_t *p_epic_out = &epic_out_buffer[epic_out_buffer_idx][0];
    RT_ASSERT(gray_buffer_size <= sizeof(epic_out_buffer[0]));
    while (hwp_epic->STATUS != 0); //Wait for EPIC idle
    hwp_epic->AHB_MEM = (uint32_t)p_epic_out;
    hwp_epic->L0_SRC = (uint32_t)gray_buffer;
    hwp_epic->COMMAND = 1;

    epic_out_buffer_idx = !epic_out_buffer_idx;

    return p_epic_out;
}
static inline int epic_buf_to_wave_form_buffer(uint16_t *p_epic_out_buffer, uint32_t *wfm_buffer, uint32_t epic_out_buffer_len)
{
    int index = 0;

    for (int i = 0; i < epic_out_buffer_len; i += 32)
    {
        uint32_t out_v0 = 0, out_v1 = 0;
        __asm__ volatile (
            // 第1组16个像素，每次加载2个
            "ldrh r1, [%[buf], #0]    \n\t"
            "ldrh r2, [%[buf], #2]    \n\t"
            "orr  %[out0], %[out0], r1, lsl #6   \n\t"
            "orr  %[out0], %[out0], r2, lsl #4   \n\t"

            "ldrh r1, [%[buf], #4]    \n\t"
            "ldrh r2, [%[buf], #6]    \n\t"
            "orr  %[out0], %[out0], r1, lsl #2   \n\t"
            "orr  %[out0], %[out0], r2, lsl #0   \n\t"

            "ldrh r1, [%[buf], #8]    \n\t"
            "ldrh r2, [%[buf], #10]   \n\t"
            "orr  %[out0], %[out0], r1, lsl #14  \n\t"
            "orr  %[out0], %[out0], r2, lsl #12  \n\t"

            "ldrh r1, [%[buf], #12]   \n\t"
            "ldrh r2, [%[buf], #14]   \n\t"
            "orr  %[out0], %[out0], r1, lsl #10  \n\t"
            "orr  %[out0], %[out0], r2, lsl #8   \n\t"

            "ldrh r1, [%[buf], #16]   \n\t"
            "ldrh r2, [%[buf], #18]   \n\t"
            "orr  %[out0], %[out0], r1, lsl #22  \n\t"
            "orr  %[out0], %[out0], r2, lsl #20  \n\t"

            "ldrh r1, [%[buf], #20]   \n\t"
            "ldrh r2, [%[buf], #22]   \n\t"
            "orr  %[out0], %[out0], r1, lsl #18  \n\t"
            "orr  %[out0], %[out0], r2, lsl #16  \n\t"

            "ldrh r1, [%[buf], #24]   \n\t"
            "ldrh r2, [%[buf], #26]   \n\t"
            "orr  %[out0], %[out0], r1, lsl #30  \n\t"
            "orr  %[out0], %[out0], r2, lsl #28  \n\t"

            "ldrh r1, [%[buf], #28]   \n\t"
            "ldrh r2, [%[buf], #30]   \n\t"
            "orr  %[out0], %[out0], r1, lsl #26  \n\t"
            "orr  %[out0], %[out0], r2, lsl #24  \n\t"

            // 第2组16个像素，每次加载2个
            "ldrh r1, [%[buf], #32]   \n\t"
            "ldrh r2, [%[buf], #34]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #6   \n\t"
            "orr  %[out1], %[out1], r2, lsl #4   \n\t"

            "ldrh r1, [%[buf], #36]   \n\t"
            "ldrh r2, [%[buf], #38]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #2   \n\t"
            "orr  %[out1], %[out1], r2, lsl #0   \n\t"

            "ldrh r1, [%[buf], #40]   \n\t"
            "ldrh r2, [%[buf], #42]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #14  \n\t"
            "orr  %[out1], %[out1], r2, lsl #12  \n\t"

            "ldrh r1, [%[buf], #44]   \n\t"
            "ldrh r2, [%[buf], #46]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #10  \n\t"
            "orr  %[out1], %[out1], r2, lsl #8   \n\t"

            "ldrh r1, [%[buf], #48]   \n\t"
            "ldrh r2, [%[buf], #50]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #22  \n\t"
            "orr  %[out1], %[out1], r2, lsl #20  \n\t"

            "ldrh r1, [%[buf], #52]   \n\t"
            "ldrh r2, [%[buf], #54]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #18  \n\t"
            "orr  %[out1], %[out1], r2, lsl #16  \n\t"

            "ldrh r1, [%[buf], #56]   \n\t"
            "ldrh r2, [%[buf], #58]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #30  \n\t"
            "orr  %[out1], %[out1], r2, lsl #28  \n\t"

            "ldrh r1, [%[buf], #60]   \n\t"
            "ldrh r2, [%[buf], #62]   \n\t"
            "orr  %[out1], %[out1], r1, lsl #26  \n\t"
            "orr  %[out1], %[out1], r2, lsl #24  \n\t"
            : [out0] "+r" (out_v0), [out1] "+r" (out_v1)
            : [buf] "r" (p_epic_out_buffer)
            : "r1", "r2"
        );
        wfm_buffer[index++] = out_v0;
        wfm_buffer[index++] = out_v1;
        p_epic_out_buffer += 32;
    }

    return 0;
}

/* 每个栅极行在新旧帧之间是否有变化；配合“零行缓冲”跳过干净行的换算 */
static uint8_t s_row_dirty[LCD_VER_RES_MAX];
static ALIGN(4) uint8_t s_zero_line[DISPLAY_LINE_CLOCKS_ALIGNED];   /* 全 0 = 所有像素不驱动 */
#define PIXELS_PER_ROW_GROUP (LCD_HOR_RES_MAX / 4)   /* CopyToMixedGrayBuffer 每次处理 4 像素 */

L1_RET_CODE_SECT(epd_codes, static void CopyToMixedGrayBuffer(LCDC_HandleTypeDef *hlcdc, const uint8_t *RGBCode, uint16_t Xpos0, uint16_t Ypos0, uint16_t Xpos1, uint16_t Ypos1))
{
    uint32_t total_pixels = LCD_HOR_RES_MAX * LCD_VER_RES_MAX;
    RT_ASSERT((total_pixels % 4) == 0); // 必须是4像素的倍数

    //Convert layer data to 4bit gray data
    if (hlcdc->Layer[HAL_LCDC_LAYER_DEFAULT].data_format == LCDC_PIXEL_FORMAT_MONO)
    {
        RT_ASSERT(0);//Not implemented yet
    }
    else if (hlcdc->Layer[HAL_LCDC_LAYER_DEFAULT].data_format == LCDC_PIXEL_FORMAT_A4)
    {
        uint32_t n = total_pixels / 4; // 每次处理4像素（4字节）
        uint32_t *p_dst = (uint32_t *)mixed_framebuffer;
        const uint8_t *p_src = RGBCode;
        uint32_t k = 0, row = 0;
        const uint32_t groups_per_row = (total_pixels / 4) / LCD_VER_RES_MAX;

        memset(s_row_dirty, 0, sizeof(s_row_dirty));
        while (n--)
        {
            uint8_t byte0 = *p_src++;
            uint8_t byte1 = *p_src++;

            // 生成4像素的新值
            uint32_t src_v = ((byte1 << 20) | (byte1 << 16) | (byte0 << 4) | byte0) & 0x0F0F0F0F;

            // 读取原像素，旧像素清零，新像素移入老像素
            uint32_t dst_v = (*p_dst & 0x0F0F0F0F) << 4;
            if (dst_v ^ (src_v << 4))
                s_row_dirty[row] = 1;
            wave_trans_add_group(dst_v | src_v);
            if (nib_has_gray(src_v)) s_frame_has_gray++;
            if (++k == groups_per_row) { k = 0; row++; }

            // 合并新像素
            *p_dst++ = dst_v | src_v;
        }
    }
    else if (hlcdc->Layer[HAL_LCDC_LAYER_DEFAULT].data_format == LCDC_PIXEL_FORMAT_RGB565)
    {
        uint32_t n = total_pixels / 4; // 每次处理4像素（4字节）
        uint32_t *p_dst = (uint32_t *)mixed_framebuffer;
        const uint16_t *p_src = (const uint16_t *)RGBCode;

        // 计算灰度值
        // 0.299*R + 0.587*G + 0.114*B
#define RGB565_TO_GRAY4(rgb)  ( \
        (uint8_t)(( \
        ((((rgb) >> 8) & 0xF8) * 77 + \
         (((rgb) >> 3) & 0xFC) * 150 + \
         (((rgb) << 3) & 0xF8) * 29) >> 8) >> 4) \
        )

        while (n--)
        {
            uint8_t pixel0 = RGB565_TO_GRAY4(*p_src);
            p_src++;
            uint8_t pixel1 = RGB565_TO_GRAY4(*p_src);
            p_src++;
            uint8_t pixel2 = RGB565_TO_GRAY4(*p_src);
            p_src++;
            uint8_t pixel3 = RGB565_TO_GRAY4(*p_src);
            p_src++;


            // 生成4像素的新值
            uint32_t src_v = ((pixel3 << 24) | (pixel2 << 16) | (pixel1 << 8) | pixel0) & 0x0F0F0F0F;

            // 读取原像素，旧像素清零，新像素移入老像素
            uint32_t dst_v = (*p_dst & 0x0F0F0F0F) << 4;

            // 合并新像素
            *p_dst++ = dst_v | src_v;
        }
    }
    else
        RT_ASSERT(0);
}


//line_type: 0-first line, 1-the middle lines, 2-last line
//blank: 1 = 本行无变化，直接送全零（所有像素不驱动），跳过 EPIC 换算与位拼
L1_RET_CODE_SECT(epd_codes, void epd_load_and_send_pic(LCDC_HandleTypeDef *hlcdc, uint32_t line_type, const uint16_t *epic_buf, uint32_t epic_buf_len, int blank))
{

    const EPD_TimingConfig *p_timing_config = epd_get_timing_config();
    uint8_t *p_lcdc_input = (uint8_t *) &lcdc_input_buffer[lcdc_input_idx][0];

    if (blank)
    {
        p_lcdc_input = s_zero_line;
    }
    else
    {
        epic_buf_to_wave_form_buffer((uint16_t *)epic_buf, (uint32_t *)p_lcdc_input, epic_buf_len);
        /* 末尾 8 个哑像素（2 字节）固定不驱动，与原厂 1032 像素/行一致。 */
        p_lcdc_input[DISPLAY_LINE_CLOCKS - 2] = 0;
        p_lcdc_input[DISPLAY_LINE_CLOCKS - 1] = 0;
    }

    if(0 != line_type)
    {
        //Wait previous LCDC done.
        uint32_t start_tick = HAL_DBG_DWT_GetCycles();
        while (hlcdc->Instance->STATUS & LCD_IF_STATUS_LCD_BUSY) {;}
        wait_lcd_ticks += HAL_GetElapsedTick(start_tick, HAL_DBG_DWT_GetCycles());

        /* 与原厂一致：每行 LCDC 送 1032 个像素码（258 字节），再加 LEL/pre 时钟。 */
        //LEL
        for(uint32_t i = 0; i < p_timing_config->LEL; i++)
        {
            hlcdc->Instance->LCD_SINGLE = LCD_IF_LCD_SINGLE_WR_TRIG|LCD_IF_LCD_SINGLE_TYPE_Msk; //Send a SDCLK without change SPH.
            { uint32_t _t = HAL_DBG_DWT_GetCycles(); while (hlcdc->Instance->LCD_SINGLE & LCD_IF_LCD_SINGLE_LCD_BUSY) {;} single_ticks += HAL_GetElapsedTick(_t, HAL_DBG_DWT_GetCycles()); }
        }


        EPD_CPV_L_hs();
        if(1 == p_timing_config->SDMODE)
        {
            EPD_OE_L_hs();
        }
    }



    uint32_t SCLK_half_period = 1 / (p_timing_config->sclk_freq / 2); //Half period in us

    //LSL
    if(0 == p_timing_config->SDMODE) 
    {
        EPD_LE_H_hs();
    }
    else
    {
        EPD_LE_H_hs();
        EPD_CPV_H_hs();
    }
    if (SCLK_half_period) HAL_Delay_us(SCLK_half_period);

    for(uint32_t i = 0; i < p_timing_config->LSL; i++)
    {
        hlcdc->Instance->LCD_SINGLE = LCD_IF_LCD_SINGLE_WR_TRIG|LCD_IF_LCD_SINGLE_TYPE_Msk; //Send a SDCLK without change SPH.
        { uint32_t _t = HAL_DBG_DWT_GetCycles(); while (hlcdc->Instance->LCD_SINGLE & LCD_IF_LCD_SINGLE_LCD_BUSY) {;} single_ticks += HAL_GetElapsedTick(_t, HAL_DBG_DWT_GetCycles()); }
    }

    EPD_LE_L_hs();
    HAL_Delay_us(1);
    if (SCLK_half_period) HAL_Delay_us(SCLK_half_period);

    //LBL
    for(uint32_t i = 0; i < p_timing_config->LBL; i++)
    {
        hlcdc->Instance->LCD_SINGLE = LCD_IF_LCD_SINGLE_WR_TRIG|LCD_IF_LCD_SINGLE_TYPE_Msk;//Send a SDCLK without change SPH.
        { uint32_t _t = HAL_DBG_DWT_GetCycles(); while (hlcdc->Instance->LCD_SINGLE & LCD_IF_LCD_SINGLE_LCD_BUSY) {;} single_ticks += HAL_GetElapsedTick(_t, HAL_DBG_DWT_GetCycles()); }
    }

    //The first line of LDL
    if(1 == p_timing_config->SDMODE)
    {
        EPD_OE_H_hs();
    }
    
    hlcdc->Instance->LCD_SINGLE = LCD_IF_LCD_SINGLE_WR_TRIG; //Send a SDCLK with a negative SPH pulse.
    { uint32_t _t = HAL_DBG_DWT_GetCycles(); while (hlcdc->Instance->LCD_SINGLE & LCD_IF_LCD_SINGLE_LCD_BUSY) {;} single_ticks += HAL_GetElapsedTick(_t, HAL_DBG_DWT_GetCycles()); }
    if(0 == p_timing_config->SDMODE)
    {
        EPD_CPV_H_hs();
    }





    //LDL Send data
    hlcdc->Instance->LAYER0_SRC = (uint32_t)p_lcdc_input;
    hlcdc->Instance->COMMAND = 0x1;

    if (!blank) lcdc_input_idx = !lcdc_input_idx;


    if(2 == line_type)
    {
        //Wait LCDC done.
        uint32_t start_tick = HAL_DBG_DWT_GetCycles();
        while (hlcdc->Instance->STATUS & LCD_IF_STATUS_LCD_BUSY) {;}
        wait_lcd_ticks += HAL_GetElapsedTick(start_tick, HAL_DBG_DWT_GetCycles());

        /* 与原厂一致：每行 LCDC 送 1032 个像素码（258 字节），再加 LEL/pre 时钟。 */
        //LEL
        for(uint32_t i = 0; i < p_timing_config->LEL; i++)
        {
            hlcdc->Instance->LCD_SINGLE = LCD_IF_LCD_SINGLE_WR_TRIG|LCD_IF_LCD_SINGLE_TYPE_Msk; //Send a SDCLK without change SPH.
            { uint32_t _t = HAL_DBG_DWT_GetCycles(); while (hlcdc->Instance->LCD_SINGLE & LCD_IF_LCD_SINGLE_LCD_BUSY) {;} single_ticks += HAL_GetElapsedTick(_t, HAL_DBG_DWT_GetCycles()); }
        }

        EPD_CPV_L_hs();

        if(1 == p_timing_config->SDMODE)
        {
            EPD_OE_L_hs();
        }

        uint32_t fclk_half_period = 500 / p_timing_config->fclk_freq; //Half frame clock period in us
        HAL_Delay_us(fclk_half_period);
    }
}

extern void epd_wave_set_fast(int on);

void set_part_disp_times(int val)
{
    if (val < 0)
    {
        g_fast_mode = 1;
        g_part_disp_times = 0;      /* 不做周期 GC16 */
    }
    else
    {
        g_fast_mode = 0;
        g_part_disp_times = val > 0 ? val : 1;
    }
    epd_wave_set_fast(g_fast_mode && !g_official_only);
    reflesh_times = 0;   /* 下次刷新做一次 GC16 清屏，保证切换模式后画面干净 */
}
int get_part_disp_times(void) 
{ 
    return g_part_disp_times; 
}

#define PART_DISP_TIMES 10
L1_RET_CODE_SECT(epd_codes, static void LCD_WriteMultiplePixels(LCDC_HandleTypeDef *hlcdc, const uint8_t *RGBCode, uint16_t Xpos0, uint16_t Ypos0, uint16_t Xpos1, uint16_t Ypos1))
{
    uint32_t line, line_bytes;
    //波形帧数量，用于局刷和全刷控制
    unsigned int frame_times = 0;
    uint32_t frame_begin = 0, frame_end = 0;   /* 本轮实际推送的帧区间 [begin, end) */
    const EPD_TimingConfig *p_timing_config = epd_get_timing_config();

    //Initialize the pins output
    EPD_LE_L_hs();
    EPD_CLK_L_hs();
    EPD_OE_L_hs();
    EPD_STV_H_hs();
    EPD_CPV_L_hs();
    EPD_GMODE_H_hs();
    TPS_WAKEUP_H_hs();



    uint32_t start_tick = rt_tick_get();
    g_epd_scan_active = 1;
    if (g_submit_tick) rt_kprintf("[scan] queue %u ms\n", (unsigned)(start_tick - g_submit_tick));
    /* 每刷上下电（避免电源轨持续带电干扰触摸感应）；延时在 lcd_task 后台，不阻塞主循环。
     * epdhold 1 可改为电源常驻。 */
    epd_power_up();
    g_epd_last_refresh = rt_tick_get();

    LOG_I("LCD_WriteMultiplePixels ColorMode=%d", hlcdc->Layer[HAL_LCDC_LAYER_DEFAULT].data_format);


    uint8_t temperature;
    {
        int t = epd_panel_temperature;
        if (t < 0) t = 0;
        if (t > 59) t = 59;
        temperature = (uint8_t)t;
    }
    EpdDrawMode mode;
    int want_full = force_full_next;
    int want_partial = force_partial_next;
    int want_gl16 = force_gl16_next;
    int want_reinforce = force_reinforce_next;
    int want_wipe = force_wipe_next;
    int clean_now = 0;
    force_full_next = 0;
    force_partial_next = 0;
    force_gl16_next = 0;
    force_reinforce_next = 0;
    force_wipe_next = 0;
    /* 极速模式没有周期 GC16，残影清理全靠界面请求的隐形全刷；这里兜底：
     * 连续 FAST_CLEAN_LIMIT 次刷新都没清过，就由驱动强制做一次（界面漏请求时也不会无限累积）。 */
    if (g_fast_mode && !g_official_only && !want_full && !want_reinforce &&
        ++g_fast_streak > FAST_CLEAN_LIMIT)
    {
        want_reinforce = 1;
    }
    if (want_full || want_reinforce) g_fast_streak = 0;
    if (want_full ||
        (!g_fast_mode && !want_partial && !want_gl16 && !want_reinforce &&
         g_part_disp_times > 0 && (reflesh_times % g_part_disp_times) == 0))
    {
        clean_now = 1;
        mode = EPD_DRAW_MODE_FULL;       /* 官方 GC16 清屏（会闪，用于去残影） */
    }
    else
    {
        mode = EPD_DRAW_MODE_PARTIAL;    /* 官方 GL16 灰阶差分 / 极速黑白 */
    }
    if (want_wipe && !clean_now &&
        hlcdc->Layer[HAL_LCDC_LAYER_DEFAULT].data_format == LCDC_PIXEL_FORMAT_A4)
    {
        /* 每个条带使用原始 GC16 全刷波形，其余条带强制送零、不驱动。 */
        mode = EPD_DRAW_MODE_FULL;
        want_reinforce = 1;
        g_fast_streak = 0;
    }
    else
        want_wipe = 0;
    if (want_reinforce && !want_wipe)
    {
        /* 原“反色伪旧态 + 局刷表”的隐形全刷对灰阶像素会算错灰度，而且单向脉冲
         * 反复累积会让白底发灰。改为真实 old→new 的 GC16 全刷：会闪一下，但
         * 灰阶/残影都能清干净。 */
        mode = EPD_DRAW_MODE_FULL;
        clean_now = 1;
        want_reinforce = 0;
        g_fast_streak = 0;
    }
    /* 波形表在下面看过本帧内容之后再选：灰阶帧、GC16 都必须走官方表。 */
    extern int epd_wave_gl16_once;

    lock_epic();

    line_bytes = LCD_HOR_RES_MAX;
    wait_lcd_ticks = 0;
    lut_copy_ticks = 0;
    dirty_rows_skipped = 0;
    single_ticks = 0;
    /* 常规刷新单遍；水波纹也是单遍扫描：整屏分成 20 个竖条带（物理行），
     * 每条带按帧错开相位（右→左或左→右），在各自窗口内完整跑完 GC16 旧→新波形。
     * 通过逐行选择 LUT 帧（local = global - stage*stagger）实现，总帧数只比单遍多 19 帧。 */
    const int wipe_strips = 20;
    const int wipe_stagger = 1;
    uint32_t total_frames = 0;
    if (want_wipe)
        rt_kprintf("[wipe] start dir=%d strips=%d stagger=%d\n", want_wipe, wipe_strips,
                   wipe_stagger);
    s_frame_has_gray = 0;
        wave_trans_reset();
        if (want_wipe)
        {
            /* 整屏每行都准备旧(高4位)→新(低4位)过渡；实际驱动由帧循环按条带相位决定。 */
            memset(s_row_dirty, 1, sizeof(s_row_dirty));
            for (uint32_t row = 0; row < LCD_VER_RES_MAX; ++row)
            {
                const uint8_t *src = RGBCode + row * (LCD_HOR_RES_MAX / 2);
                uint8_t *dst = mixed_framebuffer + row * LCD_HOR_RES_MAX;
                for (uint32_t x = 0; x < LCD_HOR_RES_MAX; x += 4)
                {
                    const uint8_t a = src[x / 2], b = src[x / 2 + 1];
                    const uint32_t nv = ((uint32_t)(b >> 4) << 24) |
                                        ((uint32_t)(b & 15) << 16) |
                                        ((uint32_t)(a >> 4) << 8) | (a & 15);
                    uint32_t *p = (uint32_t *)(dst + x);
                    const uint32_t mixed = epd_wipe_transition(*p, nv, 1);
                    const uint32_t next = mixed & 0x0f0f0f0fu;
                    if (nib_has_gray(next)) ++s_frame_has_gray;
                    *p = mixed;
                    wave_trans_add_group(mixed);
                }
            }
        }
        else
            CopyToMixedGrayBuffer(hlcdc, RGBCode, Xpos0, Ypos0, Xpos1, Ypos1);
        /* 零星灰阶通常是旧帧遗留，但不能丢掉调用方显式声明的灰阶内容。
         * 计数按四像素组进行，因此阈值也需要除以 4。 */
        if (s_frame_has_gray > 0 && !want_gl16 && !want_full && !want_reinforce &&
            s_frame_has_gray < (int)(LCD_HOR_RES_MAX * LCD_VER_RES_MAX / 100 / 4))
        {
            uint32_t *p = (uint32_t *)mixed_framebuffer;
            uint32_t n = (LCD_HOR_RES_MAX * LCD_VER_RES_MAX) / 4;
            while (n--)
            {
                uint32_t v = *p, nv = 0;
                for (int k = 0; k < 4; k++)
                {
                    uint32_t g = (v >> (k * 8)) & 0x0F;
                    if (nib_has_gray(g)) g = (g >= 8) ? 15 : 0;
                    nv |= g << (k * 8);
                }
                /* 旧像素（高 4 位）保留原值：面板上的真实灰阶不会因为新帧是纯黑白就消失，
                 * 波形必须按「旧灰阶→新黑白」完整驱动，否则残影清不掉。 */
                *p = (*p & 0xF0F0F0F0u) | nv;
                wave_trans_add_group(*p);
                p++;
            }
            s_frame_has_gray = 0;
        }
        if (want_reinforce && !want_wipe)
        {
            /* 隐形全刷要重新驱动每一个像素：不能因为某行内容没变化就跳过它 */
            memset(s_row_dirty, 1, sizeof(s_row_dirty));
            /* 高 4 位（旧状态）= 目标的反色；灰阶取 15-g，这样灰阶文字同样被完整驱动 */
            uint32_t *p = (uint32_t *)mixed_framebuffer;
            uint32_t n = (LCD_HOR_RES_MAX * LCD_VER_RES_MAX) / 4;
            while (n--)
            {
                uint32_t lo = *p & 0x0F0F0F0Fu;
                *p++ = ((0x0F0F0F0Fu - lo) << 4) | lo;
            }
            /* 旧状态被改写，过渡集合要按改写后的值重算 */
            wave_trans_reset();
            p = (uint32_t *)mixed_framebuffer;
            n = (LCD_HOR_RES_MAX * LCD_VER_RES_MAX) / 4;
            while (n--) wave_trans_add_group(*p++);
        }
        /* 按本帧实际出现的过渡裁掉首尾零驱动帧 */
        epd_wave_set_transitions(s_wave_trans);
        /* 快速表只服务「纯黑白 → 纯黑白」的帧：
         *   - 本帧新像素无灰阶（零星灰阶已在上面就近压成黑白），且上一帧也无灰阶
         *     （驱动记录的旧像素因此只有 0/15，过渡只有 15→0 与 0→15）；
         *   - 清残影的隐形全刷、显式 GL16、GC16 一律走官方表——旧实现里极速模式的
         *     隐形全刷也走 12 帧压缩表，净驱动只有官方的 4/7，残影清不干净。
         * 其余情况退回官方 partial32（灰阶页、封面、抗锯齿界面）。 */
        const int fast_ok = g_fast_mode && !g_official_only && !want_gl16 && !want_reinforce &&
                            !clean_now && s_frame_has_gray == 0 && !s_prev_frame_gray;
        epd_wave_gl16_once = !fast_ok;
        frame_times = epd_wave_table_get_frames(temperature, mode);
        epd_wave_gl16_once = 0;
        rt_kprintf("EPD %s\n", clean_now ? "GC16 clean" :
                   (want_wipe ? "WIPE" :
                    (want_reinforce ? "REINFORCE" : (fast_ok ? "FAST bw" : "GL16 diff"))));
        /* EPIC 用 DMA 从物理内存读混合帧缓冲，CPU 刚写的数据还在 D-Cache 里，
         * 必须先写回，否则会读到上一帧/部分旧数据（残影、竖条纹、双页码）。 */
        mpu_dcache_clean(&mixed_framebuffer[0], sizeof(mixed_framebuffer));
        LOG_I("Convert layer data take=%d(ms)\r\n", rt_tick_get() - start_tick);
        frame_begin = epd_wave_first_frame;
        frame_end = epd_wave_last_frame < frame_times ? epd_wave_last_frame : frame_times;
        total_frames = (uint32_t)(frame_end - frame_begin);
        if (want_wipe && total_frames > 0)
        {
            total_frames += (uint32_t)(wipe_strips - 1) * (uint32_t)wipe_stagger;
            rt_kprintf("[wipe] range=%u..%u total=%u frames\n",
                       (unsigned)frame_begin, (unsigned)frame_end, (unsigned)total_frames);
        }
        for (uint32_t fstep = 0; fstep < total_frames; fstep++)
        {
        const uint32_t frame = frame_begin + fstep;
        if (!want_wipe)
            prepare_epic_lut((uint8_t)frame);


        uint32_t fclk_half_period = 500 / p_timing_config->fclk_freq; //Half frame clock period in us
        //GMODE 
        EPD_GMODE_L_hs();
        HAL_Delay_us(fclk_half_period);
        EPD_GMODE_H_hs();
        HAL_Delay_us(fclk_half_period);

        //FSL
        EPD_STV_L_hs();
        HAL_Delay_us(fclk_half_period);
        for(uint32_t _i = 0; _i < p_timing_config->FSL; _i++)
        {
            //1 CKV positve pulse
            EPD_CPV_H_hs();
            HAL_Delay_us(fclk_half_period);
            //Pull up STV before last CKV pulse
            if(_i == p_timing_config->FSL - 1) EPD_STV_H_hs();
            EPD_CPV_L_hs();
            HAL_Delay_us(fclk_half_period);
        }

        //FBL
        for(uint32_t _i = 0; _i < p_timing_config->FBL; _i++)
        {
            //1 CKV positve pulse
            EPD_CPV_H_hs();
            HAL_Delay_us(fclk_half_period);
            EPD_CPV_L_hs();
            HAL_Delay_us(fclk_half_period);
        }


        if(0 == p_timing_config->SDMODE) EPD_OE_H_hs();

        if (want_wipe)
        {
            /* 水波纹：每条竖带在自己的相位窗口 [stage*stagger+range) 内跑完整 GC16 波形，
             * 窗口外送全零不驱动；转换前按该条带当前局部帧号切换 EPIC LUT。 */
            int last_lut = -1;
            for (line = 0; line < DISPLAY_ROWS; line++)
            {
                const int stage = (int)epd_wipe_row_stage(LCD_VER_RES_MAX, (uint32_t)line,
                                                           (unsigned)wipe_strips, want_wipe);
                const int local = (int)frame - stage * wipe_stagger;
                const int active = local >= (int)frame_begin && local < (int)frame_end;
                const uint16_t *epic_buf = NULL;
                if (active)
                {
                    if (local != last_lut)
                    {
                        prepare_epic_lut((uint8_t)local);
                        last_lut = local;
                    }
                    epic_buf = mixed_gray_to_epic_out(&mixed_framebuffer[line * line_bytes],
                                                      LCD_HOR_RES_MAX);
                    /* 水波纹逐行立即取用 EPIC 输出，必须等转换完成再打包，
                     * 否则会读到上一行残留（条带残影）。 */
                    while (hwp_epic->STATUS != 0);
                }
                else
                    dirty_rows_skipped++;
                uint32_t line_type = (line == 0) ? 0 : (line == DISPLAY_ROWS - 1) ? 2 : 1;
                epd_load_and_send_pic(hlcdc, line_type, epic_buf, LCD_HOR_RES_MAX, !active);
            }
        }
        else
        {
        /* 零行缓冲：本帧波形对“未变化像素”输出 0（不驱动）时，没变化的栅极行直接送全零，
         * 跳过 EPIC 换算与位拼。电气上与全扫逐位一致；GC16 等会驱动未变化像素的波形自动回退全扫。 */
        int can_skip = 0;
        {
            const uint32_t *lt = (const uint32_t *)drv_get_epic_handle()->LTab[0];
            can_skip = 1;
            for (int g = 0; g < 16; g++) { if (lt[g * 17] != 0) { can_skip = 0; break; } }
        }

        uint16_t *cur_line_epic_out = NULL;
        uint16_t *next_line_epic_out = NULL;
        for (line = 0; line < DISPLAY_ROWS; line++)                 //共有DISPLAY_ROWS列数据
        {
            const int blank = (can_skip && !s_row_dirty[line]);
            const int next_blank = line + 1 < DISPLAY_ROWS &&
                (can_skip && !s_row_dirty[line + 1]);
            uint32_t line_type = (line == 0) ? 0 : (line == DISPLAY_ROWS - 1) ? 2 : 1;   //首行/中间行/末行

            cur_line_epic_out = next_line_epic_out;  //如果下一行已经转换过了，就复用它
            next_line_epic_out = NULL; //复用后就清空下一行
            if (!blank && cur_line_epic_out == NULL)
                cur_line_epic_out = mixed_gray_to_epic_out(&mixed_framebuffer[line * line_bytes], LCD_HOR_RES_MAX);
            if (!blank && line < DISPLAY_ROWS - 1 && !next_blank)
                next_line_epic_out = mixed_gray_to_epic_out(&mixed_framebuffer[(line + 1) * line_bytes], LCD_HOR_RES_MAX);
            if (blank) dirty_rows_skipped++;

            epd_load_and_send_pic(hlcdc, line_type, cur_line_epic_out, LCD_HOR_RES_MAX, blank); //传完一列数据后传下一列，一列数据有
        }
        }


        if(0 == p_timing_config->SDMODE) EPD_OE_L_hs();

        //FEL
        for(uint32_t _i = 0; _i < p_timing_config->FEL; _i++)
        {
            //1 CKV positve pulse
            EPD_CPV_H_hs();
            HAL_Delay_us(fclk_half_period);
            EPD_CPV_L_hs();
            HAL_Delay_us(fclk_half_period);
        }

    }
    s_prev_frame_gray = (s_frame_has_gray > 0);
    unlock_epic();
    EPD_LE_L_hs();
    EPD_CLK_L_hs();
    EPD_OE_L_hs();
    EPD_STV_H_hs();
    EPD_CPV_L_hs();

    epd_power_down();
    {
        rt_uint32_t level = rt_hw_interrupt_disable();
        int requested = g_epd_power_off_pending;
        g_epd_power_off_pending = 0;
        g_epd_scan_active = 0;
        rt_hw_interrupt_enable(level);
        if (requested && g_epd_power_on) epd_power_force_down();
    }
    if (want_wipe)
    {
        ++g_wipe_completed;
        rt_kprintf("[wipe] complete dir=%d elapsed=%u ms count=%u\n", want_wipe,
                   (unsigned)(rt_tick_get() - start_tick), (unsigned)g_wipe_completed);
    }
    LOG_I("Total %d frames (range %d..%d of %d), take time=%dms wait_lcd=%d(us), lut_copy=%d(us), blank_lines=%d, single=%d(us)\r\n", (int)total_frames, frame_begin, frame_end, frame_times,
          rt_tick_get() - start_tick, wait_lcd_ticks / 240,
          lut_copy_ticks / 240, (int)dirty_rows_skipped, (int)(single_ticks / 240));

    reflesh_times++;

    EPD_GMODE_L_hs();
    EPD_STV_L_hs();
    TPS_WAKEUP_L_hs();
    /* Simulate LCDC IRQ handler, call user callback */
    if (hlcdc->XferCpltCallback)
    {
        hlcdc->XferCpltCallback(hlcdc);
    }

    HAL_LCDC_SendLayerDataCpltCbk(hlcdc);
}

static int epdhold(int argc, char **argv)
{
    int on = (argc > 1 && argv[1][0] == '1');
    epd_display_set_power_hold(on);
    rt_kprintf("epd power hold = %d\n", on);
    return 0;
}
MSH_CMD_EXPORT(epdhold, keep epd power rails on between refreshes: epdhold 0|1);


static void LCD_SetColorMode(LCDC_HandleTypeDef *hlcdc, uint16_t color_mode)
{

}

static void LCD_SetBrightness(LCDC_HandleTypeDef *hlcdc, uint8_t br)
{
    rt_device_t device = rt_device_find("lcdlight");
    if (device)
    {
        rt_err_t err = rt_device_open(device, RT_DEVICE_OFLAG_RDWR);
        uint8_t val = br;
        rt_device_write(device, 0, &val, 1);
        rt_device_close(device);
    }
    else
    {
        LOG_E("Can't find device lcdlight!");
    }
}
static void LCD_IdleModeOn(LCDC_HandleTypeDef *hlcdc)
{
    BSP_LCD_PowerDown();
}

static void LCD_IdleModeOff(LCDC_HandleTypeDef *hlcdc)
{
    BSP_LCD_PowerUp();
    LCD_Init(hlcdc);
}   

static const LCD_DrvOpsDef LCD_drv =
{
    LCD_Init,
    LCD_ReadID,
    LCD_DisplayOn,
    LCD_DisplayOff,

    LCD_SetRegion,
    NULL,
    LCD_WriteMultiplePixels,

    NULL,

    LCD_SetColorMode,
    LCD_SetBrightness,
    LCD_IdleModeOn,
    LCD_IdleModeOff
};

LCD_DRIVER_EXPORT2(epd_display, LCD_ID, &lcdc_int_cfg, &LCD_drv, 1);
/************************ (C) COPYRIGHT Sifli Technology *******END OF FILE****/
