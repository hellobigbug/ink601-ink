/*
 * SPDX-FileCopyrightText: 2019-2022 SiFli Technologies(Nanjing) Co., Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <rtthread.h>
#include "board.h"
#include "gt967.h"
#include "drv_touch.h"

/* 面板坐标范围：本方案不走 SDK LCD 驱动，Kconfig 不给这两个宏 */
#ifndef LCD_HOR_RES_MAX
#define LCD_HOR_RES_MAX  758
#endif
#ifndef LCD_VER_RES_MAX
#define LCD_VER_RES_MAX  1032
#endif

/* Define -------------------------------------------------------------------*/

#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
/* bc_601: RT i2c 传输层不可用，改用电源驱动里的手工模式 I2C1 */
void bc601_touch_bus_init(void);
int bc601_touch_write16(uint8_t addr, uint16_t reg, const uint8_t *buf, int len);
int bc601_touch_read16(uint8_t addr, uint16_t reg, uint8_t *buf, int len);
void epd_touch_power_on(void);
void epd_touch_reset(int level);
#endif

#define DBG_LEVEL         DBG_INFO // DBG_ERROR  // 
#define LOG_TAG              "drv.gt967"
#include <drv_log.h>
#define TP_DEV_ADDR_DEFAULT     (0x5D)
#define TP_DEV_ADDR_ALTERNATE   (0x14)   /* 52 固定使用 0x14；57 根据复位/INT 时序在 0x5D 与 0x14 间选择 */
#define TP_TD_STATUS            (0x814e)
#define TP_P1_XL                (0x8150)
#define TP_P1_XH                (0x8151)
#define TP_P1_YL                (0x8152)
#define TP_P1_YH                (0x8153)

#define TP_ID_CONTROL           (0x8040)

// rotate to left with 90, 180, 270
// rotate to left with 360 for mirror
//#define TP_ROTATE_LEFT                 (90)

/* function and value-----------------------------------------------------------*/

static void correct_pos(touch_msg_t ppos);
static rt_err_t write_reg(uint16_t reg, rt_uint8_t data);
static rt_err_t read_regs(rt_uint16_t reg, rt_uint8_t len, rt_uint8_t *buf);

static struct rt_i2c_bus_device *ft_bus = NULL;
#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
/* bc_601 实测：复位后地址锁存为 0x5D（0x14 NACK） */
static rt_uint8_t tp_dev_addr = TP_DEV_ADDR_DEFAULT;
#elif defined(SF32LB57X)
static rt_uint8_t tp_dev_addr = TP_DEV_ADDR_DEFAULT;
#else
static rt_uint8_t tp_dev_addr = TP_DEV_ADDR_ALTERNATE;
#endif

static struct touch_drivers driver;

static rt_err_t write_reg(uint16_t reg, rt_uint8_t data)
{
    rt_int8_t res = 0;
#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
    res = (0 == bc601_touch_write16(tp_dev_addr, reg, &data, 1)) ? RT_EOK : -RT_ERROR;
#else
    struct rt_i2c_msg msgs;
    rt_uint8_t buf[3] = {(uint8_t)(reg >> 8), (uint8_t)reg, data};

    msgs.addr  = tp_dev_addr;    /* slave address */
    msgs.flags = RT_I2C_WR;        /* write flag */
    msgs.buf   = buf;              /* Send data pointer */
    msgs.len   = 3;

    if (rt_i2c_transfer(ft_bus, &msgs, 1) == 1)
    {
        res = RT_EOK;
    }
    else
    {
        res = -RT_ERROR;
    }
#endif
    return res;
}

static rt_err_t read_regs(rt_uint16_t reg, rt_uint8_t len, rt_uint8_t *buf)
{
    rt_int8_t res = 0;
#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
    res = (0 == bc601_touch_read16(tp_dev_addr, reg, buf, len)) ? RT_EOK : -RT_ERROR;
#else
    struct rt_i2c_msg msgs[2];
    rt_uint8_t reg_w[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};

    msgs[0].addr  = tp_dev_addr;    /* Slave address */
    msgs[0].flags = RT_I2C_WR;        /* Write flag */
    msgs[0].buf   = reg_w;              /* Slave register address */
    msgs[0].len   = 2;                /* Number of bytes sent */

    msgs[1].addr  = tp_dev_addr;    /* Slave address */
    msgs[1].flags = RT_I2C_RD;        /* Read flag */
    msgs[1].buf   = buf;              /* Read data pointer */
    msgs[1].len   = len;              /* Number of bytes read */

    if (rt_i2c_transfer(ft_bus, msgs, 2) == 2)
    {
        res = RT_EOK;
    }
    else
    {
        res = -RT_ERROR;
    }
#endif
    return res;
}

