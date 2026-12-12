/*
 * SPDX-FileCopyrightText: 2019-2022 SiFli Technologies(Nanjing) Co., Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "bsp_board.h"
extern void BSP_GPIO_Set(int pin, int val, int is_porta);
/***************************LCD ***********************************/
extern void BSP_PIN_LCD(void);

#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
/* bc_601 hardware (official firmware reverse engineering):
 *   - EPD driven via LCDC1 8080 8-bit bus: WR/DC/DIO0..DIO7
 *   - I2C1 (PA10/PA11) is shared by GT6972 touch and FP9931 PMIC
 *   - touch INT = PA26, touch reset/power via AW9523B (epd_tps.c)
 *   - 5 auxiliary control pads are GPIO outputs driven low
 */
extern void BSP_PIN_Touch(void);

static void epd_ctrl_gpio_init(void)
{
    static const int pads[] = {PAD_PA09, PAD_PA05, PAD_PA00, PAD_PA01, PAD_PA03};
    GPIO_InitTypeDef cfg;
    int i;

    HAL_RCC_EnableModule(RCC_MOD_GPIO1);

    for (i = 0; i < (int)(sizeof(pads) / sizeof(pads[0])); i++)
    {
        pin_function gpio_func = (pin_function)(GPIO_A0 + (pads[i] - PAD_PA00));
        HAL_PIN_Set(pads[i], gpio_func, PIN_NOPULL, 1);

        cfg.Pin   = (uint16_t)(pads[i] - PAD_PA00);   /* 本 HAL 用引脚号，不是位掩码 */
        cfg.Mode  = GPIO_MODE_OUTPUT;
        cfg.Pull  = GPIO_PULLDOWN;
        HAL_GPIO_Init(hwp_gpio1, &cfg);
        HAL_GPIO_WritePin(hwp_gpio1, cfg.Pin, GPIO_PIN_RESET);
    }
}

void BSP_LCD_Reset(uint8_t high1_low0)
{
    /* EPD panel has no dedicated reset pin; power sequencing is in epd_tps.c */
    (void)high1_low0;
}
void BSP_LCD_PowerDown(void)
{
    /* handled by epd_tps.c */
}
void BSP_LCD_PowerUp(void)
{
    /* LCDC1 8080 8-bit bus to the EPD (official bc_601 pads/functions) */
    HAL_PIN_Set(PAD_PA04, LCDC1_8080_WR,   PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA06, LCDC1_8080_DC,   PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA07, LCDC1_8080_DIO0, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA08, LCDC1_8080_DIO1, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA37, LCDC1_8080_DIO2, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA39, LCDC1_8080_DIO3, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA40, LCDC1_8080_DIO4, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA41, LCDC1_8080_DIO5, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA42, LCDC1_8080_DIO6, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA43, LCDC1_8080_DIO7, PIN_NOPULL, 1);

    /* shared I2C1 for touch + PMIC */
    HAL_PIN_Set(PAD_PA10, I2C1_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA11, I2C1_SDA, PIN_PULLUP, 1);

    epd_ctrl_gpio_init();
}
void BSP_LCD_GMODE_Set(uint8_t level)
{
    /* 8080 EPD has no TCON gate-mode pin */
    (void)level;
}

/***************************Touch ***********************************/
/* bc_601 触摸电源由显示驱动（FP9931/AW9523B，display_dbi/epd_tps.c）统管；
 * 触摸功能启用（TOUCHD）时再在此接入。当前为占位。 */
extern void BSP_PIN_Touch(void);
void BSP_TP_PowerUp(void)
{
    BSP_PIN_Touch();
}
void BSP_TP_PowerDown(void)
{
}
void BSP_TP_Reset(uint8_t high1_low0)
{
    (void)high1_low0;
}

#else /* !LCD_USING_EPD_OPM060DA: v12 并行 EPD 板 */

void BSP_LCD_Reset(uint8_t high1_low0)
{
}
void BSP_LCD_PowerDown(void)
{

    HAL_PIN_Set(PAD_PA00 + EPD_D0,    GPIO_A0 + EPD_D0,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D1,    GPIO_A0 + EPD_D1,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D2,    GPIO_A0 + EPD_D2,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D3,    GPIO_A0 + EPD_D3,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D4,    GPIO_A0 + EPD_D4,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D5,    GPIO_A0 + EPD_D5,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D6,    GPIO_A0 + EPD_D6,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_D7,    GPIO_A0 + EPD_D7,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_LE,    GPIO_A0 + EPD_LE,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_OE,    GPIO_A0 + EPD_OE,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_CLK,    GPIO_A0 + EPD_CLK,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_SPH,    GPIO_A0 + EPD_SPH,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_STV,    GPIO_A0 + EPD_STV,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_CPV,    GPIO_A0 + EPD_CPV,    PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + EPD_GMODE,    GPIO_A0 + EPD_GMODE,    PIN_PULLDOWN, 1);
}
void BSP_LCD_PowerUp(void)
{

    BSP_PIN_LCD();


}
/***************************Touch ***********************************/
extern void BSP_PIN_Touch(void);

void BSP_TP_PowerUp(void)
{
    BSP_GPIO_Set(32, 1, 1); // TP Power
    BSP_GPIO_Set(TOUCH_IRQ_PIN, 1, 1);
    BSP_GPIO_Set(TOUCH_RESET_PIN, 1, 1);
    HAL_PIN_Set(PAD_PA32, GPIO_A32, PIN_PULLUP, 1);   /* SENSOR_SDA */
    HAL_PIN_Set(PAD_PA00 + TOUCH_IRQ_PIN, GPIO_A0 + TOUCH_IRQ_PIN, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA00 + TOUCH_RESET_PIN, GPIO_A0 + TOUCH_RESET_PIN, PIN_NOPULL, 1);

}
void BSP_TP_PowerDown(void)
{
    //TODO: Setup TP power down pin
    BSP_GPIO_Set(32, 0, 1); // TP Power
    BSP_GPIO_Set(TOUCH_IRQ_PIN, 0, 1);
    BSP_GPIO_Set(TOUCH_RESET_PIN, 0, 1);
    HAL_PIN_Set(PAD_PA32, GPIO_A32, PIN_PULLDOWN, 1);   /* SENSOR_SDA */
    HAL_PIN_Set(PAD_PA00 + TOUCH_IRQ_PIN, GPIO_A0 + TOUCH_IRQ_PIN, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA00 + TOUCH_RESET_PIN, GPIO_A0 + TOUCH_RESET_PIN, PIN_PULLDOWN, 1);



}
void BSP_TP_Reset(uint8_t high1_low0)
{
    BSP_GPIO_Set(TOUCH_RESET_PIN, high1_low0, 1);
}
#endif /* LCD_USING_EPD_OPM060DA */

void SD_card_power_off()
{
    HAL_PIN_Set(PAD_PA24, GPIO_A24, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA25, GPIO_A25, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA28, GPIO_A28, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA29, GPIO_A29, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_PA27, GPIO_A27, PIN_PULLDOWN, 1);
}
void SD_card_power_on()
{

    HAL_PIN_Set(PAD_PA24, SPI1_DIO, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA25, SPI1_DI,  PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA28, SPI1_CLK, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA29, SPI1_CS,  PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA27, GPIO_A27, PIN_PULLUP, 1);/*card detect pin*/
}
