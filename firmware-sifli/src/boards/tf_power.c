/*
 * bc_601 TF 卡供电：官方 BSP_TF_Power_Up 的做法是
 *   HAL_PMU_ConfigPeriLdo(16 = PMU_PERI_LDO3_3V3, true, wait=0)
 * 不给这路 LDO 上电时，卡仅靠 SPI 引脚漏电：初始化/CSD 能过，块读必然超时
 * （表现为 /sdcard 挂载失败、USB MSC 读 6s 超时）。INIT_BOARD 早于
 * spi_msd 的 INIT_PREV 初始化，确保首次识别就带电。
 */
#include <rtthread.h>
#include <bf0_hal.h>

static int bc601_tf_power_up(void)
{
    /* 注意：不要在这路 LDO 上做断电再上电——实测会让整个系统挂死（该 LDO 还给别的器件供电）。 */
    if (HAL_PMU_ConfigPeriLdo(PMU_PERI_LDO3_3V3, true, false) != HAL_OK)
        rt_kprintf("[tf] LDO3.3V enable failed\n");
    HAL_PIN_Set_DS0(PAD_PA24, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA25, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA28, 1, 1);
    HAL_PIN_Set_DS0(PAD_PA29, 1, 1);
    rt_kprintf("[tf] PERI_LDO bit16=%d\n", (int)((hwp_pmuc->PERI_LDO >> 16) & 1));
    return 0;
}
INIT_BOARD_EXPORT(bc601_tf_power_up);

/* 保留接口但内部不做断电（断电会挂系统） */
void bc601_tf_power_cycle(void)
{
    HAL_PMU_ConfigPeriLdo(PMU_PERI_LDO3_3V3, true, false);
    rt_thread_mdelay(30);
}
