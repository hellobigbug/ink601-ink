/* bc601_epd_power.c — bc_601 EPD 电源后端（软件 I2C 实现）
 *
 * 本固件的硬件 I2C 控制器在 bc_601 上无法完成传输（配置与官方一致仍 NACK；
 * 软件位操作在同一引脚上可正常访问芯片），因此 EPD 电源芯片统一走 GPIO 软件 I2C：
 *   - AW9523B  供电轨扩展：SCL/SDA 候选 (PA38,PA34) / (PA20,PA34)，运行期写读回校验
 *   - FP9931   EPD 电压：PA10=SCL, PA11=SDA
 * 对外提供与 display_dbi 相同的 oedtps_* 接口。
 */
#include <rtconfig.h>

#if defined(BSP_USING_RTTHREAD) && !defined(CFG_BOOTROM) && defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)

#include <rtthread.h>
#include <rtdevice.h>
#include <board.h>
#include <bf0_hal.h>
#include <stdlib.h>

/* 官方 AW9523B_I2C_Init 用 HAL_I2C（7-bit 地址）写 0x59，对应板上 AD1=GND/AD0=VBAT */
#define AW9523B_ADDR        0x59
#define AW9523B_REG_P0_OUT  0x02
#define AW9523B_REG_P1_OUT  0x03
#define AW9523B_REG_ID      0x10
#define AW9523B_REG_GCR     0x11
#define AW9523B_REG_SWRST   0x7F

#define AW_PIN_V3X          4
#define AW_PIN_PMIC_EN      6
#define AW_PIN_EN_ST        7
#define AW_PIN_TCON_RST     13

#define FP9931_ADDR         0x18
#define FP_REG_TEMP         0x00
#define FP_REG_VCOM         0x01
#define FP_REG_VADJ         0x02
#define FP_REG_VCOM_CTL     0x03
#define FP_REG_DWNSEQ0      0x0B
#define FP_REG_DWNSEQ1      0x0C

static int si_scl_pad = PAD_PA38;
static int si_sda_pad = PAD_PA20;
static int aw_ready;
int epd_panel_temperature = 26;   /* FP9931 初始化时读取，供显示驱动选波形温度档 */

static int bc_i2c_probe(uint8_t addr);
static int mm_init(I2C_TypeDef *i2c);
static int mm_wr(I2C_TypeDef *i2c, uint8_t addr, uint8_t reg, uint8_t val);
static int mm_rd(I2C_TypeDef *i2c, uint8_t addr, uint8_t reg, uint8_t *out);

/* P1-9：I2C3 统一互斥锁。AW9523B（lcd_task 刷屏电源时序）与
 * LM3630A（主线程前光 reassert）共享同一 I2C3 控制器，裸操并发会
 * 事务交错 / 端口读改写丢位。所有 I2C3 的 mm_wr/mm_rd 持此锁；
 * 跨多次事务的读改写（aw9523b_write_pin / bl_ch_set ctrl）也整体持锁
 * （RT-Thread mutex 可重入，内层 mm_wr/mm_rd 嵌套取锁安全）。 */
static rt_mutex_t i2c3_lock;

static void i2c3_lock_ensure(void)
{
    if (i2c3_lock)
        return;
    rt_enter_critical();
    if (!i2c3_lock)
        i2c3_lock = rt_mutex_create("i2c3", RT_IPC_FLAG_PRIO);
    rt_exit_critical();
}

static void i2c3_lock_take(void)
{
    if (i2c3_lock)
        rt_mutex_take(i2c3_lock, RT_WAITING_FOREVER);
}

static void i2c3_lock_give(void)
{
    if (i2c3_lock)
        rt_mutex_release(i2c3_lock);
}

static void si_pad_io(int pad, int input)
{
    pin_function fn = (pin_function)(GPIO_A0 + (pad - PAD_PA00));
    GPIO_InitTypeDef c;
    HAL_PIN_Set(pad, fn, input ? PIN_PULLUP : PIN_NOPULL, 1);
    c.Pin = (uint16_t)(pad - PAD_PA00);
    c.Mode = input ? GPIO_MODE_INPUT : GPIO_MODE_OUTPUT;
    c.Pull = input ? GPIO_PULLUP : GPIO_NOPULL;
    HAL_RCC_EnableModule(RCC_MOD_GPIO1);
    HAL_GPIO_Init(hwp_gpio1, &c);
}

