/*
 * sf32-oed-epd_base —— LCD / 触摸电源与复位
 *
 * BC-601 没有独立 TCON，EPD 的电源由 FP9931（I2C1 0x18）与 AW9523B（I2C3 0x59）
 * 控制，具体时序在 sf32-oed-epd_bc601/bc601_epd_power.c 里。这里只留空实现，
 * 保证 display_dbi / touch 驱动里的通用调用不会链接失败。
 */
#include "bsp_board.h"

__WEAK void BSP_LCD_PowerUp(void)   {}
__WEAK void BSP_LCD_PowerDown(void) {}
__WEAK void BSP_LCD_Reset(uint8_t v) { (void)v; }
__WEAK void BSP_LCD_GMODE_Set(uint8_t v) { (void)v; }

__WEAK void BSP_TP_PowerUp(void)   {}
__WEAK void BSP_TP_PowerDown(void) {}
__WEAK void BSP_TP_Reset(uint8_t v) { (void)v; }

__WEAK void BSP_PIN_LCD(void) {}
__WEAK void BSP_PIN_Touch(void) {}
__WEAK void BSP_PIN_TP_Power_Down(void) {}

/* TF 卡电源：BC-601 用 GPIO1 pin16（见 bsp_power.c），这里只保留兼容入口 */
__WEAK void BSP_TF_Power_Up(void)   {}
__WEAK void BSP_TF_Power_Down(void) {}
