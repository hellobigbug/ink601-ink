/* ink_drv_epd.h —— EPD 驱动（面板 YZC085 + FP9931 PMIC + LCDC）
 *
 * 职责边界：驱动只负责「把一块 4bpp 矩形按给定波形序列送显并等完成」。
 * 用哪张波形、刷多大范围由 svc_refresh 决定 —— 驱动不做策略。
 */
#ifndef INK601_DRV_INK_DRV_EPD_H
#define INK601_DRV_INK_DRV_EPD_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef struct {
    uint32_t frames_sent;    /* 累计送显帧数 */
    uint32_t refresh_count;  /* 累计刷新次数 */
    ink_rect_t last_rect;    /* 最近一次刷新的矩形 */
    bool powered;
    uint16_t vcom_mv;
    int16_t last_temp_c;
} ink_epd_stats_t;

ink_err_t ink_epd_init(void);
ink_err_t ink_epd_power(bool on);

/* 设置 VCOM（mV）。面板规格 1050 mV，偏差会表现为对比度下降与残影。 */
ink_err_t ink_epd_set_vcom(uint16_t mv);

/* 读面板温度（经 FP9931，I2C1 0x18）。波形温区选择依赖它。 */
ink_err_t ink_epd_read_temp(int16_t *out_c);

/* 送一帧 4bpp 矩形。frames/count 是该温区的波形帧序列（来自 svc_waveform）。
 * 每一帧对应一次「整块矩形」的状态转移，逐帧提交。 */
ink_err_t ink_epd_send(const uint8_t *fb4bpp, const ink_rect_t *rect, const uint8_t *frames,
                       uint8_t frame_count, uint8_t drv_str);

/* 等 EPD 忙结束。超时返回 INK_ERR_TIMEOUT。 */
ink_err_t ink_epd_wait(uint32_t timeout_ms);

ink_epd_stats_t ink_epd_stats(void);
void ink_epd_host_reset_stats(void);

#endif /* INK601_DRV_INK_DRV_EPD_H */
