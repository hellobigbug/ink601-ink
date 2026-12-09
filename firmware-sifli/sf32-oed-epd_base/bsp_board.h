/*
 * sf32-oed-epd_base —— 板级公共 API
 *
 * 堆边界、时钟配置入口、以及各板共用的电源/复位钩子。
 */
#ifndef __BSP_BOARD_H__
#define __BSP_BOARD_H__

#include "rtconfig.h"
#include "drv_io.h"
#include "bf0_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined ( __GNUC__ )
extern int __bss_end;
#define HEAP_BEGIN      ((void *)&__bss_end)
#endif

#ifdef SOC_BF0_HCPU
#ifndef HEAP_END
#define HEAP_END       (HCPU_RAM_DATA_START_ADDR + HCPU_RAM_DATA_SIZE)
#endif
#else
#ifndef HEAP_END
#define HEAP_END       (LCPU_RAM_DATA_START_ADDR + LCPU_RAM_DATA_SIZE)
#endif
#endif

void SystemClock_Config(void);

/* 板级公共钩子：各板在自己的 SConscript 里覆盖实现 */
void BSP_GPIO_Set(int pin, int val, int is_porta);
void BSP_Power_Up(bool is_deep_sleep);
void BSP_PowerDownCustom(int coreid, bool is_deep_sleep);
void BSP_PowerUpCustom(bool is_deep_sleep);
void BSP_IO_Power_Down(int coreid, bool is_deep_sleep);

void BSP_PIN_Init(void);
void BSP_PIN_LCD(void);
void BSP_PIN_Touch(void);
void BSP_PIN_TP_Power_Down(void);
void BSP_TF_Pinmux(int enable);

void BSP_LCD_PowerUp(void);
void BSP_LCD_PowerDown(void);
void BSP_LCD_Reset(uint8_t v);
void BSP_LCD_GMODE_Set(uint8_t v);
void BSP_TP_PowerUp(void);
void BSP_TP_PowerDown(void);
void BSP_TP_Reset(uint8_t v);

void BSP_TF_Power_Up(void);
void BSP_TF_Power_Down(void);

void BSP_System_Config(void);
void BSP_IO_Init(void);

uint16_t BSP_GetFlash1DIV(void);
uint16_t BSP_GetFlash2DIV(void);
void BSP_SetFlash1DIV(uint16_t div);
void BSP_SetFlash2DIV(uint16_t div);
uint32_t BSP_GetOtpBase(void);

#ifdef __cplusplus
}
#endif

#endif /* __BSP_BOARD_H__ */