static void correct_pos(touch_msg_t ppos)
{
    int temp_x = ppos->x;
    ppos->x = ppos->y;
    ppos->y = LCD_VER_RES_MAX - (temp_x ) - 1;

    return;
}

#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
int bc601_touch_read32(uint32_t addr, uint8_t *buf, int len);
int bc601_touch_write32(uint32_t addr, const uint8_t *buf, int len);

volatile unsigned bc601_tp_irq_cnt;
volatile unsigned bc601_tp_read_cnt, bc601_tp_err_cnt, bc601_tp_cks_bad;
volatile unsigned bc601_tp_down_cnt, bc601_tp_up_cnt;
uint8_t bc601_tp_last[26];

/* 官方 gt6972 协议：触摸数据区 0x00010274，26 字节。
 * 实测（touchdbg 离线日志）：buf[0] bit7 是"缓冲就绪"标志，按住期间会闪断
 * （st=00 但 buf[2] 点数仍=1）；buf[2] 低半字节才是稳定的点数信号。
 * 用点数判按下/抬起 + 静态按压状态门控：
 *  - 清除状态后的重复读取/标志闪断不再产生假 UP（假 UP 会把一次按压切成
 *    多次假点击，且真 UP 被框架去重吞掉 → 手势卡死）；
 *  - 无事件路径显式置 TOUCH_EVENT_NONE，防止框架重发上一条旧事件。 */
static rt_err_t read_point_bc601(touch_msg_t p_msg)
{
    uint8_t buf[26];
    uint8_t zero = 0;
    int r;
    static rt_bool_t s_down = RT_FALSE;
    static rt_uint16_t s_last_x = 0, s_last_y = 0;

    rt_thread_mdelay(1);
    r = bc601_touch_read32(0x00010274u, buf, 26);
    bc601_tp_read_cnt++;
    p_msg->event = TOUCH_EVENT_NONE;
    if (r != 0)
    {
        bc601_tp_err_cnt++;
        rt_touch_irq_pin_enable(1);
        return RT_ERROR;
    }
    rt_memcpy(bc601_tp_last, buf, 26);

    uint16_t sum = (uint16_t)(buf[0] + buf[1] + buf[2] + buf[3] + buf[4] + buf[5]);
    uint16_t cks = (uint16_t)(buf[6] | ((uint16_t)buf[7] << 8));
    uint16_t d = (cks > sum) ? (uint16_t)(cks - sum) : (uint16_t)(sum - cks);
    bc601_touch_write32(0x00010274u, &zero, 1);
    if (d > 1)
    {
        bc601_tp_cks_bad++;
        rt_touch_irq_pin_enable(1);
        return RT_EEMPTY;
    }

    if ((buf[2] & 0x0F) == 0)   /* 点数=0 → 抬起 */
    {
        if (s_down)
        {
            s_down = RT_FALSE;
            bc601_tp_up_cnt++;
            p_msg->event = TOUCH_EVENT_UP;
            p_msg->x = s_last_x;
            p_msg->y = s_last_y;
        }
        rt_touch_irq_pin_enable(1);
        return RT_EEMPTY;
    }

    /* 点数≠0 → 按住。坐标换算与官方 read_point 反汇编一致：
     * 竖屏短轴 x=757-758*rawx/1072、长轴 y=rawy*1032/1448，
     * SF32_TouchControls 再做 x=757-y,y=x 旋转，这里输出旋转前坐标。 */
    {
        uint32_t rawx = (uint32_t)(buf[10] | ((uint32_t)buf[11] << 8));
        uint32_t rawy = (uint32_t)(buf[12] | ((uint32_t)buf[13] << 8));
        uint32_t sy = (rawy * 1032u) / 1448u;
        uint32_t short_y;
        if (rawx >= 1072u) rawx = 1071u;
        short_y = (758u * rawx) / 1072u;
        p_msg->x = (rt_uint16_t)sy;
        p_msg->y = (rt_uint16_t)short_y;
        s_last_x = p_msg->x;
        s_last_y = p_msg->y;
    }
    if (!s_down)
    {
        s_down = RT_TRUE;
        bc601_tp_down_cnt++;
    }
    /* 按住期间持续报 DOWN：框架对同坐标去重，坐标变化时由
     * tp_rx_indicate 的合并器转成 MOVE（拖动/滑动）。 */
    p_msg->event = TOUCH_EVENT_DOWN;
    rt_touch_irq_pin_enable(1);
    return RT_EEMPTY;
}
#endif

