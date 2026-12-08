/* hal_host.c —— 主机侧 HAL 桩（内存模拟 NAND / 寄存器 / 可控时钟）
 *
 * 设计目标不是「假装成功」，而是让上层逻辑在主机上真实运行：
 *   - NAND 是 512 KB 内存窗口（够测试用，不必开 128 MB）
 *   - 时钟可注入，电源/超时阶梯可以按毫秒推进
 *   - dcache clean/invalidate 有计数器，ADR-06 的封装可以被断言
 *   - 触摸/按键/霍尔/ADC/I2C 寄存器都可注入
 * 目标实现见 hal_sf32lb52x.c。
 */
#include "ink601/hal/ink_hal.h"
#include "ink601/ink_log.h"

#if defined(INK_HOST)

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t s_tick_ms;
static uint64_t s_rtc_utc;
static uint64_t s_rtc_alarm;
static uint16_t s_rtc_period;
static uint8_t s_gpio_level[64];
static uint16_t s_adc_mv[16];
static uint8_t s_pmu_last_mode;
static uint32_t s_dcache_clean;
static uint32_t s_dcache_inv;
static uint32_t s_lcdc_sends;
static ink_rect_t s_lcdc_last;
static bool s_epd_powered;
static uint32_t s_trng_state = 0x12345678u;

/* I2C 寄存器模拟：bus(4) × addr(128) × reg(256) 太大，改成小表。 */
#define HOST_I2C_SLOTS 32u
typedef struct {
    uint8_t bus;
    uint8_t addr;
    uint8_t reg;
    uint8_t val;
    bool used;
} host_i2c_reg_t;

static host_i2c_reg_t s_i2c[HOST_I2C_SLOTS];

static uint8_t s_nand[INK_HOST_NAND_WINDOW_BYTES];

static ink_err_t nand_check(uint32_t addr, size_t len, size_t *out_off)
{
    if ((addr < INK_HOST_NAND_WINDOW_BASE) ||
        ((uint64_t)addr + (uint64_t)len) >
            ((uint64_t)INK_HOST_NAND_WINDOW_BASE + (uint64_t)INK_HOST_NAND_WINDOW_BYTES)) {
        return INK_ERR_RANGE;
    }
    *out_off = (size_t)(addr - INK_HOST_NAND_WINDOW_BASE);
    return INK_OK;
}

void ink_hal_init(void)
{
    ink_hal_host_reset();
}

void ink_hal_host_reset(void)
{
    s_tick_ms = 0u;
    s_rtc_utc = 0u;
    s_rtc_alarm = 0u;
    s_rtc_period = 0u;
    ink_mem_set(s_gpio_level, 0, sizeof(s_gpio_level));
    ink_mem_set(s_adc_mv, 0, sizeof(s_adc_mv));
    ink_mem_set(s_i2c, 0, sizeof(s_i2c));
    ink_mem_set(s_nand, 0xFF, sizeof(s_nand));
    s_pmu_last_mode = 0u;
    s_dcache_clean = 0u;
    s_dcache_inv = 0u;
    s_lcdc_sends = 0u;
    s_lcdc_last = ink_rect_make(0, 0, 0, 0);
    s_epd_powered = false;
    s_trng_state = 0x12345678u;
}

void ink_hal_host_set_tick(uint32_t ms)
{
    s_tick_ms = ms;
}

uint32_t ink_hal_tick_ms(void)
{
    return s_tick_ms;
}

void ink_hal_delay_ms(uint32_t ms)
{
    s_tick_ms += ms;
}

void ink_hal_delay_us(uint32_t us)
{
    s_tick_ms += (us / 1000u);
}

uint64_t ink_hal_rtc_now(void)
{
    return s_rtc_utc + (uint64_t)(s_tick_ms / 1000u);
}

ink_err_t ink_hal_rtc_set_now(uint64_t utc_s)
{
    s_rtc_utc = utc_s - (uint64_t)(s_tick_ms / 1000u);
    return INK_OK;
}

ink_err_t ink_hal_rtc_set_alarm(uint64_t utc_s, uint16_t period_s)
{
    s_rtc_alarm = utc_s;
    s_rtc_period = period_s;
    return INK_OK;
}

ink_err_t ink_hal_rtc_clear_alarm(void)
{
    s_rtc_alarm = 0u;
    s_rtc_period = 0u;
    return INK_OK;
}

