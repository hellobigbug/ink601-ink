/* ink_drv_misc.h —— 霍尔 / 电源键 / GPIO 扩展 / PMIC 温度
 *
 * 霍尔 AH8132（PA44）：保护套开合，是 standby 下唯一「自然」的唤醒源。
 * 电源键（PA34）：唯一按键，短按 = 刷新/唤醒，长按 = 关机菜单。
 * AW9523B（I2C3 0x59）：GPIO 扩展，转发充电器 INT。
 * FP9931（I2C1 0x18）：EPD PMIC，同时提供温度读数。
 */
#ifndef INK601_DRV_INK_DRV_MISC_H
#define INK601_DRV_INK_DRV_MISC_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

/* AW9523B 扩展脚编号 */
#define INK_EXP_PIN_CHARGER_IRQ 0u
#define INK_EXP_PIN_LED 1u
#define INK_EXP_PIN_COUNT 16u

ink_err_t ink_misc_init(void);

/* 霍尔：true = 保护套打开（屏幕应亮）。 */
bool ink_hall_is_open(void);
void ink_hall_set_callback(void (*cb)(bool open));

/* 电源键 */
bool ink_key_power_pressed(void);
void ink_key_set_callback(void (*cb)(bool long_press));

/* GPIO 扩展 */
ink_err_t ink_exp_write(uint8_t pin, uint8_t level);
ink_err_t ink_exp_read(uint8_t pin, uint8_t *level);

/* FP9931 温度（°C）。 */
ink_err_t ink_pmic_temp(int16_t *out_c);

/* 主机测试钩子 */
void ink_misc_host_reset(void);
void ink_misc_host_set_hall(bool open);
void ink_misc_host_set_key(bool pressed);
void ink_misc_host_set_temp(int16_t c);

#endif /* INK601_DRV_INK_DRV_MISC_H */
