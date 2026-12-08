/* drv_frontlight.c —— LM3630A 前光（ADR-08）
 *
 * ch0 = 冷白（寄存器 0x03），ch1 = 暖白（寄存器 0x04），独立控制。
 * PA33 = HWEN：软件关灯必须同时拉低 HWEN，否则 LM3630A 仍有静态电流。
 *
 * 色温映射（纯函数）：
 *   cold = round(255 * (bright/100)^γ * ct/100)
 *   warm = round(255 * (bright/100)^γ * (100-ct)/100)
 * γ 以「十分之一」为单位存 NVM，默认 6（=0.6）。
 */
#include "ink601/drv/ink_drv_frontlight.h"
#include "ink601/hal/ink_hal.h"

static ink_bl_state_t s_state;

/* Q16 定点开方：输入 v_q16（0..65536 表示 0..1），返回 sqrt(v) 的 Q16 表示。
 * 做法：把 v 左移 16 位变成 Q32，再取整数平方根（结果是 Q16）。 */
static uint32_t ink_isqrt_q16(uint32_t v_q16)
{
    uint64_t n = (uint64_t)v_q16 << 16;
    uint64_t res = 0u;
    uint64_t bit = (uint64_t)1u << 32;

    while (bit > n) {
        bit >>= 2;
    }
    while (bit != 0u) {
        if (n >= (res + bit)) {
            n -= (res + bit);
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

/* x^e 的 Q16 定点实现，x ∈ [0,1]，e 为 Q16 小数（0x10000 = 1.0）。
 *
 * 做法：x^e = Π x^(b_i / 2^i)，b_i 是 e 的第 i 个二进制小数位。
 * 所以 base 必须从 x^(1/2) 起步，并且每轮**再开一次方**（x^(1/4)、x^(1/8)…）。
 *
 * 早期实现把 base 初始化成 x 本身并每轮平方，得到的是
 * x^(b_1·1 + b_2·2 + b_3·4 + …) —— 指数被当成了整数，γ=0.6 时算出来是 x^1.19，
 * 亮度 < 100 时结果恒被钳到 0 或 1，前光等于没有 gamma 曲线。
 * 平方换开方是这里唯一正确的递推。 */
uint32_t ink_pow_q16(uint32_t x_q16, uint32_t e_q16)
{
    uint32_t result = 0x10000u; /* 1.0 */
    uint32_t base;
    uint32_t e = e_q16 & 0xFFFFu;
    uint8_t i;

    if (x_q16 == 0u) {
        return (e == 0u) ? 0x10000u : 0u;
    }
    if (x_q16 >= 0x10000u) {
        return 0x10000u; /* x >= 1：结果钳到 1.0 */
    }
    base = ink_isqrt_q16(x_q16); /* x^(1/2) */
    for (i = 0u; i < 16u; ++i) {
        if ((e & 0x8000u) != 0u) {
            result = (uint32_t)(((uint64_t)result * (uint64_t)base) >> 16);
        }
        base = ink_isqrt_q16(base); /* x^(1/2^(i+2)) */
        e <<= 1;
    }
    return result;
}

void ink_bl_map(uint8_t bright, uint8_t ct, uint8_t gamma_tenths, uint8_t curve, uint8_t *out_cold,
                uint8_t *out_warm)
{
    uint32_t lvl_q16;
    uint32_t cold;
    uint32_t warm;
    const uint32_t den = 65536u * 100u;

    if ((out_cold == NULL) || (out_warm == NULL)) {
        return;
    }
    if (bright > INK_BL_BRIGHT_MAX) {
        bright = INK_BL_BRIGHT_MAX;
    }
    if (ct > INK_BL_CT_MAX) {
        ct = INK_BL_CT_MAX;
    }
    if (gamma_tenths < INK_BL_GAMMA_MIN_TENTHS) {
        gamma_tenths = INK_BL_GAMMA_MIN_TENTHS;
    }
    if (gamma_tenths > INK_BL_GAMMA_MAX_TENTHS) {
        gamma_tenths = INK_BL_GAMMA_MAX_TENTHS;
    }

    switch (curve) {
    case INK_BL_CURVE_LINEAR:
        lvl_q16 = ((uint32_t)bright * 65536u) / 100u;
        break;
    case INK_BL_CURVE_PARABOLA: {
        /* 原厂曲线 level*(256-level)/100：低亮度变化过快。
         * 这里按「bright=100 时归一化到 1.0」缩放，峰值在 128 处被钳到 1.0。 */
        uint32_t b = (uint32_t)bright;
        uint32_t v = (b * (256u - b) * 65536u) / 15600u;
        lvl_q16 = (v > 65536u) ? 65536u : v;
        break;
    }
    case INK_BL_CURVE_GAMMA:
    default: {
        uint32_t x_q16 = ((uint32_t)bright * 65536u) / 100u;
        uint32_t e_q16 = ((uint32_t)gamma_tenths * 65536u) / 10u;
        lvl_q16 = ink_pow_q16(x_q16, e_q16);
        break;
    }
    }

    /* 四舍五入到 0..255：cold/warm 之和不必等于 255（色温两端会有一侧为 0）。 */
    cold = (uint32_t)((((uint64_t)lvl_q16 * 255u * (uint32_t)ct) + (den / 2u)) / den);
    warm = (uint32_t)((((uint64_t)lvl_q16 * 255u * (100u - (uint32_t)ct)) + (den / 2u)) / den);
    if (cold > INK_HW_BL_LEVEL_MAX) {
        cold = INK_HW_BL_LEVEL_MAX;
    }
    if (warm > INK_HW_BL_LEVEL_MAX) {
        warm = INK_HW_BL_LEVEL_MAX;
    }
    *out_cold = (uint8_t)cold;
    *out_warm = (uint8_t)warm;
}

ink_err_t ink_bl_init(void)
{
    ink_mem_set(&s_state, 0, sizeof(s_state));
    s_state.gamma_tenths = INK_BL_GAMMA_DEFAULT_TENTHS;
    s_state.curve = (uint8_t)INK_BL_CURVE_GAMMA;
    /* HWEN 拉低：上电默认不开灯。 */
    return ink_hal_gpio_config(INK_HW_PIN_FL_HWEN, INK_GPIO_OUTPUT);
}

ink_err_t ink_bl_enable(bool on)
{
    ink_err_t err = ink_hal_gpio_write(INK_HW_PIN_FL_HWEN, on ? 1u : 0u);

    if (err == INK_OK) {
        s_state.enabled = on;
        if (!on) {
            /* 关灯必须同时把两路 PWM 清零，否则 HWEN 拉低前会闪一下。 */
            (void)ink_hal_i2c_write_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_LM3630A,
                                        INK_HW_BL_REG_CH0, 0u);
            (void)ink_hal_i2c_write_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_LM3630A,
                                        INK_HW_BL_REG_CH1, 0u);
        }
    }
    return err;
}

ink_err_t ink_bl_set_raw(uint8_t cold, uint8_t warm)
{
    ink_err_t err;

    err = ink_hal_i2c_write_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_LM3630A, INK_HW_BL_REG_CH0,
                                cold);
    if (err != INK_OK) {
        return err;
    }
    err = ink_hal_i2c_write_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_LM3630A, INK_HW_BL_REG_CH1,
                                warm);
    if (err == INK_OK) {
        s_state.cold = cold;
        s_state.warm = warm;
    }
    return err;
}

ink_err_t ink_bl_apply(const ink_bl_state_t *st)
{
    uint8_t cold = 0u;
    uint8_t warm = 0u;

    if (st == NULL) {
        return INK_ERR_ARG;
    }
    ink_bl_map(st->bright, st->ct, st->gamma_tenths, st->curve, &cold, &warm);
    if (ink_bl_enable(st->enabled) != INK_OK) {
        return INK_ERR_IO;
    }
    if (st->enabled) {
        return ink_bl_set_raw(cold, warm);
    }
    return INK_OK;
}

ink_err_t ink_bl_get(ink_bl_state_t *out)
{
    if (out == NULL) {
        return INK_ERR_ARG;
    }
    *out = s_state;
    return INK_OK;
}

void ink_bl_host_reset(void)
{
    ink_mem_set(&s_state, 0, sizeof(s_state));
    s_state.gamma_tenths = INK_BL_GAMMA_DEFAULT_TENTHS;
    s_state.curve = (uint8_t)INK_BL_CURVE_GAMMA;
}

uint8_t ink_bl_host_reg(uint8_t reg)
{
    return ink_hal_host_i2c_get_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_LM3630A, reg);
}
