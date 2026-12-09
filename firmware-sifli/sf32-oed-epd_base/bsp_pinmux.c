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

/* ---- TF 卡（SPI1）：PAD_PA24..PA29 ---- */
void BSP_TF_Pinmux(int enable)
{
    if (!enable)
    {
        return;
    }
    HAL_PIN_Set_DS0(PAD_PA24, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA25, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA28, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA29, 1, 1);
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