ink_err_t ink_hal_gpio_config(uint8_t pin, ink_gpio_mode_t mode)
{
    INK_UNUSED(mode);
    if (pin >= 64u) {
        return INK_ERR_RANGE;
    }
    return INK_OK;
}

ink_err_t ink_hal_gpio_write(uint8_t pin, uint8_t level)
{
    if (pin >= 64u) {
        return INK_ERR_RANGE;
    }
    s_gpio_level[pin] = (uint8_t)(level ? 1u : 0u);
    return INK_OK;
}

ink_err_t ink_hal_gpio_read(uint8_t pin, uint8_t *level)
{
    if ((pin >= 64u) || (level == NULL)) {
        return INK_ERR_RANGE;
    }
    *level = s_gpio_level[pin];
    return INK_OK;
}

ink_err_t ink_hal_gpio_irq(uint8_t pin, ink_gpio_edge_t edge, bool enable)
{
    INK_UNUSED(edge);
    INK_UNUSED(enable);
    return (pin < 64u) ? INK_OK : INK_ERR_RANGE;
}

void ink_hal_host_gpio_set(uint8_t pin, uint8_t level)
{
    if (pin < 64u) {
        s_gpio_level[pin] = (uint8_t)(level ? 1u : 0u);
    }
}

static host_i2c_reg_t *i2c_slot(uint8_t bus, uint8_t addr, uint8_t reg, bool create)
{
    uint8_t i;
    host_i2c_reg_t *free_slot = NULL;

    for (i = 0; i < HOST_I2C_SLOTS; ++i) {
        if (s_i2c[i].used && (s_i2c[i].bus == bus) && (s_i2c[i].addr == addr) &&
            (s_i2c[i].reg == reg)) {
            return &s_i2c[i];
        }
        if (!s_i2c[i].used && (free_slot == NULL)) {
            free_slot = &s_i2c[i];
        }
    }
    if (create && (free_slot != NULL)) {
        free_slot->used = true;
        free_slot->bus = bus;
        free_slot->addr = addr;
        free_slot->reg = reg;
        free_slot->val = 0u;
        return free_slot;
    }
    return NULL;
}

void ink_hal_host_i2c_set_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val)
{
    host_i2c_reg_t *s = i2c_slot(bus, addr, reg, true);

    if (s != NULL) {
        s->val = val;
    }
}

uint8_t ink_hal_host_i2c_get_reg(uint8_t bus, uint8_t addr, uint8_t reg)
{
    host_i2c_reg_t *s = i2c_slot(bus, addr, reg, false);

    return (s != NULL) ? s->val : 0u;
}

ink_err_t ink_hal_i2c_write(uint8_t bus, uint8_t addr, const uint8_t *buf, uint16_t len)
{
    if ((buf == NULL) || (len == 0u)) {
        return INK_ERR_ARG;
    }
    /* 约定：buf[0] 是寄存器地址，其后是数据。 */
    if (len >= 2u) {
        uint16_t i;
        for (i = 1u; i < len; ++i) {
            ink_hal_host_i2c_set_reg(bus, addr, (uint8_t)(buf[0] + (i - 1u)), buf[i]);
        }
    }
    return INK_OK;
}

ink_err_t ink_hal_i2c_read(uint8_t bus, uint8_t addr, uint8_t *buf, uint16_t len)
{
    uint16_t i;

    if ((buf == NULL) || (len == 0u)) {
        return INK_ERR_ARG;
    }
    for (i = 0; i < len; ++i) {
        buf[i] = ink_hal_host_i2c_get_reg(bus, addr, (uint8_t)i);
    }
    return INK_OK;
}

ink_err_t ink_hal_i2c_write_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val)
{
    ink_hal_host_i2c_set_reg(bus, addr, reg, val);
    return INK_OK;
}

ink_err_t ink_hal_i2c_read_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t *val)
{
    if (val == NULL) {
        return INK_ERR_ARG;
    }
    *val = ink_hal_host_i2c_get_reg(bus, addr, reg);
    return INK_OK;
}

void ink_hal_host_adc_set(uint8_t channel, uint16_t mv)
{
    if (channel < 16u) {
        s_adc_mv[channel] = mv;
    }
}

