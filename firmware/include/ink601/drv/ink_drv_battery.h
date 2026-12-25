/* ink_drv_battery.h —— 电池计量（ADR-09）
 *
 * 纯 ADC（GPADC1 CH7）+ 101 项放电曲线表 {percent, voltage_mV} + 线性插值。
 * 采样：3 次采样 + 8 点滑动平均 + 500 ms 日志节流（原厂只有 3 次采样、无平均）。
 * 阈值带滞回：关机 3479 mV（回差 60）、低电 3655 mV（回差 80）、满电 4158 mV。
 */
#ifndef INK601_DRV_INK_DRV_BATTERY_H
#define INK601_DRV_INK_DRV_BATTERY_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_BATT_NORMAL = 0,
    INK_BATT_LOW = 1,     /* 低电警告 */
    INK_BATT_SHUTDOWN = 2 /* 即将关机 */
} ink_batt_level_t;

/* 101 项曲线表（下标 = percent，值为 mV），只读。 */
extern const uint16_t g_ink_batt_curve_mv[INK_BATT_CURVE_LEN];

/* 纯函数：mV → 百分比（0..100），表外钳位。
 * 内部先插值到 0.1% 精度再取整，避免把「1% 一格」直接当成台阶。 */
uint8_t ink_batt_percent_from_mv(uint16_t mv);
/* 纯函数：mV → 0.1% 精度（0..1000），表内线性插值。 */
uint16_t ink_batt_percent_x10_from_mv(uint16_t mv);

/* 纯函数：百分比 → mV（查表，不插值）。 */
uint16_t ink_batt_mv_from_percent(uint8_t percent);

/* 纯函数：带滞回的电量等级。prev 是上一次的等级，避免阈值附近来回抖动。 */
ink_batt_level_t ink_batt_level(uint16_t mv, ink_batt_level_t prev);

ink_err_t ink_batt_init(void);
/* 3 次采样取中值 + 8 点滑动平均。 */
ink_err_t ink_batt_sample(uint16_t *out_mv);
uint16_t ink_batt_last_mv(void);
uint8_t ink_batt_percent(void);
ink_batt_level_t ink_batt_level_now(void);

/* 500 ms 节流：距上次日志超过阈值才返回 true。 */
bool ink_batt_should_log(uint32_t now_ms);

/* 主机测试钩子 */
void ink_batt_host_reset(void);

#endif /* INK601_DRV_INK_DRV_BATTERY_H */
