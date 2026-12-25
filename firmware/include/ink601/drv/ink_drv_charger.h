/* ink_drv_charger.h —— 充电（ADR-09）
 *
 * 优先用芯片内置 560 mA 线性充电器（rt_charge_*）。
 * 外置 SGM40561 的中断经 AW9523B（I2C3 0x59）转发，PA27 直读无效 ——
 * INK601 保留该转发路径但不依赖它（不依赖就不会因为扩展芯片失效而失能充电）。
 * 插拔由 PA32（USB 检测）判定。
 *
 * 兼容处理：rt_charge_get_status 返回魔数 0x11000000 时回退
 * rt_charge_get_detect_status（原厂行为，保留以免误判「充电中」）。
 */
#ifndef INK601_DRV_INK_DRV_CHARGER_H
#define INK601_DRV_INK_DRV_CHARGER_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_CHG_IDLE = 0,
    INK_CHG_CHARGING = 1,
    INK_CHG_FULL = 2,
    INK_CHG_FAULT = 3
} ink_chg_state_t;

ink_err_t ink_chg_init(void);
ink_chg_state_t ink_chg_state(void);
/* USB 是否插入（PA32）。 */
bool ink_chg_usb_present(void);
/* 外部充电器中断（经 AW9523B 转发）。不可靠时返回 false，调用方应忽略。 */
bool ink_chg_ext_irq(void);
/* 设置 CC 电流档位。关机前必须写 0x41。 */
ink_err_t ink_chg_set_cc_current(uint8_t code);

/* 主机测试钩子 */
void ink_chg_host_reset(void);
void ink_chg_host_set_usb(bool present);
void ink_chg_host_set_state(ink_chg_state_t st);

#endif /* INK601_DRV_INK_DRV_CHARGER_H */