ink_err_t ink_hal_adc_read_mv(uint8_t channel, uint16_t *mv)
{
    if ((channel >= 16u) || (mv == NULL)) {
        return INK_ERR_RANGE;
    }
    *mv = s_adc_mv[channel];
    return INK_OK;
}

ink_err_t ink_hal_pmu_enter(uint8_t mode)
{
    s_pmu_last_mode = mode;
    return INK_OK;
}

ink_err_t ink_hal_pmu_aon_map(uint8_t aon_src, uint32_t *out_addr, uint32_t *out_mask)
{
    if ((out_addr == NULL) || (out_mask == NULL)) {
        return INK_ERR_ARG;
    }
    if (aon_src > INK_HW_PMU_AON_SRC_MAX) {
        /* 触摸（0xFF）落在这里：PA26 不在 AON 0-20 内。 */
        return INK_ERR_WAKE_UNSUPPORTED;
    }
    if (aon_src <= INK_HW_PMU_AON_SRC_BITMAP_MAX) {
        *out_addr = INK_HW_PMU_AON_WAKE_REG0;
        *out_mask = (uint32_t)1u << aon_src;
    } else {
        *out_addr = INK_HW_PMU_AON_WAKE_REG1;
        *out_mask = (uint32_t)0x7u << (((uint32_t)aon_src - 16u) * 3u);
    }
    return INK_OK;
}

ink_err_t ink_hal_pmu_wake_enable(uint8_t aon_src, bool enable)
{
    uint32_t addr = 0u;
    uint32_t mask = 0u;
    ink_err_t err;

    INK_UNUSED(enable);
    /* 走与目标完全相同的映射函数：PA26（触摸）不在 AON 0-20，
     * 这里必然返回 INK_ERR_WAKE_UNSUPPORTED —— 硬件事实由代码表达，而不是注释。 */
    err = ink_hal_pmu_aon_map(aon_src, &addr, &mask);
    return err;
}

void *ink_hal_psram_alloc(size_t n)
{
    return (n == 0u) ? NULL : malloc(n);
}

void ink_hal_psram_free(void *p)
{
    free(p);
}

void *ink_hal_sram_alloc(size_t n)
{
    return (n == 0u) ? NULL : malloc(n);
}

void ink_hal_sram_free(void *p)
{
    free(p);
}

void ink_hal_dcache_clean(const void *addr, size_t len)
{
    INK_UNUSED(addr);
    INK_UNUSED(len);
    s_dcache_clean++;
}

void ink_hal_dcache_invalidate(void *addr, size_t len)
{
    INK_UNUSED(addr);
    INK_UNUSED(len);
    s_dcache_inv++;
}

void ink_hal_dcache_clean_all(void)
{
    s_dcache_clean++;
}

uint32_t ink_hal_host_dcache_clean_count(void)
{
    return s_dcache_clean;
}

uint32_t ink_hal_host_dcache_inv_count(void)
{
    return s_dcache_inv;
}

ink_err_t ink_hal_nand_read(uint32_t addr, void *buf, size_t len)
{
    size_t off = 0u;
    ink_err_t err;

    if (buf == NULL) {
        return INK_ERR_ARG;
    }
    err = nand_check(addr, len, &off);
    if (err != INK_OK) {
        return err;
    }
    ink_mem_copy(buf, s_nand + off, len);
    return INK_OK;
}

ink_err_t ink_hal_nand_write(uint32_t addr, const void *buf, size_t len)
{
    size_t off = 0u;
    ink_err_t err;

    if (buf == NULL) {
        return INK_ERR_ARG;
    }
    err = nand_check(addr, len, &off);
    if (err != INK_OK) {
        return err;
    }
    ink_mem_copy(s_nand + off, buf, len);
    return INK_OK;
}

ink_err_t ink_hal_nand_erase(uint32_t addr, size_t len)
{
    size_t off = 0u;
    ink_err_t err;

    err = nand_check(addr, len, &off);
    if (err != INK_OK) {
        return err;
    }
    ink_mem_set(s_nand + off, 0xFF, len); /* NAND 擦除态是全 1 */
    return INK_OK;
}

ink_err_t ink_hal_nand_read_id(uint8_t id[3])
{
    if (id == NULL) {
        return INK_ERR_ARG;
    }
    id[0] = INK_HW_NAND_JEDEC_ID0;
    id[1] = INK_HW_NAND_JEDEC_ID1;
    id[2] = INK_HW_NAND_JEDEC_ID2;
    return INK_OK;
}

