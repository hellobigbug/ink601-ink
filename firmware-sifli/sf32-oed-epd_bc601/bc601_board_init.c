/* bc601_board_init.c — 带阶段标记的 rt_hw_board_init（覆盖 SDK 的 RT_WEAK 版本）
 *
 * 目的：精确定位自研固件启动卡在哪一步。
 * 手段：每完成一步就往 RTC 备份寄存器 BKP7R(0x500cb04c) 写阶段码。BKP 跨复位保持、
 *       不依赖 UART。刷回官方固件后用 msh 读：regop unlock 0000 ; regop read 500cb04c 1
 *
 * 阶段码（最后读到的就是卡死前最后完成的那一步，卡在它的下一步）：
 *   B1  进入 rt_hw_board_init
 *   B2  I-Cache / D-Cache 开启
 *   B3  HAL_Init 完成（内含 HAL_PreInit → 时钟/DLL2/PSRAM 初始化，最可疑）
 *   B4  SystemClock_Config + systick 完成
 *   B5  heap 初始化完成
 *   B6  rt_hw_pin_init 完成
 *   B7  rt_hw_usart_init 完成（此后 console 应可用）
 *   B8  rt_hw_board_init 全部完成（接下来进内核调度 → main）
 *
 * 内容与 SDK drv_common.c 的 rt_hw_board_init 一致，只加了标记。
 * 注意：本文件在板目录下会被 bootloader 子工程一起 glob，bootloader 无 RT-Thread，
 *       所以用 BSP_USING_RTTHREAD 守卫整段排除（这是 rtconfig.h 里的真实开关，
 *       RT_USING_RTTHREAD 不存在；BSP_USING_RTTHREAD 不以 -D 传入，必须先 include rtconfig.h）。
 */
#include <rtconfig.h>

#if defined(BSP_USING_RTTHREAD) && !defined(CFG_BOOTROM) && !defined(CFG_BOOTLOADER)

#include <rtthread.h>
#include "board.h"
#ifdef RT_USING_PIN
#include "drv_gpio.h"
#endif
#ifdef RT_USING_SERIAL
#include "drv_usart.h"
#endif

#define BC_BKP7R (*(volatile uint32_t *)0x500cb04Cu)
#define BC_MARK(n) do { BC_BKP7R = 0xBC610000u | (n); } while (0)

void rt_hw_board_init(void)
{
    BC_MARK(1);
    rt_hw_preboard_init();

#ifdef SCB_EnableICache
    SCB_EnableICache();
#endif
#ifdef SCB_EnableDCache
    SCB_EnableDCache();
#endif
    BC_MARK(2);

#ifndef SOC_BF0_ACPU
    HAL_Init();
#endif
    BC_MARK(3);

    SystemClock_Config();
    rt_hw_systick_init();
    BC_MARK(4);

#ifdef RT_USING_WDT
    {
        extern void rt_hw_watchdog_init(void);
        rt_hw_watchdog_init();
#if defined(SOLUTION_USING_DEVELOPER_MODE)
        extern void service_watchdog_enable_set(uint8_t enable);
        service_watchdog_enable_set(0);
#endif
    }
#endif

#if defined(RT_USING_HEAP)
#if defined(SOLUTION) && !defined(DFU_OTA_MANAGER)
    {
        extern int app_memheap_init(void);
        app_memheap_init();
    }
#else
    rt_system_heap_init((void *)HEAP_BEGIN, (void *)HEAP_END);
#endif
#endif
    BC_MARK(5);

#ifdef RT_USING_PIN
    rt_hw_pin_init();
#endif
    BC_MARK(6);

#ifdef RT_USING_SERIAL
    rt_hw_usart_init();
#endif
    BC_MARK(7);

#ifdef RT_USING_CONSOLE
    rt_console_set_device(RT_CONSOLE_DEVICE_NAME);
#ifdef BC601_EARLY_DEBUG
    {
        extern void bc_early_mark(const char *);
        extern rt_device_t rt_console_get_device(void);
        rt_device_t u = rt_device_find(RT_CONSOLE_DEVICE_NAME);
        *(volatile uint32_t *)0x500cb050u = (uint32_t)u;                        /* BKP8R: uart1 设备指针 */
        *(volatile uint32_t *)0x500cb054u = (uint32_t)rt_console_get_device();  /* BKP9R: 当前控制台设备 */
        bc_early_mark("[P8]");   /* console 设置后 */
    }
#endif
#endif

    /* Board underlying hardware initialization (与 SDK drv_common.c 一致，不可省略：
     * 所有 INIT_BOARD_EXPORT 级驱动都靠它初始化，如 drv_lcd 注册 "lcd" 设备) */
#ifdef RT_USING_COMPONENTS_INIT
    rt_components_board_init();
#endif

    BC_MARK(8);
}

#endif /* BSP_USING_RTTHREAD && !CFG_BOOTROM && !CFG_BOOTLOADER */
