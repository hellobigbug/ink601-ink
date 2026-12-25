#ifndef __EPD_CONFIGS_H__
#define __EPD_CONFIGS_H__

typedef enum
{
    EPD_DRAW_MODE_INVALID = 0,
    EPD_DRAW_MODE_AUTO = 1,
    EPD_DRAW_MODE_FULL = 2,
    EPD_DRAW_MODE_PARTIAL = 3,
} EpdDrawMode;

typedef struct
{
    uint32_t sclk_freq; //Line clock frequency in MHz
    uint32_t SDMODE; //Source driver mode
    uint32_t LSL; //Line start length
    uint32_t LBL; //Line begin length
    uint32_t LDL; //Line data length
    uint32_t LEL; //Line end length
    uint32_t GSTA; //Gate STA length

    uint32_t fclk_freq; //Frame clock frequency in KHz
    uint32_t FSL; //Frame sync length
    uint32_t FBL; //Frame begin length
    uint32_t FDL; //Frame data length
    uint32_t FEL; //Frame end length
} EPD_TimingConfig;
void epd_wave_table(void);//初始化wave table

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode);

void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num);

uint16_t epd_get_vcom_voltage(void);

const EPD_TimingConfig *epd_get_timing_config(void);

/* 纯黑白快翻脉冲数（默认 10/10）。减黑脉冲减帧提速但欠驱动生残影，需真机验收。 */
void epd_wave_set_fast_pulses(int black, int white);
/* 灰阶差分表方向性推白增强相位数（0=关，默认）。需真机光学验收。 */
void epd_wave_set_white_boost(int n);

/* 波形维护与静置帧（运行期可调，msh epdmaint）：
 * - epd_wave_wipe_direct: 1 表示水波纹清屏走旧→新直接揭示，不先整屏刷白；
 * - maint_*: 普通灰阶差分在 15->15 / 0->0 对角线上补的维护脉冲数；
 * - wipe_*: 水波纹清屏的对应维护脉冲数；
 * - trail_hold: 波形末尾保留的保持帧数，避免扫描停在驱动相导致墨粒回弹发虚。 */
extern int epd_wave_wipe_direct;
extern int epd_wave_wipe_clean;   /* 水波纹清屏请求：1=整屏强清理，0=普通官方差分 */
extern int epd_wave_gl16_clean;   /* 普通翻页的清洁灰阶差分：官方差分 + 白底维护（1 推黑+5 推白） */
extern int epd_wave_maint_white;
extern int epd_wave_maint_black;
extern int epd_wave_wipe_white;
extern int epd_wave_wipe_black;
extern int epd_wave_trail_hold;
#endif /* __EPD_CONFIGS_H__ */
