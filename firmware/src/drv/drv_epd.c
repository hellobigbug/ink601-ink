/* drv_epd.c —— EPD 驱动
 *
 * 职责边界：驱动只做「把一块 4bpp 矩形按给定波形帧序列送显并等完成」。
 * 用哪张波形、刷多大范围由 svc_refresh 决定 —— 驱动不做策略，
 * 否则「残影预算」这类调参会被迫改驱动代码。
 */
#include "ink601/drv/ink_drv_epd.h"
#include "ink601/drv/ink_drv_misc.h"
#include "ink601/hal/ink_hal.h"

static ink_epd_stats_t s_stats;

ink_err_t ink_epd_init(void)
{
    ink_mem_set(&s_stats, 0, sizeof(s_stats));
    s_stats.vcom_mv = INK_HW_PANEL_VCOM_MV;
    /* 上电顺序：先给面板供电，再等 PMIC 稳定，最后才能送帧。 */
    if (ink_hal_epd_power(true) != INK_OK) {
        return INK_ERR_IO;
    }
    s_stats.powered = true;
    ink_hal_delay_ms(5u);
    return INK_OK;
}

ink_err_t ink_epd_power(bool on)
{
    ink_err_t err = ink_hal_epd_power(on);

    if (err == INK_OK) {
        s_stats.powered = on;
    }
    return err;
}

ink_err_t ink_epd_set_vcom(uint16_t mv)
{
    /* VCOM 偏差直接表现为对比度下降与残影；面板规格 1050 mV。 */
    if ((mv < 900u) || (mv > 1200u)) {
        return INK_ERR_RANGE;
    }
    s_stats.vcom_mv = mv;
    /* FP9931（I2C1 0x18）的 VCOM 寄存器由 BSP 绑定。 */
    return ink_hal_i2c_write_reg(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_EPD_PMIC, 0x20u,
                                 (uint8_t)((mv - 900u) / 6u));
}

ink_err_t ink_epd_read_temp(int16_t *out_c)
{
    /* 温度读数与波形温区选择直接相关，委托给 PMIC 温度读取。 */
    return ink_pmic_temp(out_c);
}

ink_err_t ink_epd_send(const uint8_t *fb4bpp, const ink_rect_t *rect, const uint8_t *frames,
                       uint8_t frame_count, uint8_t drv_str)
{
    uint8_t i;

    INK_UNUSED(drv_str);
    if ((fb4bpp == NULL) || (rect == NULL) || (frames == NULL) || (frame_count == 0u)) {
        return INK_ERR_ARG;
    }
    if (!s_stats.powered) {
        return INK_ERR_STATE;
    }
    /* 波形的一帧 = 一次「旧灰 → 新灰」转移的驱动相位。
     * 逐帧送显 + 逐帧等待，面板才能走完整个转移序列；
     * 少送一帧的典型表现就是「字还在但灰度不对」。 */
    for (i = 0; i < frame_count; ++i) {
        ink_err_t err = ink_hal_lcdc_send(fb4bpp, rect);
        if (err != INK_OK) {
            return err;
        }
        s_stats.frames_sent++;
        err = ink_hal_epd_wait_ready(200u);
        if (err != INK_OK) {
            return err;
        }
    }
    s_stats.refresh_count++;
    s_stats.last_rect = *rect;
    return INK_OK;
}

ink_err_t ink_epd_wait(uint32_t timeout_ms)
{
    return ink_hal_epd_wait_ready(timeout_ms);
}

ink_epd_stats_t ink_epd_stats(void)
{
    return s_stats;
}

void ink_epd_host_reset_stats(void)
{
    ink_mem_set(&s_stats, 0, sizeof(s_stats));
    s_stats.vcom_mv = INK_HW_PANEL_VCOM_MV;
}
