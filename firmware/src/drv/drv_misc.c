/* drv_misc.c —— 霍尔 / 电源键 / GPIO 扩展 / PMIC 温度
 *
 * 霍尔 AH8132（PA44）：保护套开合，是 standby 下最自然的唤醒源。
 * 电源键（PA34）：唯一按键。
 * AW9523B（I2C3 0x59）：GPIO 扩展，转发充电器 INT。
 * FP9931（I2C1 0x18）：EPD PMIC，同时提供温度读数（波形温区选择依赖它）。
 */
#include "ink601/drv/ink_drv_misc.h"
#include "ink601/hal/ink_hal.h"

static void (*s_hall_cb)(bool open);
static void (*s_key_cb)(bool long_press);
static bool s_hall_open = true;
static bool s_key_pressed;
static int16_t s_temp_c = 25;

ink_err_t ink_misc_init(void)
{
    if (ink_hal_gpio_config(INK_HW_PIN_HALL, INK_GPIO_INPUT_PULLUP) != INK_OK) {
        return INK_ERR_IO;
    }
    if (ink_hal_gpio_config(INK_HW_PIN_POWER_KEY, INK_GPIO_INPUT_PULLUP) != INK_OK) {
        return INK_ERR_IO;
    }
    if (ink_hal_gpio_irq(INK_HW_PIN_HALL, INK_GPIO_IRQ_BOTH, true) != INK_OK) {
        return INK_ERR_IO;
    }
    if (ink_hal_gpio_irq(INK_HW_PIN_POWER_KEY, INK_GPIO_IRQ_BOTH, true) != INK_OK) {
        return INK_ERR_IO;
    }
    s_hall_cb = NULL;
    s_key_cb = NULL;
    return INK_OK;
}

bool ink_hall_is_open(void)
{
    uint8_t level = 1u;

    if (ink_hal_gpio_read(INK_HW_PIN_HALL, &level) == INK_OK) {
        /* AH8132 开漏输出：霍尔靠近（合盖）拉低。 */
        s_hall_open = (level != 0u);
    }
    if (s_hall_cb != NULL) {
        s_hall_cb(s_hall_open);
    }
    return s_hall_open;
}

void ink_hall_set_callback(void (*cb)(bool open))
{
    s_hall_cb = cb;
}

bool ink_key_power_pressed(void)
{
    uint8_t level = 1u;

    if (ink_hal_gpio_read(INK_HW_PIN_POWER_KEY, &level) == INK_OK) {
        s_key_pressed = (level == 0u); /* 按键按下拉低 */
    }
    return s_key_pressed;
}

void ink_key_set_callback(void (*cb)(bool long_press))
{
    s_key_cb = cb;
}

ink_err_t ink_exp_write(uint8_t pin, uint8_t level)
{
    if (pin >= INK_EXP_PIN_COUNT) {
        return INK_ERR_RANGE;
    }
    /* AW9523B 的输出寄存器按 4 个脚一组，位掩码需要读-改-写。 */
    {
        uint8_t reg = (uint8_t)(0x10u + (pin / 4u));
        uint8_t cur = 0u;
        uint8_t mask = (uint8_t)(1u << (pin % 4u));

        if (ink_hal_i2c_read_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_AW9523B, reg, &cur) != INK_OK) {
            return INK_ERR_IO;
        }
        if (level != 0u) {
            cur = (uint8_t)(cur | mask);
        } else {
            cur = (uint8_t)(cur & (uint8_t)(~mask));
        }
        return ink_hal_i2c_write_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_AW9523B, reg, cur);
    }
}

ink_err_t ink_exp_read(uint8_t pin, uint8_t *level)
{
    uint8_t reg;
    uint8_t cur = 0u;

    if ((pin >= INK_EXP_PIN_COUNT) || (level == NULL)) {
        return INK_ERR_RANGE;
    }
    reg = (uint8_t)(0x20u + (pin / 8u));
    if (ink_hal_i2c_read_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_AW9523B, reg, &cur) != INK_OK) {
        return INK_ERR_IO;
    }
    *level = (uint8_t)((cur >> (pin % 8u)) & 0x1u);
    return INK_OK;
}

ink_err_t ink_pmic_temp(int16_t *out_c)
{
    uint8_t v = 0u;

    if (out_c == NULL) {
        return INK_ERR_ARG;
    }
    /* FP9931 温度寄存器：1 LSB = 1 °C，有符号。 */
    if (ink_hal_i2c_read_reg(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_EPD_PMIC, 0x1Eu, &v) == INK_OK) {
        int16_t t = (int16_t)(int8_t)v;
        if ((t >= -40) && (t <= 125)) {
            s_temp_c = t;
        }
    }
    *out_c = s_temp_c;
    return INK_OK;
}

void ink_misc_host_reset(void)
{
    s_hall_cb = NULL;
    s_key_cb = NULL;
    s_hall_open = true;
    s_key_pressed = false;
    s_temp_c = 25;
}

void ink_misc_host_set_hall(bool open)
{
    s_hall_open = open;
    (void)ink_hal_gpio_write(INK_HW_PIN_HALL, open ? 1u : 0u);
}

void ink_misc_host_set_key(bool pressed)
{
    s_key_pressed = pressed;
    (void)ink_hal_gpio_write(INK_HW_PIN_POWER_KEY, pressed ? 0u : 1u);
}

void ink_misc_host_set_temp(int16_t c)
{
    s_temp_c = c;
    (void)ink_hal_i2c_write_reg(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_EPD_PMIC, 0x1Eu,
                                (uint8_t)(int8_t)c);
}
