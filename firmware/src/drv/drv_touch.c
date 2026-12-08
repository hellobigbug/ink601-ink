/* drv_touch.c —— GT6972 触摸（I2C1 0x5D，IRQ = PA26）
 *
 * GT6972 自带手势引擎，固件只需读点坐标。
 * 注意 PA26 不在 AON 唤醒源 0-20 内：standby 下触摸不可唤醒（见 svc_power）。
 */
#include "ink601/drv/ink_drv_touch.h"
#include "ink601/hal/ink_hal.h"

/* GT6972 寄存器（I2C1，7 位地址 0x5D） */
#define GT6972_REG_STATUS 0x814Eu
#define GT6972_REG_POINT1 0x8150u
#define GT6972_REG_POINT2 0x8158u

static ink_touch_frame_t s_injected;
static bool s_has_injected;

ink_err_t ink_touch_init(void)
{
    /* 配置 PA26 为输入 + 下降沿中断。 */
    if (ink_hal_gpio_config(INK_HW_PIN_TOUCH_IRQ, INK_GPIO_INPUT_PULLUP) != INK_OK) {
        return INK_ERR_IO;
    }
    if (ink_hal_gpio_irq(INK_HW_PIN_TOUCH_IRQ, INK_GPIO_IRQ_FALLING, true) != INK_OK) {
        return INK_ERR_IO;
    }
    s_has_injected = false;
    ink_mem_set(&s_injected, 0, sizeof(s_injected));
    return INK_OK;
}

ink_err_t ink_touch_reset(void)
{
    /* 触摸 IC 挂死是墨水屏的经典故障（表现为「点不动」）；
     * 复位走硬件 RESET 脚，由 BSP 提供时序。 */
    return ink_hal_gpio_write(INK_HW_PIN_TOUCH_IRQ, 0u);
}

static void read_point(uint16_t reg, ink_touch_point_t *p)
{
    uint8_t addr[2];
    uint8_t b[6];

    p->down = false;
    p->id = 0u;
    p->x = 0;
    p->y = 0;
    p->pressure = 0u;
    /* GT6972 的寄存器是 16 位地址：先写地址，再读数据。 */
    addr[0] = (uint8_t)(reg >> 8);
    addr[1] = (uint8_t)(reg & 0xFFu);
    if (ink_hal_i2c_write(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_TOUCH, addr, 2u) != INK_OK) {
        return;
    }
    if (ink_hal_i2c_read(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_TOUCH, b, 6u) != INK_OK) {
        return;
    }
    p->id = (uint8_t)(b[0] & 0x0Fu);
    p->down = ((b[0] & 0x80u) != 0u);
    p->x = (int16_t)(((uint16_t)b[2] << 8) | (uint16_t)b[1]);
    p->y = (int16_t)(((uint16_t)b[4] << 8) | (uint16_t)b[3]);
    p->pressure = b[5];
}

ink_err_t ink_touch_read(ink_touch_frame_t *out)
{
    uint8_t addr[2];
    uint8_t status[2];
    uint8_t count;

    if (out == NULL) {
        return INK_ERR_ARG;
    }
    if (s_has_injected) {
        /* 主机测试：直接消费注入的一帧。 */
        *out = s_injected;
        s_has_injected = false;
        return INK_OK;
    }
    out->count = 0u;
    addr[0] = (uint8_t)(GT6972_REG_STATUS >> 8);
    addr[1] = (uint8_t)(GT6972_REG_STATUS & 0xFFu);
    if (ink_hal_i2c_write(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_TOUCH, addr, 2u) != INK_OK) {
        return INK_ERR_IO;
    }
    if (ink_hal_i2c_read(INK_HW_I2C_BUS_TOUCH, INK_HW_I2C_ADDR_TOUCH, status, 2u) != INK_OK) {
        return INK_ERR_IO;
    }
    count = (uint8_t)(status[0] & 0x0Fu);
    if (count > INK_TOUCH_MAX_POINTS) {
        count = INK_TOUCH_MAX_POINTS;
    }
    if (count >= 1u) {
        read_point(GT6972_REG_POINT1, &out->pts[0]);
        out->count = 1u;
    }
    if (count >= 2u) {
        read_point(GT6972_REG_POINT2, &out->pts[1]);
        out->count = 2u;
    }
    return INK_OK;
}

bool ink_touch_is_down(void)
{
    ink_touch_frame_t fr;

    if (ink_touch_read(&fr) != INK_OK) {
        return false;
    }
    return (fr.count > 0u) && fr.pts[0].down;
}

void ink_touch_host_inject(const ink_touch_frame_t *frame)
{
    if (frame == NULL) {
        return;
    }
    s_injected = *frame;
    if (s_injected.count > INK_TOUCH_MAX_POINTS) {
        s_injected.count = INK_TOUCH_MAX_POINTS;
    }
    s_has_injected = true;
}
