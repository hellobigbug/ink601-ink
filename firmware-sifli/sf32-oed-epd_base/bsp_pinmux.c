/*
 * sf32-oed-epd_base —— 引脚复用
 *
 * 引脚编号取自 bc-601_v10 原厂固件反汇编（reversing/sdk__customer__boards/disasm/
 * bsp_pinmux.asm）。ASM 里 HAL_PIN_Set(pad, func, pull, 1) 的前两个参数一一对应，
 * 这里按原顺序重写。
 *
 * 注意：LCD / 触摸的引脚由 boards/display_dbi 与 boards/touch 自己按屏型号配置，
 * 本文件只负责「板级固定」的那部分：TF 卡、CH340 串口、按键。
 */
#include "bsp_board.h"

/* ---- TF 卡（SDMMC/SPI）：PA38/PA39/PA42/PA43 ----
 * 反汇编里是 HAL_PIN_Set(38,0x149,0,1) 这一组：
 *   pad 38 -> func 0x149, pad 39 -> 0x148, pad 42 -> 0x146, pad 43 -> 0x147
 * 随后对同四脚调 HAL_PIN_Set_DS0(pin,1,1) 加强驱动。 */
void BSP_TF_Pinmux(int enable)
{
    if (!enable)
    {
        return;
    }
    HAL_PIN_Set(PAD_PA38, SD1_CLK,  PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA39, SD1_CMD,  PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA42, SD1_DIO0, PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_PA43, SD1_DIO1, PIN_NOPULL, 1);

    HAL_PIN_Set_DS0(PAD_PA38, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA39, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA42, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA43, 1, 1);
}

/* ---- CH340 下载串口：PA32/PA33 复用成 USART2 ---- */
void BSP_CH340_UART_pinmux_config(int on)
{
    if (on)
    {
        HAL_PIN_Set(PAD_PA32, USART2_TXD, PIN_PULLUP, 1);
        HAL_PIN_Set(PAD_PA33, USART2_RXD, PIN_PULLUP, 1);
    }
    else
    {
        HAL_PIN_Set(PAD_PA32, GPIO_A32, PIN_NOPULL, 1);
        HAL_PIN_Set(PAD_PA33, GPIO_A33, PIN_NOPULL, 1);
    }
}

/* ---- 板级总入口（HAL_MspInit 里调用）---- */
void BSP_PIN_Init(void)
{
    BSP_TF_Pinmux(1);
}