static void si_w(int pad, int v)
{
    HAL_GPIO_WritePin(hwp_gpio1, (uint16_t)(pad - PAD_PA00), v ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static int si_r(int pad)
{
    return HAL_GPIO_ReadPin(hwp_gpio1, (uint16_t)(pad - PAD_PA00));
}

static void si_start(void)
{
    si_pad_io(si_sda_pad, 0);
    si_w(si_scl_pad, 1); HAL_Delay_us(5);
    si_w(si_sda_pad, 1); HAL_Delay_us(5);
    si_w(si_sda_pad, 0); HAL_Delay_us(5);
    si_w(si_scl_pad, 0); HAL_Delay_us(5);
}

static void si_stop(void)
{
    si_pad_io(si_sda_pad, 0);
    si_w(si_sda_pad, 0); HAL_Delay_us(2);
    si_w(si_scl_pad, 1); HAL_Delay_us(5);
    si_w(si_sda_pad, 1); HAL_Delay_us(5);
}

static int si_write_byte(uint8_t b)
{
    int i, ack;
    for (i = 7; i >= 0; i--)
    {
        si_w(si_sda_pad, (b >> i) & 1); HAL_Delay_us(2);
        si_w(si_scl_pad, 1); HAL_Delay_us(5);
        si_w(si_scl_pad, 0); HAL_Delay_us(5);
    }
    si_pad_io(si_sda_pad, 1); HAL_Delay_us(2);
    si_w(si_scl_pad, 1); HAL_Delay_us(5);
    ack = si_r(si_sda_pad);
    si_w(si_scl_pad, 0); HAL_Delay_us(5);
    return ack;   /* 0 = ACK */
}

static uint8_t si_read_byte(int nack)
{
    int i;
    uint8_t v = 0;
    si_pad_io(si_sda_pad, 1);
    for (i = 7; i >= 0; i--)
    {
        si_w(si_scl_pad, 1); HAL_Delay_us(5);
        v = (uint8_t)((v << 1) | si_r(si_sda_pad));
        si_w(si_scl_pad, 0); HAL_Delay_us(5);
    }
    si_pad_io(si_sda_pad, 0);
    si_w(si_sda_pad, nack ? 1 : 0); HAL_Delay_us(2);
    si_w(si_scl_pad, 1); HAL_Delay_us(5);
    si_w(si_scl_pad, 0); HAL_Delay_us(5);
    si_pad_io(si_sda_pad, 0);
    si_w(si_sda_pad, 1);
    return v;
}

static int si_write(uint8_t addr, uint8_t reg, const uint8_t *buf, int len)
{
    int i, ack;
    si_start();
    ack = si_write_byte((uint8_t)(addr << 1));
    if (ack) { si_stop(); return -1; }
    ack = si_write_byte(reg);
    if (ack) { si_stop(); return -1; }
    for (i = 0; i < len; i++)
    {
        ack = si_write_byte(buf[i]);
        if (ack) { si_stop(); return -1; }
    }
    si_stop();
    return 0;
}

static int si_read(uint8_t addr, uint8_t reg, uint8_t *buf, int len)
{
    int i, ack;
    si_start();
    ack = si_write_byte((uint8_t)(addr << 1));
    if (ack) { si_stop(); return -1; }
    ack = si_write_byte(reg);
    if (ack) { si_stop(); return -1; }
    /* repeated START */
    si_pad_io(si_sda_pad, 0);
    si_w(si_sda_pad, 1); HAL_Delay_us(2);
    si_w(si_scl_pad, 1); HAL_Delay_us(5);
    si_w(si_sda_pad, 0); HAL_Delay_us(5);
    si_w(si_scl_pad, 0); HAL_Delay_us(5);
    ack = si_write_byte((uint8_t)((addr << 1) | 1));
    if (ack) { si_stop(); return -1; }
    for (i = 0; i < len; i++)
        buf[i] = si_read_byte(i == len - 1);
    si_stop();
    return 0;
}

/* 变体：写寄存器后 STOP，再重新 START 读（部分简单 I2C 器件不支持 repeated START） */
static int si_read_ss(uint8_t addr, uint8_t reg, uint8_t *buf, int len)
{
    int i, ack;
    si_start();
    ack = si_write_byte((uint8_t)(addr << 1));
    if (ack) { si_stop(); return -1; }
    ack = si_write_byte(reg);
    if (ack) { si_stop(); return -1; }
    si_stop();
    HAL_Delay_us(5);
    si_start();
    ack = si_write_byte((uint8_t)((addr << 1) | 1));
    if (ack) { si_stop(); return -1; }
    for (i = 0; i < len; i++)
        buf[i] = si_read_byte(i == len - 1);
    si_stop();
    return 0;
}

static void aw9523b_write_pin(uint8_t pin, uint8_t level)
{
    uint8_t reg = (pin <= 7) ? AW9523B_REG_P0_OUT : AW9523B_REG_P1_OUT;
    uint8_t bit = (pin <= 7) ? pin : (uint8_t)(pin - 8);
    uint8_t val = 0;
    if (!aw_ready)
        return;
    /* P1-9：读改写整体持锁，防止与 LM3630A/另一引脚写并发丢位
     *（内层 mm_rd/mm_wr 嵌套取同一可重入锁） */
    i2c3_lock_take();
    if (mm_rd(hwp_i2c3, AW9523B_ADDR, reg, &val))
    {
        i2c3_lock_give();
        return;
    }
    if (level) val |= (uint8_t)(1u << bit);
    else       val &= (uint8_t)~(1u << bit);
    mm_wr(hwp_i2c3, AW9523B_ADDR, reg, val);
    i2c3_lock_give();
}

/* 诊断：回读 AW9523B 的 P0 输出寄存器，给出 VCOM(PMIC_EN) 与源栅轨(EN_ST) 的实际电平。
 * 写寄存器失败时 aw9523b_write_pin 是静默返回的，没有这个回读就看不出电源轨到底断没断。
 * 返回 0 = 读成功，-1 = AW 未就绪或读失败。 */
int bc601_epd_rails_readback(int *vcom_on, int *source_gate_on)
{
    uint8_t p0 = 0;
    int r;
    if (!aw_ready) return -1;
    i2c3_lock_take();
    r = mm_rd(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_P0_OUT, &p0);
    i2c3_lock_give();
    if (r) return -1;
    if (vcom_on) *vcom_on = (p0 >> AW_PIN_PMIC_EN) & 1;
    if (source_gate_on) *source_gate_on = (p0 >> AW_PIN_EN_ST) & 1;
    return 0;
}

/* PA02 是 AW9523B 的使能/复位脚：官方 AW9523B_I2C_Init 在 mux PA38/PA20 之后
 * 调用 BSP_GPIO_Set(2,1,1) 拉高，否则 AW 完全不响应 I2C。 */
static void bc_aw_power_enable(void)
{
    GPIO_InitTypeDef c;
    HAL_PIN_Set(PAD_PA02, GPIO_A2, PIN_NOPULL, 1);
    c.Pin = 2;
    c.Mode = GPIO_MODE_OUTPUT;
    c.Pull = GPIO_NOPULL;
    HAL_RCC_EnableModule(RCC_MOD_GPIO1);
    HAL_GPIO_Init(hwp_gpio1, &c);
    HAL_GPIO_WritePin(hwp_gpio1, 2, GPIO_PIN_SET);
    HAL_Delay_us(10000);
}

static void aw9523b_init(void)
{
    uint8_t id = 0;
    int r;

    if (aw_ready)
        return;

    bc_aw_power_enable();

    /* 官方确认：I2C3 SCL=PA38 / SDA=PA20，7-bit 地址 0x59 */
    HAL_PIN_Set(PAD_PA38, I2C3_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA20, I2C3_SDA, PIN_PULLUP, 1);
    if (mm_init(hwp_i2c3))
    {
        rt_kprintf("AW9523B: i2c3 init fail\n");
        return;
    }
    r = mm_rd(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_ID, &id);
    if (r || id != 0x23)
    {
        rt_kprintf("AW9523B NOT found (addr=0x%02X r=%d id=0x%02X)\n",
                   AW9523B_ADDR, r, id);
        return;
    }
    rt_kprintf("AW9523B OK id=0x%02X\n", id);
    aw_ready = 1;

    /* 官方 AW9523B_Init(0x26) 序列 */
    HAL_Delay_us(10);
    mm_wr(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_SWRST, 0x00); HAL_Delay_us(5);
    mm_wr(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_GCR,   0x10); HAL_Delay_us(1);
    mm_wr(hwp_i2c3, AW9523B_ADDR, 0x04, 0x26);
    mm_wr(hwp_i2c3, AW9523B_ADDR, 0x04, 0x26 | 0x04);
    mm_wr(hwp_i2c3, AW9523B_ADDR, 0x06, 0xFB);
    mm_wr(hwp_i2c3, AW9523B_ADDR, 0x05, 0x00); HAL_Delay_us(1);
    mm_wr(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_P0_OUT, 0x00);
    mm_wr(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_P1_OUT, 0x00);
}

static void fp9931_write(uint8_t reg, uint8_t data)
{
    mm_wr(hwp_i2c1, FP9931_ADDR, reg, data);
}

static int fp9931_read(uint8_t reg, uint8_t *data)
{
    return mm_rd(hwp_i2c1, FP9931_ADDR, reg, data);
}

/* 用 RT i2c1 读 FP9931（官方同款；温度寄存器需要 EPD 电源轨使能后才有效） */
#ifdef RT_USING_I2C
static int fp9931_rt_read(uint8_t reg, uint8_t *out)
{
    static struct rt_i2c_bus_device *bus;
    struct rt_i2c_msg m[2];
    struct rt_i2c_configuration cfg;

    if (!bus)
    {
        bus = (struct rt_i2c_bus_device *)rt_device_find("i2c1");
        if (!bus)
            return -1;
        rt_device_open((rt_device_t)bus, RT_DEVICE_FLAG_RDWR);
        cfg.mode = 0; cfg.addr = 0; cfg.timeout = 500; cfg.max_hz = 400000;
        rt_i2c_configure(bus, &cfg);
    }
    rt_memset(m, 0, sizeof(m));
    m[0].addr = FP9931_ADDR; m[0].flags = RT_I2C_WR; m[0].buf = &reg; m[0].len = 1;
    m[1].addr = FP9931_ADDR; m[1].flags = RT_I2C_RD; m[1].buf = out;   m[1].len = 1;
    return rt_i2c_transfer(bus, m, 2) == 2 ? 0 : -1;
}
#endif

static void fp9931_vcom_set(uint16_t vcom_mv)
{
    uint8_t dat;
    if (vcom_mv > 5000) vcom_mv = 5000;
    dat = (uint8_t)(((uint32_t)vcom_mv * 255) / 5000);
    fp9931_write(FP_REG_VCOM, dat);
    rt_kprintf("FP9931 VCOM set: %dmV -> 0x%02X\n", vcom_mv, dat);
}

/* msh: vcom <mV> —— 运行期改面板 VCOM（0..5000，官方 bc601 默认 1050）。
 * 黑位发灰、白位不干净都可以用它现场试：改完下一次刷新就生效，重启回到默认。
 * VCOM 偏高黑位更实但白位容易发脏，偏低则黑位发灰，按灰阶诊断图对比着调。 */
static uint16_t s_vcom_mv = 1050;
static int vcom_cmd(int argc, char **argv)
{
    if (argc < 2)
    {
        rt_kprintf("[vcom] current=%dmV (usage: vcom <0..5000>)\n", s_vcom_mv);
        return 0;
    }
    int mv = atoi(argv[1]);
    if (mv < 0) mv = 0;
    if (mv > 5000) mv = 5000;
    s_vcom_mv = (uint16_t)mv;
    fp9931_vcom_set((uint16_t)mv);
    rt_kprintf("[vcom] applied %dmV, takes effect on next refresh\n", mv);
    return 0;
}
MSH_CMD_EXPORT(vcom_cmd, vcom <mV> - set panel VCOM at runtime (default 1050));

/* ===== 前光 LM3630A（I2C3 共享，7-bit 0x36，PA33=HWEN） ===== */
#define LM3630A_ADDR 0x36
static int bl_enabled;
static int bl_inited;

/* PA33 = GPIO1 bank1 bit1。此固件里 HAL_GPIO_Init 的输出使能未落到 DOER，
 * 且按键框架会把 PA33 当 EPD_KEY_GPADC 重配成输入，所以直接写寄存器。 */
#define BL_BANK1_BIT (1u << (33 - 32))

static void bl_gpio_drive(int on)
{
    GPIO1_TypeDef *g = (GPIO1_TypeDef *)hwp_gpio1;

    HAL_RCC_EnableModule(RCC_MOD_GPIO1);
    g->DOESR1 = BL_BANK1_BIT;          /* 输出使能 */
    if (on)
        g->DOSR1 = BL_BANK1_BIT;       /* DOR=1 */
    else
        g->DOCR1 = BL_BANK1_BIT;       /* DOR=0 */
}

static void bl_hw_en(int on)
{
    HAL_PIN_Set(PAD_PA33, GPIO_A33, on ? PIN_NOPULL : PIN_PULLDOWN, 1);
    bl_gpio_drive(on);
    bl_enabled = on;
}

/* 软件缓存 CONTROL(0x00) 的使能位。官方实现每次写都会清掉另一路；
 * 做真混光需要两路同时开，不能靠 mm_rd 读改写——I2C 读失败时 ctrl
 * 被当成 0，warm=0 的关闭分支会把整块前光关掉（冷光调不亮的根因）。 */
static uint8_t bl_ctrl_bits = 0x1E;

/* 官方 bl_hw_init：LM3630A 初始化寄存器序列 */
void bc601_frontlight_init(void)
{
    static const uint8_t seq[8][2] = {
        {0x50, 0x03}, {0x01, 0x18}, {0x02, 0x38}, {0x05, 0x1F},
        {0x06, 0x1F}, {0x00, 0x1E}, {0x03, 0x00}, {0x04, 0x00},
    };
    int i;
    i2c3_lock_ensure();   /* P1-9：前光可能先于 aw9523b_init 使用 I2C3 */
    bl_hw_en(1);
    HAL_Delay_us(2000);
    i2c3_lock_take();     /* 初始化序列整体持锁，避免与刷屏电源时序交错 */
    for (i = 0; i < 8; i++)
        mm_wr(hwp_i2c3, LM3630A_ADDR, seq[i][0], seq[i][1]);
    i2c3_lock_give();
    bl_ctrl_bits = 0x1E;   /* seq 中 reg0x00=0x1E（两路使能位都在） */
    bl_inited = 1;
}

/* 官方 bl_hw_set_brightness：冷=reg0x03/使能位0x04，暖=reg0x04/使能位0x02 */
static void bl_ch_set(int warm, int pct)
{
    uint8_t ctrl = 0;
    uint8_t reg = warm ? 0x04 : 0x03;
    uint8_t bit = warm ? 0x02 : 0x04;
    int v = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    uint8_t level;

    if (v)
    {
        if (!bl_inited)
            bc601_frontlight_init();
        else
            bl_gpio_drive(1);   /* 别处可能把 PA33 改回输入，这里每次重申输出使能 */
        if (warm)
        {
            /* 暖光沿用原曲线：100% 对应 156，滑条全程都有可见变化。 */
            level = (uint8_t)((v * (256 - v)) / 100);
            if ((level & 0xFC) == 0)
                level = 4;
        }
        else
        {
            /* 背光强度：冷光通道实测到寄存器约 103（旧曲线滑条 50% 处）就到亮度上限，
             * 旧曲线把 50%~100% 映射到 103~156，上半段滑条调不亮。
             * 改成线性映射 1% = 4、100% = 103，滑条每一段都有可见变化。 */
            level = (uint8_t)(4 + (v * 99) / 100);
        }
        i2c3_lock_take();
        bl_ctrl_bits = (uint8_t)((bl_ctrl_bits & 0x7F) | bit);
        mm_wr(hwp_i2c3, LM3630A_ADDR, 0x00, bl_ctrl_bits);
        i2c3_lock_give();
        HAL_Delay_us(1000);
        mm_wr(hwp_i2c3, LM3630A_ADDR, reg, level);
    }
    else
    {
        mm_wr(hwp_i2c3, LM3630A_ADDR, reg, 0);
        i2c3_lock_take();
        bl_ctrl_bits &= (uint8_t)~bit;
        mm_wr(hwp_i2c3, LM3630A_ADDR, 0x00, bl_ctrl_bits);
        if ((bl_ctrl_bits & 0x06) == 0)
        {
            bl_hw_en(0);
            bl_inited = 0;
        }
        i2c3_lock_give();
    }
}

static int fl_pref_cold = 40, fl_pref_warm = 40;   /* 休眠前的前光亮度，唤醒后恢复 */
static int fl_cur_cold = 40, fl_cur_warm = 40;     /* 当前目标亮度（含 0） */
static int fl_sleeping = 0;

void bc601_frontlight_apply(int cold_pct, int warm_pct)
{
    if (cold_pct < 0) cold_pct = 0;
    if (cold_pct > 100) cold_pct = 100;
    if (warm_pct < 0) warm_pct = 0;
    if (warm_pct > 100) warm_pct = 100;
    /* cold_pct 现在表示“背光强度”：最低 0 = 整块前光关闭，暖光不能单独点亮。 */
    if (cold_pct == 0) warm_pct = 0;

    fl_cur_cold = cold_pct;
    fl_cur_warm = warm_pct;
    fl_sleeping = 0;

    if (cold_pct > 0 || warm_pct > 0)
    {
        if (cold_pct > 0) fl_pref_cold = cold_pct;
        if (warm_pct > 0) fl_pref_warm = warm_pct;
    }
    if (cold_pct > 0)
        bl_ch_set(0, cold_pct);
    if (warm_pct > 0)
        bl_ch_set(1, warm_pct);
    if (cold_pct <= 0)
        bl_ch_set(0, 0);
    if (warm_pct <= 0)
        bl_ch_set(1, 0);
}

/* EPD 每次刷屏都会走 oedtps_init；这里恢复当前目标亮度（含 0），
 * 避免刷新时被重置成默认 40% 造成亮度闪一下。 */
void bc601_frontlight_reassert(void)
{
    if (fl_sleeping)
        return;
    bc601_frontlight_apply(fl_cur_cold, fl_cur_warm);
}

/* 休眠：只关灯，不改用户偏好 */
void bc601_frontlight_sleep(void)
{
    fl_sleeping = 1;
    bl_ch_set(0, 0);
    bl_ch_set(1, 0);
}

/* 唤醒：恢复到休眠前的当前目标亮度（包括用户明确设为 0 的通道） */
void bc601_frontlight_resume(void)
{
    bc601_frontlight_apply(fl_cur_cold, fl_cur_warm);
}

void oedtps_power_sequence_set(void)
{
    fp9931_write(FP_REG_VCOM_CTL, 0x00);
    fp9931_write(FP_REG_DWNSEQ0,  0x01);
    fp9931_write(FP_REG_DWNSEQ1,  0x0F);
}

void oedtps_vposvneg_set(void)
{
    fp9931_write(FP_REG_VADJ, 0x28);
}

void oedtps_vcom_set(uint16_t vcom)
{
    s_vcom_mv = vcom;
    fp9931_vcom_set(vcom);
}

void oedtps_vcom_enable(void)  { aw9523b_write_pin(AW_PIN_PMIC_EN, 1); }
void oedtps_vcom_disable(void) { aw9523b_write_pin(AW_PIN_PMIC_EN, 0); }
void oedtps_source_gate_enable(void)  { aw9523b_write_pin(AW_PIN_EN_ST, 1); }
void oedtps_source_gate_disable(void) { aw9523b_write_pin(AW_PIN_EN_ST, 0); }

/* 调试：扫描一条软件 I2C 总线上的所有应答地址（0x08..0x77） */
static void bc_i2c_scan(const char *label, int scl, int sda)
{
    int addr, n = 0;
    si_scl_pad = scl;
    si_sda_pad = sda;
    si_pad_io(scl, 0);
    si_pad_io(sda, 0);
    si_w(scl, 1); si_w(sda, 1); HAL_Delay_us(50);
    rt_kprintf("SCAN %s:", label);
    for (addr = 0x08; addr <= 0x77; addr++)
    {
        si_start();
        if (0 == si_write_byte((uint8_t)(addr << 1)))
        {
            rt_kprintf(" 0x%02X", addr);
            n++;
        }
        si_stop();
    }
    if (!n) rt_kprintf(" (none)");
    rt_kprintf("\n");
}

static int bc_i2c_probe(uint8_t addr)
{
    int ack;
    si_start();
    ack = si_write_byte((uint8_t)(addr << 1));
    si_stop();
    return ack == 0;
}

void oedtps_init(uint16_t vcom_voltage)
{
    static int once = 0;
    uint8_t t = 0;

    if (!once)
    {
        once = 1;
        /* PA33 = LM3630A 背光芯片 HWEN（官方 bl_hw_init 先 rt_pin_mode/rt_pin_write(33,1)） */
        bl_hw_en(1);
        HAL_Delay_us(20000);
    }

    aw9523b_init();

    /* V3X(AW pin4) 给 FP9931/触摸供电 */
    if (aw_ready)
    {
        aw9523b_write_pin(AW_PIN_V3X, 1);
        HAL_Delay_us(5000);
    }

    /* 刷新时保持当前用户亮度；首次启动时 fl_cur 默认 40/40 */
    bc601_frontlight_reassert();

    /* FP9931 总线：I2C1（PA10=SCL / PA11=SDA），手工模式直操控制器 */
    HAL_PIN_Set(PAD_PA10, I2C1_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA11, I2C1_SDA, PIN_PULLUP, 1);
    if (mm_init(hwp_i2c1))
        rt_kprintf("FP9931: i2c1 init fail\n");

    /* 官方 fp9931_init 顺序：TCON 复位脉冲 -> PMIC_EN/EN_ST=0 */
    aw9523b_write_pin(AW_PIN_TCON_RST, 1);
    HAL_Delay_us(10);
    aw9523b_write_pin(AW_PIN_TCON_RST, 0);
    HAL_Delay_us(50);
    aw9523b_write_pin(AW_PIN_TCON_RST, 1);
    aw9523b_write_pin(AW_PIN_PMIC_EN, 0);
    aw9523b_write_pin(AW_PIN_EN_ST,   0);
    HAL_Delay_us(10);

    oedtps_power_sequence_set();
    oedtps_vposvneg_set();
    fp9931_vcom_set(vcom_voltage);

    /* 温度寄存器需要 EPD 电源轨使能后才有效（实测 0x1E = 30℃） */
    oedtps_source_gate_enable();
    oedtps_vcom_enable();
    HAL_Delay_us(100000);
    {
#ifdef RT_USING_I2C
        int rr = fp9931_rt_read(FP_REG_TEMP, &t);
#else
        int rr = fp9931_read(FP_REG_TEMP, &t);
#endif
        if (rr == 0)
        {
            int v = (int)(int8_t)t;
            if (v > 0 && v < 60)
                epd_panel_temperature = v;
            rt_kprintf("FP9931 temp=%d C\n", v);
        }
        else
        {
            rt_kprintf("FP9931 temp read fail (%d)\n", rr);
        }
    }
    oedtps_source_gate_disable();
    oedtps_vcom_disable();
    rt_kprintf("fp9931_init: vcom=%dmV\n", vcom_voltage);
}

rt_err_t tps_enter_sleep(void)
{
    extern void epd_display_power_down(void);
    epd_display_power_down();   /* 清电源常驻标志，唤醒后重新给足稳定延时 */
    if (aw_ready)
    {
        aw9523b_write_pin(AW_PIN_PMIC_EN, 0);
        aw9523b_write_pin(AW_PIN_EN_ST,   0);
    }
    return RT_EOK;
}

void epd_touch_power_on(void)
{
    aw9523b_init();
    if (aw_ready)
    {
        aw9523b_write_pin(AW_PIN_V3X, 1);
        aw9523b_write_pin(AW_PIN_TCON_RST, 1);
    }
}

void epd_touch_power_off(void)
{
    if (aw_ready)
    {
        aw9523b_write_pin(AW_PIN_TCON_RST, 0);
        aw9523b_write_pin(AW_PIN_V3X, 0);
    }
}

void epd_touch_reset(int level)
{
    if (aw_ready)
        aw9523b_write_pin(AW_PIN_TCON_RST, level ? 1 : 0);
}

/* msh：awtest — 诊断 AW9523B 读写路径与 I2C1 钳位，无需反复刷机 */

/* ===== 官方同款手工模式 I2C（bl_i2c_write_reg / bl_i2c_read_reg 序列） =====
 * I2C 控制器寄存器直操：CR.IUE 使能，DBR 放字节，TCR 发命令：
 *   TB|START=3 发地址字节, TB=1 发数据字节, TB|STOP=5 末字节, TB|STOP|NACK=13 读 1 字节
 * 每次发完等 SR.TE (bit6)，读时等 SR.RF (bit7)。 */
static int mm_wait_te(I2C_TypeDef *i2c)
{
    int n = 100000;
    while (n-- > 0)
        if (i2c->SR & I2C_SR_TE)
            return 0;
    return -1;
}

static void mm_wait_idle(I2C_TypeDef *i2c)
{
    int n = 100000;
    while (n-- > 0)
        if (i2c->SR & I2C_SR_UB)
            break;
}

static int mm_wr(I2C_TypeDef *i2c, uint8_t addr, uint8_t reg, uint8_t val)
{
    const int lock3 = (i2c == hwp_i2c3);   /* P1-9：I2C3 事务级互斥 */
    if (lock3) i2c3_lock_take();
    i2c->CR |= I2C_CR_IUE;
    i2c->SR = i2c->SR;
    i2c->DBR = (uint8_t)(addr << 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = reg;
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = val;
    i2c->TCR = I2C_TCR_TB | I2C_TCR_STOP;
    if (mm_wait_te(i2c)) goto fail;
    mm_wait_idle(i2c);
    i2c->CR &= ~I2C_CR_IUE;
    if (lock3) i2c3_lock_give();
    return 0;
fail:
    i2c->CR &= ~I2C_CR_IUE;
    if (lock3) i2c3_lock_give();
    return -1;
}

static int mm_rd(I2C_TypeDef *i2c, uint8_t addr, uint8_t reg, uint8_t *out)
{
    int n = 100000;
    const int lock3 = (i2c == hwp_i2c3);   /* P1-9：I2C3 事务级互斥 */
    if (lock3) i2c3_lock_take();
    i2c->CR |= I2C_CR_IUE;
    i2c->SR = i2c->SR;
    i2c->DBR = (uint8_t)(addr << 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = reg;
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)((addr << 1) | 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_RF;
    i2c->TCR = I2C_TCR_TB | I2C_TCR_STOP | I2C_TCR_NACK;
    while (n-- > 0)
        if (i2c->SR & I2C_SR_RF)
            break;
    if (n <= 0) goto fail;
    *out = (uint8_t)i2c->DBR;
    mm_wait_idle(i2c);
    i2c->CR &= ~I2C_CR_IUE;
    if (lock3) i2c3_lock_give();
    return 0;
fail:
    i2c->CR &= ~I2C_CR_IUE;
    if (lock3) i2c3_lock_give();
    return -1;
}

static int mm_init(I2C_TypeDef *i2c)
{
    static I2C_HandleTypeDef h1, h3;
    I2C_HandleTypeDef *h = (i2c == hwp_i2c1) ? &h1 : &h3;

    if (i2c == hwp_i2c3)
        i2c3_lock_ensure();   /* P1-9：首个 I2C3 使用者建锁 */
    rt_memset(h, 0, sizeof(*h));
    h->Instance = i2c;
    h->Mode = HAL_I2C_MODE_MASTER;
    h->Init.ClockSpeed = 400000;
    h->Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    h->Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    if (HAL_I2C_Init(h) != HAL_OK)
        return -1;
    HAL_RCC_EnableModule(i2c == hwp_i2c1 ? RCC_MOD_I2C1 : RCC_MOD_I2C3);
    return 0;
}

/* ===== 供 GT967 触摸驱动使用：I2C1 手工模式，16 位寄存器地址 ===== */
static int i2c1_touch_ready;
static rt_mutex_t tp_lock;

void bc601_touch_bus_init(void)
{
    if (i2c1_touch_ready)
        return;
    HAL_PIN_Set(PAD_PA10, I2C1_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA11, I2C1_SDA, PIN_PULLUP, 1);
    mm_init(hwp_i2c1);
    if (!tp_lock)
        tp_lock = rt_mutex_create("tpi2c", RT_IPC_FLAG_PRIO);
    i2c1_touch_ready = 1;
}

int bc601_touch_write16(uint8_t addr, uint16_t reg, const uint8_t *buf, int len)
{
    I2C_TypeDef *i2c = hwp_i2c1;
    int i;

    bc601_touch_bus_init();
    if (tp_lock)
        rt_mutex_take(tp_lock, RT_WAITING_FOREVER);
    i2c->CR |= I2C_CR_IUE;
    i2c->SR = i2c->SR;
    i2c->DBR = (uint8_t)(addr << 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)(reg >> 8);
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)reg;
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    for (i = 0; i < len; i++)
    {
        i2c->SR = I2C_SR_TE;
        i2c->DBR = buf[i];
        i2c->TCR = I2C_TCR_TB | ((i == len - 1) ? I2C_TCR_STOP : 0);
        if (mm_wait_te(i2c)) goto fail;
    }
    mm_wait_idle(i2c);
    i2c->CR &= ~I2C_CR_IUE;
    if (tp_lock)
        rt_mutex_release(tp_lock);
    return 0;
fail:
    i2c->CR &= ~I2C_CR_IUE;
    if (tp_lock)
        rt_mutex_release(tp_lock);
    return -1;
}

int bc601_touch_read16(uint8_t addr, uint16_t reg, uint8_t *buf, int len)
{
    I2C_TypeDef *i2c = hwp_i2c1;
    int i, n;
    bc601_touch_bus_init();
    if (tp_lock)
        rt_mutex_take(tp_lock, RT_WAITING_FOREVER);
    i2c->CR |= I2C_CR_IUE;
    i2c->SR = i2c->SR;
    i2c->DBR = (uint8_t)(addr << 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)(reg >> 8);
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)reg;
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)((addr << 1) | 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    for (i = 0; i < len; i++)
    {
        int last = (i == len - 1);
        i2c->SR = I2C_SR_RF;
        i2c->TCR = I2C_TCR_TB | (last ? (I2C_TCR_STOP | I2C_TCR_NACK) : 0);
        n = 100000;
        while (n-- > 0)
            if (i2c->SR & I2C_SR_RF)
                break;
        if (n <= 0) goto fail;
        buf[i] = (uint8_t)i2c->DBR;
    }
    mm_wait_idle(i2c);
    i2c->CR &= ~I2C_CR_IUE;
    if (tp_lock)
        rt_mutex_release(tp_lock);
    return 0;
fail:
    i2c->CR &= ~I2C_CR_IUE;
    if (tp_lock)
        rt_mutex_release(tp_lock);
    return -1;
}

/* ===== 官方 gt6972 协议：4 字节大端地址（触摸数据区 0x00010274） =====
 * 官方用 RT-Thread 硬件 i2c1 传输（实测可用），这里直接走 RT 驱动。 */
#ifdef RT_USING_I2C
static struct rt_i2c_bus_device *tp_rt_bus;

static int tp_rt_bus_init(void)
{
    struct rt_i2c_configuration cfg;

    if (tp_rt_bus)
        return 0;
    tp_rt_bus = (struct rt_i2c_bus_device *)rt_device_find("i2c1");
    if (!tp_rt_bus)
        return -1;
    rt_device_open((rt_device_t)tp_rt_bus, RT_DEVICE_FLAG_RDWR);
    cfg.mode = 0;
    cfg.addr = 0;
    cfg.timeout = 500;
    cfg.max_hz = 400000;
    rt_i2c_configure(tp_rt_bus, &cfg);
    return 0;
}

int bc601_touch_read32(uint32_t addr, uint8_t *buf, int len)
{
    struct rt_i2c_msg m[2];
    uint8_t a[4];

    if (tp_rt_bus_init())
        return -1;
    a[0] = (uint8_t)(addr >> 24);
    a[1] = (uint8_t)(addr >> 16);
    a[2] = (uint8_t)(addr >> 8);
    a[3] = (uint8_t)addr;
    rt_memset(m, 0, sizeof(m));
    m[0].addr = 0x5D; m[0].flags = RT_I2C_WR; m[0].buf = a;   m[0].len = 4;
    m[1].addr = 0x5D; m[1].flags = RT_I2C_RD; m[1].buf = buf; m[1].len = (rt_uint16_t)len;
    return rt_i2c_transfer(tp_rt_bus, m, 2) == 2 ? 0 : -1;
}

int bc601_touch_write32(uint32_t addr, const uint8_t *buf, int len)
{
    struct rt_i2c_msg m;
    uint8_t b[8];

    if (tp_rt_bus_init())
        return -1;
    if (len > 4)
        len = 4;
    b[0] = (uint8_t)(addr >> 24);
    b[1] = (uint8_t)(addr >> 16);
    b[2] = (uint8_t)(addr >> 8);
    b[3] = (uint8_t)addr;
    rt_memcpy(b + 4, buf, len);
    rt_memset(&m, 0, sizeof(m));
    m.addr = 0x5D; m.flags = RT_I2C_WR; m.buf = b; m.len = (rt_uint16_t)(4 + len);
    return rt_i2c_transfer(tp_rt_bus, &m, 1) == 1 ? 0 : -1;
}
#else
int bc601_touch_read32(uint32_t addr, uint8_t *buf, int len)
{
    (void)addr; (void)buf; (void)len;
    return -1;
}
int bc601_touch_write32(uint32_t addr, const uint8_t *buf, int len)
{
    (void)addr; (void)buf; (void)len;
    return -1;
}
#endif /* RT_USING_I2C */

static int awtest(int argc, char **argv)
{
    uint8_t v;
    int r, i;

    (void)argc; (void)argv;
    bc_aw_power_enable();

    /* 干净复位 AW：PA02 低 -> 高，再等 50ms */
    HAL_GPIO_WritePin(hwp_gpio1, 2, GPIO_PIN_RESET);
    HAL_Delay_us(10000);
    HAL_GPIO_WritePin(hwp_gpio1, 2, GPIO_PIN_SET);
    HAL_Delay_us(50000);

    /* 官方手工模式 I2C3 读 AW（bl_i2c_* 同款序列） */
    HAL_PIN_Set(PAD_PA38, I2C3_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA20, I2C3_SDA, PIN_PULLUP, 1);
    if (0 == mm_init(hwp_i2c3))
    {
        uint8_t id = 0, p0 = 0;
        r = mm_rd(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_ID, &id);
        rt_kprintf("MM ID r=%d id=0x%02X PINR=%08X LCR=%08X SR=%08X\n",
                   r, id, (unsigned)hwp_hpsys_cfg->I2C3_PINR,
                   (unsigned)hwp_i2c3->LCR, (unsigned)hwp_i2c3->SR);
        r = mm_wr(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_P0_OUT, 0x10);
        rt_kprintf("MM wr P0=10 r=%d\n", r);
        r = mm_rd(hwp_i2c3, AW9523B_ADDR, AW9523B_REG_P0_OUT, &p0);
        rt_kprintf("MM rd P0 r=%d v=0x%02X\n", r, p0);
    }
    else
    {
        rt_kprintf("MM init fail\n");
    }

    /* 释放可能仍挂在 PA38/PA20 上的硬件 I2C3 */
    rt_kprintf("PINR I2C3=%08X I2C1=%08X I2C3_CR=%08X SR=%08X\n",
               (unsigned)hwp_hpsys_cfg->I2C3_PINR,
               (unsigned)hwp_hpsys_cfg->I2C1_PINR,
               (unsigned)hwp_i2c3->CR, (unsigned)hwp_i2c3->SR);
    hwp_hpsys_cfg->I2C3_PINR = 0;
    hwp_i2c3->CR = 0;
    HAL_Delay_us(100);

    si_scl_pad = PAD_PA38;
    si_sda_pad = PAD_PA20;
    si_pad_io(si_scl_pad, 0);
    si_pad_io(si_sda_pad, 0);
    si_w(si_scl_pad, 1); si_w(si_sda_pad, 1); HAL_Delay_us(50);

    /* 总线恢复：9 个时钟 + STOP，再用输入上拉看空闲电平 */
    for (i = 0; i < 9; i++)
    {
        si_w(si_scl_pad, 0); HAL_Delay_us(5);
        si_w(si_scl_pad, 1); HAL_Delay_us(5);
    }
    si_w(si_scl_pad, 0); HAL_Delay_us(5);
    si_pad_io(si_sda_pad, 0); si_w(si_sda_pad, 0); HAL_Delay_us(2);
    si_w(si_scl_pad, 1); HAL_Delay_us(5);
    si_w(si_sda_pad, 1); HAL_Delay_us(5);
    si_pad_io(si_sda_pad, 1);
    rt_kprintf("idle SCL=%d SDA=%d\n", si_r(si_scl_pad), si_r(si_sda_pad));

    /* 地址 strap 排查：AD0/AD1 组合对应 0x58..0x5B，旧猜测 0x2C/0x2D 也试 */
    {
        static const uint8_t cands[] = {0x58, 0x59, 0x5A, 0x5B, 0x2C, 0x2D};
        for (i = 0; i < (int)sizeof(cands); i++)
        {
            v = 0; r = si_read(cands[i], AW9523B_REG_ID, &v, 1);
            rt_kprintf("AW cand %02X r=%d id=%02X\n", cands[i], r, v);
        }
    }

    /* 先读 LM3630A(0x36) 验证读通路（官方启动时写过 0x00=1E 0x01=18 0x02=38） */
    rt_kprintf("LM3630A:");
    for (i = 0; i < 8; i++)
    {
        v = 0; r = si_read(0x36, (uint8_t)i, &v, 1);
        rt_kprintf(" %02X:%02X%s", i, v, r ? "!" : "");
    }
    rt_kprintf("\n");

    /* 再探测 AW，观察访问后 SDA 是否被拉死 */
    rt_kprintf("AW probe=%d\n", bc_i2c_probe(AW9523B_ADDR));
    si_pad_io(si_sda_pad, 1); HAL_Delay_us(5);
    rt_kprintf("SDA after AW probe=%d\n", si_r(si_sda_pad));
    si_pad_io(si_sda_pad, 0); si_w(si_sda_pad, 1);

    v = 0; r = si_read(AW9523B_ADDR, AW9523B_REG_ID, &v, 1);
    rt_kprintf("ID rss=%d 0x%02X\n", r, v);
    v = 0; r = si_read_ss(AW9523B_ADDR, AW9523B_REG_ID, &v, 1);
    rt_kprintf("ID ss=%d 0x%02X\n", r, v);

    /* AW 访问后再读 LM3630A，检查总线是否被拉死 */
    si_pad_io(si_sda_pad, 0); si_w(si_sda_pad, 1);
    v = 0; r = si_read(0x36, 0x02, &v, 1);
    rt_kprintf("LM3630A 02 after AW r=%d v=0x%02X\n", r, v);
    si_pad_io(si_sda_pad, 1); HAL_Delay_us(5);
    rt_kprintf("SDA after AW ops=%d\n", si_r(si_sda_pad));
    si_pad_io(si_sda_pad, 0); si_w(si_sda_pad, 1);

    return 0;
}
MSH_CMD_EXPORT(awtest, aw9523b diagnostic);

/* msh：tptest — 触摸 I2C1 探测（含 Goodix 复位/地址锁存时序） */
static int tp_probe_addr(uint8_t addr)
{
    I2C_TypeDef *i2c = hwp_i2c1;
    int nack;

    bc601_touch_bus_init();
    i2c->CR |= I2C_CR_IUE;
    i2c->SR = i2c->SR;
    i2c->DBR = (uint8_t)(addr << 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c))
    {
        i2c->CR &= ~I2C_CR_IUE;
        return -1;
    }
    nack = (i2c->SR & I2C_SR_NACK) ? 1 : 0;
    mm_wait_idle(i2c);
    i2c->CR &= ~I2C_CR_IUE;
    return nack ? 0 : 1;   /* 1 = 有 ACK */
}

static void tp_int_set(int v)
{
    GPIO_InitTypeDef c;
    HAL_PIN_Set(PAD_PA26, GPIO_A26, PIN_NOPULL, 1);
    c.Pin = 26; c.Mode = GPIO_MODE_OUTPUT; c.Pull = GPIO_NOPULL;
    HAL_RCC_EnableModule(RCC_MOD_GPIO1);
    HAL_GPIO_Init(hwp_gpio1, &c);
    HAL_GPIO_WritePin(hwp_gpio1, 26, v ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static int tptest(int argc, char **argv)
{
    uint8_t v[8];
    int a, r;

    (void)argc; (void)argv;

    /* 与 gt967 init 相同的复位/地址锁存时序（INT=PA26, 复位=AW pin13） */
    epd_touch_power_on();
    HAL_Delay_us(5000);
    tp_int_set(0);
    epd_touch_reset(0);
    rt_thread_mdelay(1);
    tp_int_set(1);
    rt_thread_mdelay(1);
    epd_touch_reset(1);
    rt_thread_mdelay(8);
    tp_int_set(0);
    rt_thread_mdelay(60);
    /* 释放 INT 引脚为输入上拉（芯片 INT 是输出，不能一直被主机拉低） */
    HAL_PIN_Set(PAD_PA26, GPIO_A26, PIN_PULLUP, 1);
    {
        GPIO_InitTypeDef c;
        c.Pin = 26; c.Mode = GPIO_MODE_INPUT; c.Pull = GPIO_PULLUP;
        HAL_GPIO_Init(hwp_gpio1, &c);
    }

    bc601_touch_bus_init();
    rt_kprintf("TP bus i2c1 ready\n");

    for (a = 0; a < 2; a++)
    {
        uint8_t addr = a ? 0x5D : 0x14;
        int ack = tp_probe_addr(addr);
        rt_kprintf("TP addr %02X ack=%d\n", addr, ack);
        if (ack != 1)
            continue;
        rt_memset(v, 0, sizeof(v));
        r = bc601_touch_read16(addr, 0x8144, v, 4);
        rt_kprintf("  reg8144 r=%d: %02X %02X %02X %02X\n", r, v[0], v[1], v[2], v[3]);
        rt_memset(v, 0, sizeof(v));
        r = bc601_touch_read16(addr, 0x814E, v, 1);
        rt_kprintf("  reg814E r=%d: %02X\n", r, v[0]);
        rt_memset(v, 0, sizeof(v));
        r = bc601_touch_read16(addr, 0x8040, v, 2);
        rt_kprintf("  reg8040 r=%d: %02X %02X\n", r, v[0], v[1]);
    }
    return 0;
}
MSH_CMD_EXPORT(tptest, touch i2c diagnostic);

/* gap_us < 0：重复 START；>=0：写寄存器后 STOP，等 gap_us 再 START 读 */
static int tp_dbg_read(uint8_t addr, uint16_t reg, int gap_us,
                       uint8_t *buf, int len, uint8_t *acks)
{
    I2C_TypeDef *i2c = hwp_i2c1;
    int i, n;

    bc601_touch_bus_init();
    i2c->CR |= I2C_CR_IUE;
    i2c->SR = i2c->SR;
    i2c->DBR = (uint8_t)(addr << 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    acks[0] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)(reg >> 8);
    i2c->TCR = I2C_TCR_TB;
    if (mm_wait_te(i2c)) goto fail;
    acks[1] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)reg;
    i2c->TCR = I2C_TCR_TB | (gap_us >= 0 ? I2C_TCR_STOP : 0);
    if (mm_wait_te(i2c)) goto fail;
    acks[2] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
    if (gap_us >= 0)
    {
        mm_wait_idle(i2c);
        HAL_Delay_us(gap_us);
    }
    i2c->SR = I2C_SR_TE;
    i2c->DBR = (uint8_t)((addr << 1) | 1);
    i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
    if (mm_wait_te(i2c)) goto fail;
    acks[3] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
    for (i = 0; i < len; i++)
    {
        int last = (i == len - 1);
        i2c->SR = I2C_SR_RF;
        i2c->TCR = I2C_TCR_TB | (last ? (I2C_TCR_STOP | I2C_TCR_NACK) : 0);
        n = 100000;
        while (n-- > 0)
            if (i2c->SR & I2C_SR_RF)
                break;
        if (n <= 0) goto fail;
        buf[i] = (uint8_t)i2c->DBR;
    }
    mm_wait_idle(i2c);
    i2c->CR &= ~I2C_CR_IUE;
    return 0;
fail:
    i2c->CR &= ~I2C_CR_IUE;
    return -1;
}

static int tpdbg(int argc, char **argv)
{
    static const int gaps[3] = {-1, 200, 5000};
    uint8_t v[8], ack[4];
    int g, i, r;

    (void)argc; (void)argv;
    epd_touch_power_on();
    HAL_Delay_us(2000);

    /* I2C1 空闲电平（GPIO 输入上拉） */
    HAL_PIN_Set(PAD_PA10, GPIO_A10, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA11, GPIO_A11, PIN_PULLUP, 1);
    {
        GPIO_InitTypeDef c;
        c.Pin = 10; c.Mode = GPIO_MODE_INPUT; c.Pull = GPIO_PULLUP;
        HAL_RCC_EnableModule(RCC_MOD_GPIO1);
        HAL_GPIO_Init(hwp_gpio1, &c);
        c.Pin = 11;
        HAL_GPIO_Init(hwp_gpio1, &c);
    }
    HAL_Delay_us(50);
    rt_kprintf("I2C1 idle SCL=%d SDA=%d\n",
               (int)HAL_GPIO_ReadPin(hwp_gpio1, 10),
               (int)HAL_GPIO_ReadPin(hwp_gpio1, 11));
    i2c1_touch_ready = 0;   /* 强制重新 mux 到 I2C 功能并初始化 */
    bc601_touch_bus_init();

    /* 同一总线的 FP9931 对照 */
    {
        uint8_t fv = 0;
        int rf = mm_rd(hwp_i2c1, FP9931_ADDR, FP_REG_TEMP, &fv);
        rt_kprintf("FP9931 temp r=%d v=%d\n", rf, (int)(int8_t)fv);
    }

    for (g = 0; g < 3; g++)
    {
        rt_memset(v, 0, sizeof(v));
        rt_memset(ack, 0, sizeof(ack));
        r = tp_dbg_read(0x5D, 0x8144, gaps[g], v, 4, ack);
        rt_kprintf("gap=%d r=%d acks=%d%d%d%d data=%02X %02X %02X %02X\n",
                   gaps[g], r, ack[0], ack[1], ack[2], ack[3],
                   v[0], v[1], v[2], v[3]);
    }
    /* 对照：只发低字节寄存器 */
    {
        I2C_TypeDef *i2c = hwp_i2c1;
        int n;
        rt_memset(v, 0, sizeof(v));
        i2c->CR |= I2C_CR_IUE;
        i2c->SR = i2c->SR;
        i2c->DBR = (uint8_t)(0x5D << 1);
        i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
        mm_wait_te(i2c);
        ack[0] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
        i2c->SR = I2C_SR_TE;
        i2c->DBR = 0x4E;
        i2c->TCR = I2C_TCR_TB;
        mm_wait_te(i2c);
        ack[1] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
        i2c->SR = I2C_SR_TE;
        i2c->DBR = (uint8_t)((0x5D << 1) | 1);
        i2c->TCR = I2C_TCR_TB | I2C_TCR_START;
        mm_wait_te(i2c);
        ack[2] = (i2c->SR & I2C_SR_NACK) ? 0 : 1;
        for (i = 0; i < 2; i++)
        {
            i2c->SR = I2C_SR_RF;
            i2c->TCR = I2C_TCR_TB | ((i == 1) ? (I2C_TCR_STOP | I2C_TCR_NACK) : 0);
            n = 100000;
            while (n-- > 0)
                if (i2c->SR & I2C_SR_RF)
                    break;
            if (n <= 0) break;
            v[i] = (uint8_t)i2c->DBR;
        }
        i2c->CR &= ~I2C_CR_IUE;
        rt_kprintf("8bit-reg acks=%d%d%d data=%02X %02X\n", ack[0], ack[1], ack[2], v[0], v[1]);
    }
    return 0;
}
MSH_CMD_EXPORT(tpdbg, touch read protocol debug);

/* msh：tprt — 用 RT-Thread 硬件 i2c1 驱动读触摸（官方同款路径） */
#ifdef RT_USING_I2C
static int tprt(int argc, char **argv)
{
    struct rt_i2c_bus_device *bus;
    struct rt_i2c_configuration cfg;
    struct rt_i2c_msg m[2];
    uint8_t regw[2], v, b[4];
    int n;

    (void)argc; (void)argv;

    /* 完全复刻官方 gt6972 init：pin4 上电 -> 20ms -> pin13 复位脉冲 -> 150ms */
    epd_touch_power_on();
    rt_thread_mdelay(20);
    epd_touch_reset(0);
    rt_thread_mdelay(10);
    epd_touch_reset(1);
    rt_thread_mdelay(150);

    /* INT(PA26) 置输入上拉，不主动驱动 */
    HAL_PIN_Set(PAD_PA26, GPIO_A26, PIN_PULLUP, 1);
    {
        GPIO_InitTypeDef c;
        c.Pin = 26; c.Mode = GPIO_MODE_INPUT; c.Pull = GPIO_PULLUP;
        HAL_RCC_EnableModule(RCC_MOD_GPIO1);
        HAL_GPIO_Init(hwp_gpio1, &c);
    }
    rt_kprintf("TP init seq done, INT(PA26)=%d\n",
               (int)HAL_GPIO_ReadPin(hwp_gpio1, 26));

    bus = (struct rt_i2c_bus_device *)rt_device_find("i2c1");
    if (!bus)
    {
        rt_kprintf("no i2c1 device\n");
        return 0;
    }
    rt_device_open((rt_device_t)bus, RT_DEVICE_FLAG_RDWR);
    cfg.mode = 0; cfg.addr = 0; cfg.timeout = 500; cfg.max_hz = 400000;
    rt_i2c_configure(bus, &cfg);

    regw[0] = 0x81; regw[1] = 0x4E;
    v = 0;
    m[0].addr = 0x5D; m[0].flags = RT_I2C_WR; m[0].buf = regw; m[0].len = 2;
    m[1].addr = 0x5D; m[1].flags = RT_I2C_RD; m[1].buf = &v;   m[1].len = 1;
    n = rt_i2c_transfer(bus, m, 2);
    rt_kprintf("RT i2c 2B 814E n=%d v=0x%02X\n", n, v);

    /* 官方同款：4 字节寄存器（00 00 reg_hi reg_lo） */
    {
        uint8_t reg4[4] = {0x00, 0x00, 0x81, 0x4E};
        v = 0;
        m[0].buf = reg4; m[0].len = 4;
        n = rt_i2c_transfer(bus, m, 2);
        rt_kprintf("RT i2c 4B 814E n=%d v=0x%02X\n", n, v);

        reg4[2] = 0x81; reg4[3] = 0x40;   /* config version */
        rt_memset(b, 0, sizeof(b));
        m[1].buf = b; m[1].len = 4;
        n = rt_i2c_transfer(bus, m, 2);
        rt_kprintf("RT i2c 4B 8140 n=%d: %02X %02X %02X %02X\n", n, b[0], b[1], b[2], b[3]);

        reg4[2] = 0x81; reg4[3] = 0x44;   /* firmware version */
        rt_memset(b, 0, sizeof(b));
        n = rt_i2c_transfer(bus, m, 2);
        rt_kprintf("RT i2c 4B 8144 n=%d: %02X %02X %02X %02X\n", n, b[0], b[1], b[2], b[3]);
    }

    regw[0] = 0x81; regw[1] = 0x44;
    rt_memset(b, 0, sizeof(b));
    m[0].buf = regw; m[0].len = 2;
    m[1].buf = b; m[1].len = 4;
    n = rt_i2c_transfer(bus, m, 2);
    rt_kprintf("RT i2c 2B 8144 n=%d: %02X %02X %02X %02X\n", n, b[0], b[1], b[2], b[3]);

    /* 完全复刻官方第一次读：32 位大端地址 0x00010070，读 256 字节 IC info */
    {
        static uint8_t info[256];
        uint8_t addr4[4] = {0x00, 0x01, 0x00, 0x70};
        int i;
        rt_memset(info, 0, sizeof(info));
        m[0].buf = addr4; m[0].len = 4;
        m[1].buf = info;  m[1].len = 256;
        n = rt_i2c_transfer(bus, m, 2);
        rt_kprintf("ICINFO n=%d\n", n);
        for (i = 0; i < 256; i += 16)
        {
            rt_kprintf("%02X: %02X %02X %02X %02X %02X %02X %02X %02X  %02X %02X %02X %02X %02X %02X %02X %02X\n",
                       i, info[i], info[i+1], info[i+2], info[i+3], info[i+4], info[i+5], info[i+6], info[i+7],
                       info[i+8], info[i+9], info[i+10], info[i+11], info[i+12], info[i+13], info[i+14], info[i+15]);
        }
    }
    return 0;
}
MSH_CMD_EXPORT(tprt, touch rt-i2c test);
#endif /* RT_USING_I2C */

/* msh：awhwtest — 用官方同款硬件 I2C3 (HAL_I2C) 访问 AW9523B */
static int awhwtest(int argc, char **argv)
{
    static I2C_HandleTypeDef h;
    uint8_t v = 0, b = 0;
    HAL_StatusTypeDef st;

    (void)argc; (void)argv;
    bc_aw_power_enable();

    /* 给 AW 一个干净的上电复位：PA02 低 -> 高 */
    HAL_GPIO_WritePin(hwp_gpio1, 2, GPIO_PIN_RESET);
    HAL_Delay_us(20000);
    HAL_GPIO_WritePin(hwp_gpio1, 2, GPIO_PIN_SET);
    HAL_Delay_us(30000);

    HAL_PIN_Set(PAD_PA38, I2C3_SCL, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA20, I2C3_SDA, PIN_PULLUP, 1);
    rt_kprintf("PINR=%08X\n", (unsigned)hwp_hpsys_cfg->I2C3_PINR);

    rt_memset(&h, 0, sizeof(h));
    h.Instance = hwp_i2c3;
    h.Mode = HAL_I2C_MODE_MASTER;
    h.Init.ClockSpeed = 400000;
    h.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    h.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    HAL_RCC_EnableModule(RCC_MOD_I2C3);
    st = HAL_I2C_Init(&h);
    rt_kprintf("HW init st=%d mode=0x%02X LCR=%08X WCR=%08X CR=%08X RCCR=%08X\n",
               (int)st, (unsigned)h.Mode,
               (unsigned)hwp_i2c3->LCR, (unsigned)hwp_i2c3->WCR,
               (unsigned)hwp_i2c3->CR, (unsigned)hwp_i2c3->RCCR);

    /* 100kHz 再试一次 */
    h.Init.ClockSpeed = 100000;
    st = HAL_I2C_Init(&h);
    v = 0;
    st = HAL_I2C_Mem_Read(&h, AW9523B_ADDR, AW9523B_REG_ID, I2C_MEMADD_SIZE_8BIT,
                          &v, 1, 1000);
    rt_kprintf("HW@100k ID st=%d err=%08X v=0x%02X LCR=%08X SR=%08X\n",
               (int)st, (unsigned)h.ErrorCode, v,
               (unsigned)hwp_i2c3->LCR, (unsigned)hwp_i2c3->SR);
    h.Init.ClockSpeed = 400000;
    st = HAL_I2C_Init(&h);

    st = HAL_I2C_Mem_Read(&h, AW9523B_ADDR, AW9523B_REG_ID, I2C_MEMADD_SIZE_8BIT,
                          &v, 1, 1000);
    rt_kprintf("HW ID st=%d err=%08X v=0x%02X\n", (int)st, (unsigned)h.ErrorCode, v);

    /* 硬件 I2C 全地址扫描（对每个地址读 1 字节，HAL_OK 表示有 ACK） */
    {
        int addr, n = 0;
        rt_kprintf("HW scan:");
        for (addr = 0x08; addr <= 0x77; addr++)
        {
            v = 0;
            st = HAL_I2C_Mem_Read(&h, (uint16_t)addr, 0x00, I2C_MEMADD_SIZE_8BIT,
                                  &v, 1, 20);
            if (st == HAL_OK)
            {
                rt_kprintf(" %02X", addr);
                n++;
            }
        }
        if (!n) rt_kprintf(" (none)");
        rt_kprintf("\n");
    }

    b = 0x10;
    st = HAL_I2C_Mem_Write(&h, AW9523B_ADDR, AW9523B_REG_P0_OUT, I2C_MEMADD_SIZE_8BIT,
                           &b, 1, 1000);
    rt_kprintf("HW wr P0 st=%d\n", (int)st);
    v = 0;
    st = HAL_I2C_Mem_Read(&h, AW9523B_ADDR, AW9523B_REG_P0_OUT, I2C_MEMADD_SIZE_8BIT,
                          &v, 1, 1000);
    rt_kprintf("HW rd P0 st=%d v=0x%02X\n", (int)st, v);
    return 0;
}
MSH_CMD_EXPORT(awhwtest, aw9523b hardware i2c diagnostic);

/* msh：light <cold 0-100> [warm 0-100] —— 前光亮度/色温 */
static int light_parse(const char *s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return v;
}

static int light(int argc, char **argv)
{
    int cold = 40, warm = 40;
    uint8_t v0 = 0, v3 = 0, v4 = 0;
    int r0, r3, r4;

    if (argc >= 2)
        cold = light_parse(argv[1]);
    if (argc >= 3)
        warm = light_parse(argv[2]);
    bc601_frontlight_apply(cold, warm);
    r0 = mm_rd(hwp_i2c3, LM3630A_ADDR, 0x00, &v0);
    r3 = mm_rd(hwp_i2c3, LM3630A_ADDR, 0x03, &v3);
    r4 = mm_rd(hwp_i2c3, LM3630A_ADDR, 0x04, &v4);
    rt_kprintf("frontlight brightness=%d warm=%d\n", cold, warm);
    rt_kprintf("bl r=%d,%d,%d reg0=%02X reg3=%02X reg4=%02X\n", r0, r3, r4, v0, v3, v4);
    return 0;
}
MSH_CMD_EXPORT(light, frontlight: light cold0-100 warm0-100);

/* msh：blreg <hex> —— 读 LM3630A 寄存器 */
static int blreg(int argc, char **argv)
{
    uint8_t v = 0;
    int r, reg = 0;
    const char *s;

    if (argc < 2)
    {
        rt_kprintf("usage: blreg <reg_hex>\n");
        return 0;
    }
    s = argv[1];
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    while (*s)
    {
        int c = *s++;
        if (c >= '0' && c <= '9') reg = reg * 16 + (c - '0');
        else if (c >= 'a' && c <= 'f') reg = reg * 16 + (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') reg = reg * 16 + (c - 'A' + 10);
        else break;
    }
    r = mm_rd(hwp_i2c3, LM3630A_ADDR, (uint8_t)reg, &v);
    rt_kprintf("BLREAD r=%d reg[0x%02X]=0x%02X\n", r, reg, v);
    return 0;
}
MSH_CMD_EXPORT(blreg, backlight register read);
/* msh：blwr <reg_hex> <val_hex> —— 直接写 LM3630A 寄存器（排障用） */
static int blwr(int argc, char **argv)
{
    uint8_t v = 0;
    int reg = 0, val = 0, r;
    static const char *hx[2] = {0, 0};
    if (argc < 3) { rt_kprintf("usage: blwr <reg_hex> <val_hex>\n"); return 0; }
    hx[0] = argv[1]; hx[1] = argv[2];
    for (int i = 0; i < 2; i++)
    {
        const char *s = hx[i];
        int x = 0;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
        while (*s)
        {
            int c = *s++;
            if (c >= '0' && c <= '9') x = x * 16 + (c - '0');
            else if (c >= 'a' && c <= 'f') x = x * 16 + (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') x = x * 16 + (c - 'A' + 10);
            else break;
        }
        if (i == 0) reg = x; else val = x;
    }
    i2c3_lock_take();
    r = mm_wr(hwp_i2c3, LM3630A_ADDR, (uint8_t)reg, (uint8_t)val);
    i2c3_lock_give();
    mm_rd(hwp_i2c3, LM3630A_ADDR, (uint8_t)reg, &v);
    rt_kprintf("BLWR r=%d reg[0x%02X]<=0x%02X read=0x%02X\n", r, reg, val, v);
    return 0;
}
MSH_CMD_EXPORT(blwr, backlight register write);


/* msh：touchdbg on/off + touchdump —— 离线记录触摸状态到 RAM
 * 用法：串口接着时 touchdbg on -> 拔磁铁点屏幕 -> 插回磁铁 -> touchdump */
#define TOUCHLOG_MAX 256
struct touchlog_rec
{
    uint32_t tick;
    uint8_t  pa26;
    uint8_t  st;
    uint8_t  b1, b2, b8;
    uint8_t  xl, xh, yl, yh;
    int8_t   r;
};

static struct touchlog_rec tlog[TOUCHLOG_MAX];
static volatile int tlog_w;
static volatile uint32_t tlog_total;
static volatile int touchdbg_run;
static int touch_dbg_started;
static struct rt_thread touch_dbg_thread_obj;
ALIGN(4) static rt_uint8_t touch_dbg_stack[1536];

static void touch_dbg_thread_entry(void *arg)
{
    uint8_t b[26];
    int last = -1;
    uint32_t hb = 0;

    (void)arg;
    /* 不要重配 PA26：HAL_GPIO_Init(INPUT) 会清掉触摸中断使能 */
    bc601_touch_bus_init();

    while (1)
    {
        int r, b0;
        if (!touchdbg_run)
        {
            rt_thread_mdelay(100);
            continue;
        }
        rt_memset(b, 0, sizeof(b));
        r = bc601_touch_read32(0x00010274u, b, 26);
        tlog_total++;
        b0 = (r == 0) ? b[0] : -1;

        if (1)
        {
            struct touchlog_rec *rec = &tlog[tlog_w & (TOUCHLOG_MAX - 1)];
            last = b0;
            hb = rt_tick_get();
            rec->tick = hb;
            rec->pa26 = (uint8_t)HAL_GPIO_ReadPin(hwp_gpio1, 26);
            rec->st = (uint8_t)b0;
            rec->b1 = b[1]; rec->b2 = b[2]; rec->b8 = b[8];
            rec->xl = b[10]; rec->xh = b[11]; rec->yl = b[12]; rec->yh = b[13];
            rec->r = (int8_t)r;
            tlog_w++;
        }
        rt_thread_mdelay(100);
    }
}

static int touchdbg(int argc, char **argv)
{
    if (argc < 2)
    {
        rt_kprintf("usage: touchdbg on|off\n");
        return 0;
    }
    if (argv[1][0] == 'o' && argv[1][1] == 'n')
    {
        if (!touch_dbg_started)
        {
            rt_thread_init(&touch_dbg_thread_obj, "tdbg", touch_dbg_thread_entry, RT_NULL,
                           touch_dbg_stack, sizeof(touch_dbg_stack),
                           RT_THREAD_PRIORITY_HIGH + RT_THREAD_PRIORITY_HIGHER * 3,
                           RT_THREAD_TICK_DEFAULT);
            rt_thread_startup(&touch_dbg_thread_obj);
            touch_dbg_started = 1;
        }
        touchdbg_run = 1;
        rt_kprintf("touchdbg on\n");
    }
    else
    {
        touchdbg_run = 0;
        rt_kprintf("touchdbg off\n");
    }
    return 0;
}
MSH_CMD_EXPORT(touchdbg, touch on-device logger);

static int touchdump(int argc, char **argv)
{
    int n = tlog_w;
    int start = (n > TOUCHLOG_MAX) ? n - TOUCHLOG_MAX : 0;
    int i;
    (void)argc; (void)argv;
    rt_kprintf("touchdump: total=%u rec=%d..%d\n", (unsigned)tlog_total, start, n);
    for (i = start; i < n; i++)
    {
        struct touchlog_rec *rec = &tlog[i & (TOUCHLOG_MAX - 1)];
        rt_kprintf("[%u] pa26=%d st=%02X b1=%02X b2=%02X b8=%02X r=%d x=%d y=%d\n",
                   (unsigned)rec->tick, rec->pa26, rec->st, rec->b1, rec->b2, rec->b8, rec->r,
                   rec->xl | (rec->xh << 8), rec->yl | (rec->yh << 8));
    }
    return 0;
}
MSH_CMD_EXPORT(touchdump, dump touch log);

/* msh：tpstat —— GT967 驱动内部计数 + 最近一包原始数据 */
extern volatile unsigned bc601_tp_irq_cnt;
extern volatile unsigned bc601_tp_read_cnt, bc601_tp_err_cnt, bc601_tp_cks_bad;
extern volatile unsigned bc601_tp_down_cnt, bc601_tp_up_cnt;
extern uint8_t bc601_tp_last[26];
extern volatile unsigned bc601_ui_calls, bc601_ui_downs, bc601_ui_ups, bc601_ui_hits;
extern volatile int bc601_ui_last_x, bc601_ui_last_y, bc601_ui_last_evt, bc601_ui_last_action;

static int tpstat(int argc, char **argv)
{
    int i;
    (void)argc; (void)argv;
    rt_kprintf("tpstat irq=%u read=%u err=%u cksbad=%u down=%u up=%u\n",
               bc601_tp_irq_cnt, bc601_tp_read_cnt, bc601_tp_err_cnt,
               bc601_tp_cks_bad, bc601_tp_down_cnt, bc601_tp_up_cnt);
    rt_kprintf("ui calls=%u down=%u up=%u hits=%u last=(%d,%d) evt=%d act=%d\n",
               bc601_ui_calls, bc601_ui_downs, bc601_ui_ups, bc601_ui_hits,
               bc601_ui_last_x, bc601_ui_last_y, bc601_ui_last_evt,
               bc601_ui_last_action);
    rt_kprintf("last:");
    for (i = 0; i < 26; i++)
        rt_kprintf(" %02X", bc601_tp_last[i]);
    rt_kprintf("\n");
    return 0;
}
MSH_CMD_EXPORT(tpstat, gt967 touch driver stats);

/* msh：fbhist —— UI 帧缓冲 / 混合帧缓冲的灰阶分布（验证 A4 是否真正生效） */
extern void sf32_fb_histogram(void);
extern const uint8_t *epd_display_mixed_buffer(void);
extern uint32_t epd_display_mixed_size(void);

static int fbhist(int argc, char **argv)
{
    const uint8_t *m;
    uint32_t n, i;
    uint32_t h[16] = {0};
    uint32_t same = 0;

    (void)argc; (void)argv;
    sf32_fb_histogram();
    m = epd_display_mixed_buffer();
    n = epd_display_mixed_size();
    for (i = 0; i < n; i++)
    {
        h[m[i] & 0x0F]++;
        h[m[i] >> 4]++;
        if ((m[i] >> 4) == (m[i] & 0x0F))
            same++;
    }
    rt_kprintf("mixed (%u px):", (unsigned)(n * 2));
    for (i = 0; i < 16; i++)
        rt_kprintf(" %u=%u", (unsigned)i, (unsigned)h[i]);
    rt_kprintf(" same=%u\n", (unsigned)same);
    return 0;
}
MSH_CMD_EXPORT(fbhist, framebuffer gray histogram);


/* msh：fullref on|off —— 强制每次刷新都用全刷波形（对比灰阶细腻度） */
extern void epd_display_set_always_full(int on);

static int fullref(int argc, char **argv)
{
    int on;
    if (argc < 2)
    {
        rt_kprintf("usage: fullref on|off\n");
        return 0;
    }
    on = (argv[1][0] == 'o' && (argv[1][1] == 'n' || argv[1][1] == 'N'));
    epd_display_set_always_full(on);
    rt_kprintf("always full refresh: %s\n", on ? "on" : "off");
    return 0;
}
MSH_CMD_EXPORT(fullref, force full EPD waveform);

/* msh：fbdump <x> <y> <w> <h> —— 以 UI 坐标打印帧缓冲区域（0=空白，F=全黑，其余为灰阶） */
extern int sf32_fb_get_px(int x, int y);

static int fb_num(const char *s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9')
    {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static int fbdump(int argc, char **argv)
{
    int x, y, w, h, xx, yy;
    if (argc < 5)
    {
        rt_kprintf("usage: fbdump <x> <y> <w> <h>\n");
        return 0;
    }
    x = fb_num(argv[1]); y = fb_num(argv[2]);
    w = fb_num(argv[3]); h = fb_num(argv[4]);
    if (w > 240) w = 240;
    if (h > 100) h = 100;
    rt_kprintf("fbdump (%d,%d) %dx%d\n", x, y, w, h);
    for (yy = 0; yy < h; yy++)
    {
        rt_kprintf("%4d ", y + yy);
        for (xx = 0; xx < w; xx++)
        {
            int v = sf32_fb_get_px(x + xx, y + yy);
            if (v < 0) rt_kprintf("?");
            else if (v == 0) rt_kprintf(" ");
            else if (v == 15) rt_kprintf("F");
            else rt_kprintf("%X", v);
        }
        rt_kprintf("\n");
    }
    return 0;
}
MSH_CMD_EXPORT(fbdump, dump framebuffer region);

/* msh：fbink <y0> <y1> —— 统计 UI 行区间内的纯黑像素包围盒与数量。
 * 用来在不开相机的情况下确认「大字号时钟到底画出来了没有」。 */
static int fbink(int argc, char **argv)
{
    int y0, y1, x, y;
    int minx = 99999, maxx = -1, miny = 99999, maxy = -1, n = 0;
    if (argc < 3)
    {
        rt_kprintf("usage: fbink <y0> <y1>\n");
        return 0;
    }
    y0 = fb_num(argv[1]);
    y1 = fb_num(argv[2]);
    for (y = y0; y <= y1; y++)
    {
        for (x = 0; x < 758; x++)
        {
            if (sf32_fb_get_px(x, y) == 0)
            {
                n++;
                if (x < minx) minx = x;
                if (x > maxx) maxx = x;
                if (y < miny) miny = y;
                if (y > maxy) maxy = y;
            }
        }
    }
    if (n == 0)
    {
        rt_kprintf("fbink y=%d..%d: no black pixel\n", y0, y1);
        return 0;
    }
    rt_kprintf("fbink y=%d..%d: n=%d bbox x=%d..%d y=%d..%d h=%d w=%d\n",
               y0, y1, n, minx, maxx, miny, maxy, maxy - miny + 1, maxx - minx + 1);
    return 0;
}
MSH_CMD_EXPORT(fbink, black pixel bbox in row range);

/* msh：mixdump x y w h —— 读波形混合缓冲（旧值|新值）在 UI 坐标区域内的暗像素，
 * 用于对比"UI 帧缓冲干净但屏幕显示多余内容"的问题 */
static int mixdump(int argc, char **argv)
{
    const uint8_t *m = epd_display_mixed_buffer();
    int x, y, w, h, xx, yy;

    if (argc < 5 || !m)
    {
        rt_kprintf("usage: mixdump <x> <y> <w> <h>\n");
        return 0;
    }
    x = fb_num(argv[1]); y = fb_num(argv[2]);
    w = fb_num(argv[3]); h = fb_num(argv[4]);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (x + w > 758) w = 758 - x;     /* UI x → 面板行数 */
    if (y + h > 1024) h = 1024 - y;   /* UI y → 面板每行像素数 */
    for (yy = y; yy < y + h; yy++)
    {
        int nnew = 0, nold = 0, first = -1, last = -1;
        for (xx = x; xx < x + w; xx++)
        {
            /* 与 sf32_fb_get_px 相同的旋转映射：行=EPD_HEIGHT-1-x，列=y */
            uint8_t v = m[(size_t)(758 - 1 - xx) * 1024 + yy];
            if ((v & 0x0F) != 0x0F)
            {
                nnew++;
                if (first < 0) first = xx;
                last = xx;
            }
            if ((v >> 4) != 0x0F) nold++;
        }
        if (nnew || nold)
            rt_kprintf("y=%d new_dark=%d x[%d..%d] old_dark=%d\n",
                       yy, nnew, first, last, nold);
    }
    rt_kprintf("mixdump done\n");
    return 0;
}
MSH_CMD_EXPORT(mixdump, dump mixed waveform buffer region);

/* msh：fbblack <y0> <y1> —— 在指定 UI 行画全宽黑带并刷屏（诊断底部条带） */
extern void sf32_fb_black_bar(int y0, int y1);

static int fbblack(int argc, char **argv)
{
    if (argc < 3)
    {
        rt_kprintf("usage: fbblack <y0> <y1> [wave 0=full 1=gl16 2=fast]\n");
        return 0;
    }
    {
        extern void sf32_fb_black_bar_wave(int, int, int);
        int wave = (argc > 3) ? fb_num(argv[3]) : 0;
        sf32_fb_black_bar_wave(fb_num(argv[1]), fb_num(argv[2]), wave);
    }
    return 0;
}
MSH_CMD_EXPORT(fbblack, paint black band);

/* msh：fptemp —— 用 RT i2c1 读 FP9931 寄存器 0x00..0x07（官方同款读法） */
#ifdef RT_USING_I2C
static int fptemp(int argc, char **argv)
{
    struct rt_i2c_bus_device *bus;
    struct rt_i2c_configuration cfg;
    struct rt_i2c_msg m[2];
    uint8_t reg, v;
    int n;

    (void)argc; (void)argv;
    bus = (struct rt_i2c_bus_device *)rt_device_find("i2c1");
    if (!bus)
    {
        rt_kprintf("no i2c1 device\n");
        return 0;
    }
    rt_device_open((rt_device_t)bus, RT_DEVICE_FLAG_RDWR);
    cfg.mode = 0; cfg.addr = 0; cfg.timeout = 500; cfg.max_hz = 400000;
    rt_i2c_configure(bus, &cfg);

    /* 温度寄存器可能要求 EPD 电源轨打开：短暂使能 PMIC_EN/EN_ST 再读 */
    oedtps_source_gate_enable();
    oedtps_vcom_enable();
    rt_thread_mdelay(100);

    for (reg = 0; reg < 8; reg++)
    {
        v = 0;
        rt_memset(m, 0, sizeof(m));
        m[0].addr = 0x18; m[0].flags = RT_I2C_WR; m[0].buf = &reg; m[0].len = 1;
        m[1].addr = 0x18; m[1].flags = RT_I2C_RD; m[1].buf = &v;   m[1].len = 1;
        n = rt_i2c_transfer(bus, m, 2);
        rt_kprintf("FP[%02X] n=%d v=0x%02X(%d)\n", reg, n, v, (int)(int8_t)v);
    }

    oedtps_source_gate_disable();
    oedtps_vcom_disable();
    return 0;
}
MSH_CMD_EXPORT(fptemp, fp9931 rt-i2c register probe);
#endif /* RT_USING_I2C */

/* msh：ftglyph <hex codepoint> —— 查看 FreeType 字形覆盖率
 * FreeType 渲染需要较大栈，tshell 只有 4KB，会硬 fault；这里用 16KB 线程跑。 */
extern void epd_font_ft_debug_glyph(uint32_t codepoint);

#ifdef SOC_BF0_HCPU
static uint32_t ftg_cp;
static rt_sem_t ftg_sem;
static struct rt_thread ftg_thread_obj;
ALIGN(4) static rt_uint8_t ftg_stack[16384];

static void ftg_entry(void *arg)
{
    (void)arg;
    epd_font_ft_debug_glyph(ftg_cp);
    rt_sem_release(ftg_sem);
}

static int ftglyph(int argc, char **argv)
{
    uint32_t cp = 0;
    const char *s;

    if (argc < 2)
    {
        rt_kprintf("usage: ftglyph <hex cp>\n");
        return 0;
    }
    s = argv[1];
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    while (*s)
    {
        int v;
        if (*s >= '0' && *s <= '9') v = *s - '0';
        else if (*s >= 'a' && *s <= 'f') v = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'F') v = *s - 'A' + 10;
        else break;
        cp = (cp << 4) | (uint32_t)v;
        s++;
    }
    ftg_cp = cp;
    if (!ftg_sem)
        ftg_sem = rt_sem_create("ftg", 0, RT_IPC_FLAG_FIFO);
    rt_thread_init(&ftg_thread_obj, "ftg", ftg_entry, RT_NULL,
                   ftg_stack, sizeof(ftg_stack), 20, 10);
    rt_thread_startup(&ftg_thread_obj);
    rt_sem_take(ftg_sem, rt_tick_from_millisecond(5000));
    return 0;
}
MSH_CMD_EXPORT(ftglyph, freetype glyph dump);
#endif /* SOC_BF0_HCPU */

#endif /* bc_601 */
