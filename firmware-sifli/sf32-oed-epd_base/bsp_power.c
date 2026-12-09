/*
 * sf32-oed-epd_base —— 板级电源钩子
 *
 * 取自 bc-601_v10 原厂固件反汇编（reversing/sdk__customer__boards），
 * 只保留 OED-EPD 系列（V1.1 / V1.2 / BC-601）共用的部分。
 */
#include "bsp_board.h"

void BSP_GPIO_Set(int pin, int val, int is_porta)
{
    GPIO_TypeDef *gpio = (is_porta) ? hwp_gpio1 : hwp_gpio2;
    GPIO_InitTypeDef GPIO_InitStruct;

    GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT;
    GPIO_InitStruct.Pin = pin;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(gpio, &GPIO_InitStruct);

    HAL_GPIO_WritePin(gpio, pin, (GPIO_PinState)val);
}

/* BC-601：MPI2（NAND）由独立电源脚控制，反汇编里是 BSP_GPIO_Set(16,1,0)，
 * 即 GPIO2（PA 端口之外那组）的 pin16。 */
#define MPI2_POWER_PIN  (16)

__WEAK void BSP_PowerDownCustom(int coreid, bool is_deep_sleep)
{
    (void)coreid; (void)is_deep_sleep;
    BSP_GPIO_Set(MPI2_POWER_PIN, 0, 1);
}

__WEAK void BSP_PowerUpCustom(bool is_deep_sleep)
{
    (void)is_deep_sleep;
    BSP_GPIO_Set(MPI2_POWER_PIN, 1, 1);
}

void BSP_Power_Up(bool is_deep_sleep)
{
    BSP_PowerUpCustom(is_deep_sleep);
}

void BSP_IO_Power_Down(int coreid, bool is_deep_sleep)
{
    BSP_PowerDownCustom(coreid, is_deep_sleep);
}

/* 历史命名：早期代码里直接调 PowerDownCustom() 做整板掉电。
 * 现在等价于 BSP_PowerDownCustom(0, true)。 */
void PowerDownCustom(void)
{
    BSP_PowerDownCustom(0, true);
}
