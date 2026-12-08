/* ink_hal.h —— 硬件抽象层统一声明
 *
 * 分层约定：svc/drv/ui/app 只允许通过这里访问硬件，禁止直接碰寄存器。
 * 这样做的收益是主机侧可以用「内存模拟的 NAND / 寄存器 / 可控时钟」把整条
 * 业务链跑起来（总览 P5「可验证」），而不需要真板。
 *
 * 实现有两个：
 *   src/hal/hal_host.c       —— 主机桩，行为可注入、可断言
 *   src/hal/hal_sf32lb52x.c  —— 目标寄存器级草图
 */
#ifndef INK601_HAL_INK_HAL_H
#define INK601_HAL_INK_HAL_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

/* ---- 初始化 ---- */
void ink_hal_init(void);

/* ---- 时间 ---- */
uint32_t ink_hal_tick_ms(void);
void ink_hal_delay_ms(uint32_t ms);
void ink_hal_delay_us(uint32_t us);
/* RTC：UTC 秒。standby 唤醒后靠它判断是否跨天（阅读统计、日历）。 */
uint64_t ink_hal_rtc_now(void);
ink_err_t ink_hal_rtc_set_now(uint64_t utc_s);
ink_err_t ink_hal_rtc_set_alarm(uint64_t utc_s, uint16_t period_s);
ink_err_t ink_hal_rtc_clear_alarm(void);

/* ---- GPIO ---- */
typedef enum {
    INK_GPIO_INPUT = 0,
    INK_GPIO_OUTPUT = 1,
    INK_GPIO_INPUT_PULLUP = 2,
    INK_GPIO_INPUT_PULLDOWN = 3
} ink_gpio_mode_t;

typedef enum {
    INK_GPIO_IRQ_RISING = 0,
    INK_GPIO_IRQ_FALLING = 1,
    INK_GPIO_IRQ_BOTH = 2
} ink_gpio_edge_t;

ink_err_t ink_hal_gpio_config(uint8_t pin, ink_gpio_mode_t mode);
ink_err_t ink_hal_gpio_write(uint8_t pin, uint8_t level);
ink_err_t ink_hal_gpio_read(uint8_t pin, uint8_t *level);
ink_err_t ink_hal_gpio_irq(uint8_t pin, ink_gpio_edge_t edge, bool enable);

/* ---- I2C ---- */
ink_err_t ink_hal_i2c_write(uint8_t bus, uint8_t addr, const uint8_t *buf, uint16_t len);
ink_err_t ink_hal_i2c_read(uint8_t bus, uint8_t addr, uint8_t *buf, uint16_t len);
ink_err_t ink_hal_i2c_write_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val);
ink_err_t ink_hal_i2c_read_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t *val);

/* ---- ADC ---- */
/* GPADC1：ch7 = 电池电压。返回 mV。 */
ink_err_t ink_hal_adc_read_mv(uint8_t channel, uint16_t *mv);

/* ---- PMU / 低功耗 ---- */
/* mode 取 INK_HW_PMU_SLEEP_*：写 PMU[0x500C0000] 1=light 2=deep 3=standby。 */
ink_err_t ink_hal_pmu_enter(uint8_t mode);
/* AON 唤醒源编号 → 寄存器地址 + 掩码。
 * 0-15 → 0x500C0020 位图；16-20 → 0x500C0028 的 3bit 字段。
 * 超出 0-20（例如触摸 PA26）返回 INK_ERR_WAKE_UNSUPPORTED。 */
ink_err_t ink_hal_pmu_aon_map(uint8_t aon_src, uint32_t *out_addr, uint32_t *out_mask);
/* 配置 AON 唤醒源。触摸（PA26）不在 0-20 范围内，传入触摸源返回
 * INK_ERR_WAKE_UNSUPPORTED —— 这是硬件事实，不是可绕过的软件限制。 */
ink_err_t ink_hal_pmu_wake_enable(uint8_t aon_src, bool enable);
uint32_t ink_hal_pmu_wake_reg_addr(uint8_t aon_src, uint32_t *mask);

/* ---- 内存 ---- */
void *ink_hal_psram_alloc(size_t n);
void ink_hal_psram_free(void *p);
void *ink_hal_sram_alloc(size_t n); /* retention SRAM */
void ink_hal_sram_free(void *p);

/* ---- D-Cache 一致性（ADR-06 的核心） ----
 * 任何 DMA/外设可见的缓冲都必须显式 clean（CPU 写 → 外设读）
 * 或 invalidate（外设写 → CPU 读）。字形缓存把它们封装在取字形接口内部，
 * 调用方不可能漏掉 —— 这正是原厂「雪花」的根因之一。 */
void ink_hal_dcache_clean(const void *addr, size_t len);
void ink_hal_dcache_invalidate(void *addr, size_t len);
void ink_hal_dcache_clean_all(void);

/* ---- NAND ---- */
ink_err_t ink_hal_nand_read(uint32_t addr, void *buf, size_t len);
ink_err_t ink_hal_nand_write(uint32_t addr, const void *buf, size_t len);
ink_err_t ink_hal_nand_erase(uint32_t addr, size_t len);
ink_err_t ink_hal_nand_read_id(uint8_t id[3]);

/* ---- 随机（ADR-10：全固件禁用 rand()） ---- */
ink_err_t ink_hal_trng_read(void *buf, size_t len);

/* ---- 硬件 CRC（与 ink_crc32 软件实现等价，用于大块加速） ---- */
uint32_t ink_hal_crc32(const void *buf, size_t len, uint32_t seed);

/* ---- 互斥锁（ADR-13：原厂缺失的部分） ---- */
typedef struct {
    volatile uint32_t state;
} ink_hal_mutex_t;

void ink_hal_mutex_lock(ink_hal_mutex_t *m);
void ink_hal_mutex_unlock(ink_hal_mutex_t *m);

/* ---- 线程 ---- */
typedef void (*ink_thread_entry_t)(void *arg);
ink_err_t ink_hal_thread_create(const char *name, ink_thread_entry_t entry, void *arg,
                                uint32_t stack_bytes, uint8_t prio);

/* ---- 显示通路 ---- */
/* 把 4bpp 帧缓冲的一块矩形直送 LCDC（等价原厂 epd_load_and_send_pic 语义）。 */
ink_err_t ink_hal_lcdc_send(const uint8_t *fb4bpp, const ink_rect_t *rect);
ink_err_t ink_hal_epd_power(bool on);
ink_err_t ink_hal_epd_wait_ready(uint32_t timeout_ms);

/* ---- EZIP 硬件 deflate（OTA 解压） ---- */
ink_err_t ink_hal_ezip_inflate(const void *src, size_t src_len, void *dst, size_t dst_len);

/* ---- 主机测试钩子（目标实现为空实现） ---- */
void ink_hal_host_reset(void);
void ink_hal_host_set_tick(uint32_t ms);
uint32_t ink_hal_host_dcache_clean_count(void);
uint32_t ink_hal_host_dcache_inv_count(void);
void ink_hal_host_gpio_set(uint8_t pin, uint8_t level);
void ink_hal_host_adc_set(uint8_t channel, uint16_t mv);
uint32_t ink_hal_host_lcdc_send_count(void);
void ink_hal_host_nand_poke(uint32_t addr, const void *buf, size_t len);
void ink_hal_host_i2c_set_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val);
uint8_t ink_hal_host_i2c_get_reg(uint8_t bus, uint8_t addr, uint8_t reg);

#endif /* INK601_HAL_INK_HAL_H */
