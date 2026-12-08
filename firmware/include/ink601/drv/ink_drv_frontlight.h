/* ink_drv_frontlight.h —— LM3630A 前光（ADR-08）
 *
 * ch0 = 冷白（寄存器 0x03），ch1 = 暖白（寄存器 0x04），独立控制。
 * PA33 = HWEN（硬件使能），软件关灯必须同时拉低 HWEN，否则 LM3630A 仍有静态电流。
 *
 * 色温映射（纯函数，可单测）：
 *   cold = round(255 * (bright/100)^γ * ct/100)
 *   warm = round(255 * (bright/100)^γ * (100-ct)/100)
 *   γ 默认 0.6，以「十分之一」为单位存 NVM。
 * 原厂曲线 level*(256-level)/100 是抛物线，低亮度变化过快；这里默认 gamma，
 * 同时保留「线性 / 抛物线」两档可选。
 */
#ifndef INK601_DRV_INK_DRV_FRONTLIGHT_H
#define INK601_DRV_INK_DRV_FRONTLIGHT_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_BL_CURVE_GAMMA = 0,
    INK_BL_CURVE_LINEAR = 1,
    INK_BL_CURVE_PARABOLA = 2 /* 原厂抛物线，仅为兼容旧观感保留 */
} ink_bl_curve_t;

typedef struct {
    uint8_t cold;
    uint8_t warm;
    uint8_t bright;       /* 0..100 */
    uint8_t ct;           /* 0..100，0=全暖 100=全冷 */
    uint8_t gamma_tenths; /* 2..15，默认 6 */
    uint8_t curve;
    bool enabled;
} ink_bl_state_t;

/* 纯函数：亮度 + 色温 + 曲线 → 两通道 0..255。 */
void ink_bl_map(uint8_t bright, uint8_t ct, uint8_t gamma_tenths, uint8_t curve, uint8_t *out_cold,
                uint8_t *out_warm);

/* 纯函数：Q16 定点幂 x^e，x/e 均为 Q16。用于 gamma 曲线（无 math.h）。 */
uint32_t ink_pow_q16(uint32_t x_q16, uint32_t e_q16);

ink_err_t ink_bl_init(void);
ink_err_t ink_bl_enable(bool on);
/* 直接写两通道原始值。 */
ink_err_t ink_bl_set_raw(uint8_t cold, uint8_t warm);
/* 按当前设置（亮度/色温/曲线）刷新硬件。 */
ink_err_t ink_bl_apply(const ink_bl_state_t *st);
ink_err_t ink_bl_get(ink_bl_state_t *out);

/* 主机测试钩子 */
void ink_bl_host_reset(void);
uint8_t ink_bl_host_reg(uint8_t reg);

#endif /* INK601_DRV_INK_DRV_FRONTLIGHT_H */