static rt_err_t read_point(touch_msg_t p_msg)
{
#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
    return read_point_bc601(p_msg);
#else
    uint8_t buf[80] = {0};
    uint8_t point_num = 0, touch_down = 0;
    int ret = 0, retry = 2;
    uint8_t reg_value[8] = {0};
    reg_value[0] = 0x81;
    reg_value[1] = 0x40;
    //        reg_value[2] = 0x00;
    //        reg_value[3] = 0x00;
//        rt_kprintf("tp read_point\n");
    read_regs(0x814e, 1, buf);
    if ((buf[0] & 0x80) != 0x80)
    {
        rt_thread_delay(1); //delay 1ms if buffer status is not relay;
        LOG_D("tp\n");
        read_regs(0x814e, 1, buf);
    }
    rt_touch_irq_pin_enable(1);

    point_num = buf[0] & 0x0f;
    if (point_num) // the number of touch points
    {
        p_msg->event = TOUCH_EVENT_DOWN;
    }
    else
    {
        p_msg->event = TOUCH_EVENT_UP;
    }
    read_regs(0x8150, 6, buf);
    p_msg->x = buf[0] + ((uint16_t)(buf[1] & 0xff) << 8);
    p_msg->y = buf[2] + ((uint16_t)(buf[3] & 0xff) << 8);
    correct_pos(p_msg);
    LOG_D("piont:%d, x:%d, y:%d,event:%d,byte:%d\n", point_num, p_msg->x, p_msg->y, p_msg->event, buf[4]);

    write_reg(0x814e, 0); //clear tp interrupt

    return RT_EEMPTY;
#endif /* BSP_USING_BOARD_SF32_OED_EPD_BC601 */
}

static void irq_handler(void *arg)
{
    rt_err_t ret = RT_ERROR;

    int value = (int)arg;
    LOG_D("gt967 touch_irq_handler\n");

#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
    bc601_tp_irq_cnt++;
#endif

    rt_touch_irq_pin_enable(0);

    ret = rt_sem_release(driver.isr_sem);
    RT_ASSERT(RT_EOK == ret);
}
#ifdef SF32LB57X
static rt_err_t probe_addr(rt_uint8_t dev_addr)
{
    struct rt_i2c_msg msgs[2];
    rt_uint8_t reg_w[2] = {0x81, 0x44};
    rt_uint8_t firmware[4];

    msgs[0].addr  = dev_addr;
    msgs[0].flags = RT_I2C_WR;
    msgs[0].buf   = reg_w;
    msgs[0].len   = sizeof(reg_w);

    msgs[1].addr  = dev_addr;
    msgs[1].flags = RT_I2C_RD;
    msgs[1].buf   = firmware;
    msgs[1].len   = sizeof(firmware);

    return (rt_i2c_transfer(ft_bus, msgs, 2) == 2) ? RT_EOK : -RT_ERROR;
}

static rt_err_t select_device_address(void)
{
    if (RT_EOK == probe_addr(TP_DEV_ADDR_DEFAULT))
    {
        tp_dev_addr = TP_DEV_ADDR_DEFAULT;
    }
    else if (RT_EOK == probe_addr(TP_DEV_ADDR_ALTERNATE))
    {
        tp_dev_addr = TP_DEV_ADDR_ALTERNATE;
    }
    else
    {
        LOG_E("GT967 not found at 0x%02x or 0x%02x", TP_DEV_ADDR_DEFAULT, TP_DEV_ADDR_ALTERNATE);
        return -RT_ERROR;
    }

    LOG_I("GT967 I2C address = 0x%02x", tp_dev_addr);
    return RT_EOK;
}
#endif /* SF32LB57X */