void ink_hal_host_nand_poke(uint32_t addr, const void *buf, size_t len)
{
    (void)ink_hal_nand_write(addr, buf, len);
}

ink_err_t ink_hal_trng_read(void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t i;

    if (p == NULL) {
        return INK_ERR_ARG;
    }
    /* xorshift32：主机没有硬件 TRNG，用确定性 PRNG 代替。
     * 目的只是让「熵源只有 TRNG、禁用 rand()」这条链路可跑，不代表熵质量。 */
    for (i = 0; i < len; ++i) {
        s_trng_state ^= s_trng_state << 13;
        s_trng_state ^= s_trng_state >> 17;
        s_trng_state ^= s_trng_state << 5;
        p[i] = (uint8_t)(s_trng_state & 0xFFu);
    }
    return INK_OK;
}

/* 与 ink_crc32 等价（MSB-first，非 zlib）。独立实现一份，避免 hal 反向依赖 svc。 */
uint32_t ink_hal_crc32(const void *buf, size_t len, uint32_t seed)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t crc = seed;
    size_t i;
    uint32_t j;

    if (p == NULL) {
        return crc;
    }
    for (i = 0; i < len; ++i) {
        crc ^= (uint32_t)p[i] << 24;
        for (j = 0; j < 8u; ++j) {
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ 0x04C11DB7u) : (crc << 1);
        }
    }
    return crc;
}

void ink_hal_mutex_lock(ink_hal_mutex_t *m)
{
    if (m != NULL) {
        m->state = 1u;
    }
}

void ink_hal_mutex_unlock(ink_hal_mutex_t *m)
{
    if (m != NULL) {
        m->state = 0u;
    }
}

ink_err_t ink_hal_thread_create(const char *name, ink_thread_entry_t entry, void *arg,
                                uint32_t stack_bytes, uint8_t prio)
{
    INK_UNUSED(name);
    INK_UNUSED(arg);
    INK_UNUSED(stack_bytes);
    INK_UNUSED(prio);
    /* 主机是单线程：直接同步执行一次，让「线程编排」这段代码至少能被跑到。 */
    if (entry == NULL) {
        return INK_ERR_ARG;
    }
    entry(arg);
    return INK_OK;
}

ink_err_t ink_hal_lcdc_send(const uint8_t *fb4bpp, const ink_rect_t *rect)
{
    if ((fb4bpp == NULL) || (rect == NULL)) {
        return INK_ERR_ARG;
    }
    s_lcdc_sends++;
    s_lcdc_last = *rect;
    return INK_OK;
}

uint32_t ink_hal_host_lcdc_send_count(void)
{
    return s_lcdc_sends;
}

ink_err_t ink_hal_epd_power(bool on)
{
    s_epd_powered = on;
    return INK_OK;
}

ink_err_t ink_hal_epd_wait_ready(uint32_t timeout_ms)
{
    INK_UNUSED(timeout_ms);
    return s_epd_powered ? INK_OK : INK_ERR_STATE;
}

ink_err_t ink_hal_ezip_inflate(const void *src, size_t src_len, void *dst, size_t dst_len)
{
    /* 主机桩：不做真实 deflate。OTA 测试用未压缩块覆盖这条路径，
     * 压缩路径的验证留到目标（EZIP 基址 0x50006000）。 */
    if ((src == NULL) || (dst == NULL)) {
        return INK_ERR_ARG;
    }
    if (src_len > dst_len) {
        return INK_ERR_NOMEM;
    }
    ink_mem_copy(dst, src, src_len);
    return INK_OK;
}

void ink_log_write(int level, const char *fmt, ...)
{
    static const char *const tags[4] = {"E", "W", "I", "D"};
    va_list ap;

    if ((level < 0) || (level > 3)) {
        level = 0;
    }
    (void)fputs("[ink/", stdout);
    (void)fputs(tags[level], stdout);
    (void)fputs("] ", stdout);
    va_start(ap, fmt);
    (void)vprintf(fmt, ap);
    va_end(ap);
}

#else /* !INK_HOST */

/* 目标构建时本文件不提供任何实现（hal_sf32lb52x.c 负责）。
 * 留一个 typedef 避免「空翻译单元」在严格模式下报警告。 */
typedef int ink_hal_host_tu_guard_t;

#endif /* INK_HOST */
