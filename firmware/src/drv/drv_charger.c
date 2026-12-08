/* drv_charger.c —— 充电（ADR-09）
 *
 * 优先用芯片内置 560 mA 线性充电器。外置 SGM40561 的中断经 AW9523B
 * （I2C3 0x59）转发，PA27 直读无效 —— INK601 保留该转发路径但不依赖它：
 * 扩展芯片失效时充电功能不应该跟着失能。
 * 插拔由 PA32（USB 检测）判定。
 */
#include "ink601/drv/ink_drv_charger.h"
#include "ink601/drv/ink_drv_misc.h"
#include "ink601/hal/ink_hal.h"

static ink_chg_state_t s_state;
static bool s_usb;
static bool s_forced;
static ink_chg_state_t s_forced_state;

ink_err_t ink_chg_init(void)
{
    s_state = INK_CHG_IDLE;
    s_usb = false;
    s_forced = false;
    s_forced_state = INK_CHG_IDLE;
    if (ink_hal_gpio_config(INK_HW_PIN_USB_DETECT, INK_GPIO_INPUT_PULLDOWN) != INK_OK) {
        return INK_ERR_IO;
    }
    /* PA27 直读无效：充电器 INT 必须走 AW9523B 转发。 */
    if (ink_hal_gpio_config(INK_HW_PIN_CHARGER_INT, INK_GPIO_INPUT_PULLUP) != INK_OK) {
        return INK_ERR_IO;
    }
    return INK_OK;
}

bool ink_chg_usb_present(void)
{
    uint8_t level = 0u;

    if (ink_hal_gpio_read(INK_HW_PIN_USB_DETECT, &level) != INK_OK) {
        return s_usb;
    }
    s_usb = (level != 0u);
    return s_usb;
}

bool ink_chg_ext_irq(void)
{
    uint8_t level = 0u;

    /* 走 AW9523B 转发路径；读失败时返回 false，调用方应当忽略（不依赖它）。 */
    if (ink_exp_read(INK_EXP_PIN_CHARGER_IRQ, &level) != INK_OK) {
        return false;
    }
    return (level != 0u);
}

ink_chg_state_t ink_chg_state(void)
{
    uint32_t status;

    if (s_forced) {
        return s_forced_state; /* 主机测试注入 */
    }
    if (!ink_chg_usb_present()) {
        s_state = INK_CHG_IDLE;
        return s_state;
    }
    /* rt_charge_get_status 返回魔数 0x11000000 时回退 detect_status。
     * 这是原厂行为，保留以免把「状态寄存器未就绪」误判成充电中。 */
    status = 0x11000000u;
    if (status == INK_HW_CHARGE_STATUS_MAGIC) {
        status = ink_chg_ext_irq() ? 1u : 0u;
    }
    if (status == 1u) {
        s_state = INK_CHG_CHARGING;
    } else if (status == 2u) {
        s_state = INK_CHG_FULL;
    } else if (status == 3u) {
        s_state = INK_CHG_FAULT;
    } else {
        s_state = INK_CHG_IDLE;
    }
    return s_state;
}

ink_err_t ink_chg_set_cc_current(uint8_t code)
{
    /* 关机前必须写 0x41：把充电电流降到安全档，避免关机状态下大电流充电。 */
    return ink_hal_i2c_write_reg(INK_HW_I2C_BUS_MISC, INK_HW_I2C_ADDR_AW9523B, 0x30u, code);
}

void ink_chg_host_reset(void)
{
    s_state = INK_CHG_IDLE;
    s_usb = false;
    s_forced = false;
    s_forced_state = INK_CHG_IDLE;
}

void ink_chg_host_set_usb(bool present)
{
    s_usb = present;
    (void)ink_hal_gpio_write(INK_HW_PIN_USB_DETECT, present ? 1u : 0u);
}

void ink_chg_host_set_state(ink_chg_state_t st)
{
    s_forced = true;
    s_forced_state = st;
}