static rt_err_t init(void)
{
#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
    /* 官方 gt6972 初始化：AW pin4(V3X) 上电 -> 20ms -> AW pin13 复位低 10ms -> 高 -> 150ms */
    LOG_I("gt6972 init (bc601)");
    epd_touch_power_on();
    rt_thread_mdelay(20);
    epd_touch_reset(0);
    rt_thread_mdelay(10);
    epd_touch_reset(1);
    rt_thread_mdelay(150);
    rt_touch_irq_pin_attach(PIN_IRQ_MODE_FALLING, irq_handler, NULL);
    rt_touch_irq_pin_enable(1);
    return RT_EOK;
#else
    rt_err_t err;
    struct touch_message msg;

    LOG_D("gt967 init");

    rt_pin_mode(TOUCH_IRQ_PIN, PIN_MODE_OUTPUT);
    rt_pin_write(TOUCH_IRQ_PIN, 0);
    BSP_TP_Reset(0);
    rt_thread_delay(1);
    rt_pin_write(TOUCH_IRQ_PIN, 1);
    rt_thread_delay(1);
    BSP_TP_Reset(1);
    rt_thread_delay(8);
    rt_pin_write(TOUCH_IRQ_PIN, 0);
    rt_thread_delay(60);

    rt_touch_irq_pin_attach(PIN_IRQ_MODE_FALLING, irq_handler, NULL);
    rt_touch_irq_pin_enable(1);

#ifdef SF32LB57X
    err = select_device_address();
    if (RT_EOK != err)
    {
        return RT_FALSE;
    }
#endif

    uint8_t buf[6] = {0};
    err = read_regs(0x8144, 4, buf);
    if (RT_EOK != err)
    {
        LOG_E("Read firmware version fail");
        return RT_FALSE;
    }
    uint16_t firmware_version;
    firmware_version = buf[0] + ((uint16_t)(buf[1] & 0xff) << 8);

    LOG_I("Firmware version = 0x%x(%d)", firmware_version, firmware_version);

    //Soft reset
    err = write_reg(TP_ID_CONTROL, 2);
    if (RT_EOK != err)
    {
        LOG_E("SoftReset fail\n");
        return RT_FALSE;
    }
    err = write_reg(TP_ID_CONTROL, 0);
    if (RT_EOK != err)
    {
        LOG_E("SoftReset stop fail\n");
        return RT_FALSE;
    }

    LOG_D("gt967 init OK");
    return RT_EOK;

#endif /* BSP_USING_BOARD_SF32_OED_EPD_BC601 */
}

static rt_err_t deinit(void)
{
    LOG_D("gt967 deinit");

    rt_touch_irq_pin_enable(0);
    return RT_EOK;

}

static rt_bool_t probe(void)
{
#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
    /* 手工模式 I2C1，无需 RT i2c 总线设备 */
    bc601_touch_bus_init();
    LOG_I("probe OK (bc601 manual i2c, addr 0x%02X)", tp_dev_addr);
    return RT_TRUE;
#else
    ft_bus = (struct rt_i2c_bus_device *)rt_device_find(TOUCH_DEVICE_NAME);
    if (RT_Device_Class_I2CBUS != ft_bus->parent.type)
    {
        ft_bus = NULL;
    }
    if (ft_bus)
    {
        rt_device_open((rt_device_t)ft_bus, RT_DEVICE_FLAG_RDWR | RT_DEVICE_FLAG_INT_TX | RT_DEVICE_FLAG_INT_RX);
    }
    else
    {
        LOG_I("bus not find\n");
        return RT_FALSE;
    }

    {
        struct rt_i2c_configuration configuration =
        {
            .mode = 0,
            .addr = 0,
            .timeout = 500,
            .max_hz  = 400000,
        };

        rt_i2c_configure(ft_bus, &configuration);
    }

    LOG_I("probe OK");

    return RT_TRUE;
#endif /* BSP_USING_BOARD_SF32_OED_EPD_BC601 */
}

static struct touch_ops ops =
{
    read_point,
    init,
    deinit
};

static int rt_tp_device_init(void)
{

    driver.probe = probe;
    driver.ops = &ops;
    driver.user_data = RT_NULL;
    driver.isr_sem = rt_sem_create("gt967", 0, RT_IPC_FLAG_FIFO);

    rt_touch_drivers_register(&driver);

    return 0;

}
INIT_COMPONENT_EXPORT(rt_tp_device_init);

