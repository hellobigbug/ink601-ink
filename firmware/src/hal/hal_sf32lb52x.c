/* hal_sf32lb52x.c —— 目标（SiFli SF32LB52X / Cortex-M33）寄存器级草图
 *
 * 定位说明：本文件只保证「能编译、结构正确、地址与契约一致」，
 * 不保证在真板上跑通 —— 那是 BSP 集成阶段的工作。
 * 凡是契约文档给出了地址的寄存器（PMU / AON / LCDC / EZIP / CRC / RTC）
 * 这里按契约写；契约没给的（GPIO pad 基址、I2C 控制器基址、UART）用
 * 占位宏标出，集成时按参考手册补齐。
 */
#include "ink601/hal/ink_hal.h"
#include "ink601/ink_log.h"

#if defined(INK_TARGET_SF32)

#define REG32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define REG16(addr) (*(volatile uint16_t *)(uintptr_t)(addr))

/* 契约未给出的外设基址：集成时按 SF32LB52X 参考手册替换。 */
#define INK_SF32_GPIO_BASE 0x50000000u
#define INK_SF32_I2C_BASE 0x5000A000u
#define INK_SF32_I2C_STRIDE 0x00001000u
#define INK_SF32_GPADC_BASE 0x50012000u
#define INK_SF32_TIMER_BASE 0x50014000u
#define INK_SF32_UART_BASE 0x50010000u

/* PMU / AON（契约给出） */
#define INK_SF32_PMU_SLEEP REG32(INK_HW_PMU_BASE)
#define INK_SF32_AON_REG0 REG32(INK_HW_PMU_AON_WAKE_REG0)
#define INK_SF32_AON_REG1 REG32(INK_HW_PMU_AON_WAKE_REG1)

/* 链接脚本提供的堆边界 */
extern uint8_t _ink_psram_heap_start[];
extern uint8_t _ink_psram_heap_end[];
extern uint8_t _ink_sram_ret_heap_start[];
extern uint8_t _ink_sram_ret_heap_end[];

static uint8_t *s_psram_cur;
static uint8_t *s_sram_cur;

/* ---- Cortex-M33 缓存维护 ----
 * ARMv8-M 的 Cortex-M33 不提供 `dc` 指令，缓存维护走 SCB 寄存器：
 *   DCIMVAC  = 0xE000EF60  （invalidate by MVA to PoC）
 *   DCCMVAC  = 0xE000EF6C  （clean by MVA to PoC）
 * 每次写地址即触发对该 cache line 的操作。 */
#define INK_SF32_SCB_DCIMVAC REG32(0xE000EF60u)
#define INK_SF32_SCB_DCCMVAC REG32(0xE000EF6Cu)

static void dc_cvac(uint32_t addr)
{
    INK_SF32_SCB_DCCMVAC = addr;
}

static void dc_ivac(uint32_t addr)
{
    INK_SF32_SCB_DCIMVAC = addr;
}

static void dsb_sy(void)
{
    __asm__ volatile("dsb sy" : : : "memory");
}

static void wfi(void)
{
    __asm__ volatile("wfi");
}

#define DCACHE_LINE 32u

void ink_hal_init(void)
{
    s_psram_cur = _ink_psram_heap_start;
    s_sram_cur = _ink_sram_ret_heap_start;
    /* 使能 D-Cache / I-Cache（SCB CCR 位 16/17）。 */
    REG32(0xE000ED14u) |= (1u << 16) | (1u << 17);
    dsb_sy();
}

uint32_t ink_hal_tick_ms(void)
{
    /* 用一个自由运行的 1 kHz 计数器；具体寄存器由 BSP 校准。 */
    return REG32(INK_SF32_TIMER_BASE + 0x08u);
}

void ink_hal_delay_ms(uint32_t ms)
{
    uint32_t start = ink_hal_tick_ms();

    while ((ink_hal_tick_ms() - start) < ms) {
        /* 忙等：低功耗路径不走这里，延迟只用于初始化时序。 */
    }
}

void ink_hal_delay_us(uint32_t us)
{
    /* 粗略换算：240 MHz 下约 240 个周期 / µs。 */
    volatile uint32_t n = us * 240u;

    while (n-- > 0u) {
        __asm__ volatile("nop");
    }
}

uint64_t ink_hal_rtc_now(void)
{
    uint32_t hi = REG32(INK_HW_RTC_BASE + 0x04u);
    uint32_t lo = REG32(INK_HW_RTC_BASE + 0x00u);

    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

ink_err_t ink_hal_rtc_set_now(uint64_t utc_s)
{
    REG32(INK_HW_RTC_BASE + 0x08u) = 0x1u; /* 停表 */
    REG32(INK_HW_RTC_BASE + 0x00u) = (uint32_t)(utc_s & 0xFFFFFFFFu);
    REG32(INK_HW_RTC_BASE + 0x04u) = (uint32_t)(utc_s >> 32);
    REG32(INK_HW_RTC_BASE + 0x08u) = 0x0u; /* 起表 */
    return INK_OK;
}

ink_err_t ink_hal_rtc_set_alarm(uint64_t utc_s, uint16_t period_s)
{
    REG32(INK_HW_RTC_BASE + 0x10u) = (uint32_t)(utc_s & 0xFFFFFFFFu);
    REG32(INK_HW_RTC_BASE + 0x14u) = (uint32_t)(utc_s >> 32);
    REG32(INK_HW_RTC_BASE + 0x18u) = (uint32_t)period_s;
    REG32(INK_HW_RTC_BASE + 0x1Cu) = 0x1u; /* 使能闹钟中断 */
    return INK_OK;
}

ink_err_t ink_hal_rtc_clear_alarm(void)
{
    REG32(INK_HW_RTC_BASE + 0x1Cu) = 0x0u;
    return INK_OK;
}

ink_err_t ink_hal_gpio_config(uint8_t pin, ink_gpio_mode_t mode)
{
    uint32_t base = INK_SF32_GPIO_BASE + ((uint32_t)pin * 4u);

    REG32(base) = (uint32_t)mode;
    return INK_OK;
}

ink_err_t ink_hal_gpio_write(uint8_t pin, uint8_t level)
{
    uint32_t base = INK_SF32_GPIO_BASE + ((uint32_t)pin * 4u);

    REG32(base + 0x10u) = level ? 1u : 0u;
    return INK_OK;
}

ink_err_t ink_hal_gpio_read(uint8_t pin, uint8_t *level)
{
    uint32_t base = INK_SF32_GPIO_BASE + ((uint32_t)pin * 4u);

    if (level == NULL) {
        return INK_ERR_ARG;
    }
    *level = (uint8_t)(REG32(base + 0x14u) & 0x1u);
    return INK_OK;
}

ink_err_t ink_hal_gpio_irq(uint8_t pin, ink_gpio_edge_t edge, bool enable)
{
    uint32_t base = INK_SF32_GPIO_BASE + ((uint32_t)pin * 4u);

    REG32(base + 0x20u) = enable ? ((uint32_t)edge + 1u) : 0u;
    return INK_OK;
}

static uint32_t i2c_base(uint8_t bus)
{
    return INK_SF32_I2C_BASE + ((uint32_t)bus * INK_SF32_I2C_STRIDE);
}

ink_err_t ink_hal_i2c_write(uint8_t bus, uint8_t addr, const uint8_t *buf, uint16_t len)
{
    uint32_t base = i2c_base(bus);
    uint16_t i;

    if ((buf == NULL) || (len == 0u)) {
        return INK_ERR_ARG;
    }
    REG32(base + 0x00u) = (uint32_t)addr;
    for (i = 0; i < len; ++i) {
        REG32(base + 0x04u) = buf[i];
        REG32(base + 0x08u) = 0x1u; /* 启动一次字节传输 */
        while ((REG32(base + 0x0Cu) & 0x1u) == 0u) {
            /* 等 TXE */
        }
    }
    REG32(base + 0x10u) = 0x1u; /* STOP */
    return INK_OK;
}

ink_err_t ink_hal_i2c_read(uint8_t bus, uint8_t addr, uint8_t *buf, uint16_t len)
{
    uint32_t base = i2c_base(bus);
    uint16_t i;

    if ((buf == NULL) || (len == 0u)) {
        return INK_ERR_ARG;
    }
    REG32(base + 0x00u) = (uint32_t)addr;
    for (i = 0; i < len; ++i) {
        REG32(base + 0x08u) = 0x2u; /* 启动一次读字节 */
        while ((REG32(base + 0x0Cu) & 0x2u) == 0u) {
            /* 等 RXNE */
        }
        buf[i] = (uint8_t)(REG32(base + 0x04u) & 0xFFu);
    }
    REG32(base + 0x10u) = 0x1u;
    return INK_OK;
}

ink_err_t ink_hal_i2c_write_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val)
{
    uint8_t buf[2];

    buf[0] = reg;
    buf[1] = val;
    return ink_hal_i2c_write(bus, addr, buf, 2u);
}

ink_err_t ink_hal_i2c_read_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t *val)
{
    uint8_t r = reg;

    if (val == NULL) {
        return INK_ERR_ARG;
    }
    if (ink_hal_i2c_write(bus, addr, &r, 1u) != INK_OK) {
        return INK_ERR_IO;
    }
    return ink_hal_i2c_read(bus, addr, val, 1u);
}

ink_err_t ink_hal_adc_read_mv(uint8_t channel, uint16_t *mv)
{
    uint32_t raw;

    if (mv == NULL) {
        return INK_ERR_ARG;
    }
    REG32(INK_SF32_GPADC_BASE + 0x00u) = (uint32_t)channel | 0x100u; /* 选通道 + 启动 */
    while ((REG32(INK_SF32_GPADC_BASE + 0x08u) & 0x1u) == 0u) {
        /* 等转换完成 */
    }
    raw = REG32(INK_SF32_GPADC_BASE + 0x04u);
    /* 12bit ADC、参考 1.2 V、分压比由 BSP 校准常量给出。 */
    *mv = (uint16_t)((raw * 1200u) / 4096u);
    return INK_OK;
}

ink_err_t ink_hal_pmu_aon_map(uint8_t aon_src, uint32_t *out_addr, uint32_t *out_mask)
{
    if ((out_addr == NULL) || (out_mask == NULL)) {
        return INK_ERR_ARG;
    }
    if (aon_src > INK_HW_PMU_AON_SRC_MAX) {
        /* 触摸 PA26 不在 AON 0-20 内 —— 硬件事实。 */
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
    ink_err_t err = ink_hal_pmu_aon_map(aon_src, &addr, &mask);

    if (err != INK_OK) {
        return err;
    }
    if (enable) {
        REG32(addr) |= mask;
    } else {
        REG32(addr) &= ~mask;
    }
    return INK_OK;
}

ink_err_t ink_hal_pmu_enter(uint8_t mode)
{
    /* PMU[0x500C0000]：1=light 2=deep 3=standby。 */
    INK_SF32_PMU_SLEEP = (uint32_t)mode;
    dsb_sy();
    wfi();
    return INK_OK;
}

/* 简单 bump 分配器：固件不做动态回收（长生命周期对象在启动时一次分配），
 * 这样可以完全避免堆碎片 —— 400 KB SRAM 预算下这是最稳的选择。 */
static void *bump_alloc(uint8_t **cur, uint8_t *end, size_t n)
{
    size_t aligned = (n + 7u) & ~(size_t)7u;
    uint8_t *p;

    if ((*cur + aligned) > end) {
        return NULL;
    }
    p = *cur;
    *cur += aligned;
    return (void *)p;
}

void *ink_hal_psram_alloc(size_t n)
{
    return bump_alloc(&s_psram_cur, _ink_psram_heap_end, n);
}

void ink_hal_psram_free(void *p)
{
    INK_UNUSED(p); /* bump 分配器不回收 */
}

void *ink_hal_sram_alloc(size_t n)
{
    return bump_alloc(&s_sram_cur, _ink_sram_ret_heap_end, n);
}

void ink_hal_sram_free(void *p)
{
    INK_UNUSED(p);
}

void ink_hal_dcache_clean(const void *addr, size_t len)
{
    uint32_t a;
    uint32_t end;

    if ((addr == NULL) || (len == 0u)) {
        return;
    }
    a = (uint32_t)(uintptr_t)addr & ~(DCACHE_LINE - 1u);
    end = (uint32_t)((uintptr_t)addr + len);
    /* 按 cache line 对齐后逐行 clean：字形位图常驻 PSRAM，
     * 一次 refresh 会碰很多行，必须逐行处理而不是整块。 */
    while (a < end) {
        dc_cvac(a);
        a += DCACHE_LINE;
    }
    dsb_sy();
}

void ink_hal_dcache_invalidate(void *addr, size_t len)
{
    uint32_t a;
    uint32_t end;

    if ((addr == NULL) || (len == 0u)) {
        return;
    }
    a = (uint32_t)(uintptr_t)addr & ~(DCACHE_LINE - 1u);
    end = (uint32_t)((uintptr_t)addr + len);
    while (a < end) {
        dc_ivac(a);
        a += DCACHE_LINE;
    }
    dsb_sy();
}

void ink_hal_dcache_clean_all(void)
{
    /* 遍历所有 set/way；Cortex-M33 的 CCSIDR 遍历由 BSP 提供，
     * 这里用「按地址全范围 clean」的保守做法。 */
    uint32_t a;

    for (a = INK_HW_PSRAM_BASE; a < (INK_HW_PSRAM_BASE + INK_HW_PSRAM_SIZE); a += DCACHE_LINE) {
        dc_cvac(a);
    }
    dsb_sy();
}

ink_err_t ink_hal_nand_read(uint32_t addr, void *buf, size_t len)
{
    INK_UNUSED(addr);
    INK_UNUSED(buf);
    INK_UNUSED(len);
    /* SPI NAND 控制器 + Dhara FTL 由 BSP 提供驱动；
     * 这里只保留接口，真实读写在 nand 驱动层实现。 */
    return INK_ERR_UNSUPPORTED;
}

ink_err_t ink_hal_nand_write(uint32_t addr, const void *buf, size_t len)
{
    INK_UNUSED(addr);
    INK_UNUSED(buf);
    INK_UNUSED(len);
    return INK_ERR_UNSUPPORTED;
}

ink_err_t ink_hal_nand_erase(uint32_t addr, size_t len)
{
    INK_UNUSED(addr);
    INK_UNUSED(len);
    return INK_ERR_UNSUPPORTED;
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

ink_err_t ink_hal_trng_read(void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    size_t i;

    if (p == NULL) {
        return INK_ERR_ARG;
    }
    for (i = 0; i < len; ++i) {
        /* TRNG 数据寄存器（基址由 BSP 提供），轮询就绪位。 */
        while ((REG32(INK_SF32_UART_BASE + 0x100u) & 0x1u) == 0u) {
        }
        p[i] = (uint8_t)(REG32(INK_SF32_UART_BASE + 0x104u) & 0xFFu);
    }
    return INK_OK;
}

uint32_t ink_hal_crc32(const void *buf, size_t len, uint32_t seed)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t crc = seed;
    size_t i;
    uint32_t j;

    /* CRC 外设（0x50048000）只支持固定多项式的字宽输入，
     * 这里保留软件实现保证与 ink_crc32 完全一致（两者都必须是 MSB-first、非 zlib）。 */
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
    if (m == NULL) {
        return;
    }
    /* 单核 + 关中断的轻量临界区：比自旋更适合 MCU。 */
    __asm__ volatile("cpsid i" : : : "memory");
    m->state = 1u;
}

void ink_hal_mutex_unlock(ink_hal_mutex_t *m)
{
    if (m == NULL) {
        return;
    }
    m->state = 0u;
    __asm__ volatile("cpsie i" : : : "memory");
}

ink_err_t ink_hal_thread_create(const char *name, ink_thread_entry_t entry, void *arg,
                                uint32_t stack_bytes, uint8_t prio)
{
    INK_UNUSED(name);
    INK_UNUSED(entry);
    INK_UNUSED(arg);
    INK_UNUSED(stack_bytes);
    INK_UNUSED(prio);
    /* 线程由 RT-Thread / 自研调度器创建，接口留在这里供 main.c 编排。 */
    return INK_ERR_UNSUPPORTED;
}

ink_err_t ink_hal_lcdc_send(const uint8_t *fb4bpp, const ink_rect_t *rect)
{
    if ((fb4bpp == NULL) || (rect == NULL)) {
        return INK_ERR_ARG;
    }
    /* LCDC（0x50008000）：4bpp 打包直送，语义等价原厂 epd_load_and_send_pic。
     * 送显前必须 clean dcache，否则 DMA 读到的是旧帧。 */
    ink_hal_dcache_clean(fb4bpp, INK_FB_BYTES);
    REG32(INK_HW_LCDC_BASE + 0x00u) = (uint32_t)rect->x;
    REG32(INK_HW_LCDC_BASE + 0x04u) = (uint32_t)rect->y;
    REG32(INK_HW_LCDC_BASE + 0x08u) = (uint32_t)rect->w;
    REG32(INK_HW_LCDC_BASE + 0x0Cu) = (uint32_t)rect->h;
    REG32(INK_HW_LCDC_BASE + 0x10u) = (uint32_t)(uintptr_t)fb4bpp;
    REG32(INK_HW_LCDC_BASE + 0x14u) = 0x1u; /* 启动 */
    return INK_OK;
}

ink_err_t ink_hal_epd_power(bool on)
{
    /* 面板电源时序由 FP9931（I2C1 0x18）控制，寄存器细节见驱动层。 */
    REG32(INK_HW_LCDC_BASE + 0x20u) = on ? 1u : 0u;
    return INK_OK;
}

ink_err_t ink_hal_epd_wait_ready(uint32_t timeout_ms)
{
    uint32_t start = ink_hal_tick_ms();

    while ((REG32(INK_HW_LCDC_BASE + 0x24u) & 0x1u) != 0u) {
        if ((ink_hal_tick_ms() - start) > timeout_ms) {
            return INK_ERR_TIMEOUT;
        }
    }
    return INK_OK;
}

ink_err_t ink_hal_ezip_inflate(const void *src, size_t src_len, void *dst, size_t dst_len)
{
    if ((src == NULL) || (dst == NULL)) {
        return INK_ERR_ARG;
    }
    ink_hal_dcache_clean(src, src_len);
    REG32(INK_HW_EZIP_BASE + 0x00u) = (uint32_t)(uintptr_t)src;
    REG32(INK_HW_EZIP_BASE + 0x04u) = (uint32_t)src_len;
    REG32(INK_HW_EZIP_BASE + 0x08u) = (uint32_t)(uintptr_t)dst;
    REG32(INK_HW_EZIP_BASE + 0x0Cu) = (uint32_t)dst_len;
    REG32(INK_HW_EZIP_BASE + 0x10u) = 0x1u;
    while ((REG32(INK_HW_EZIP_BASE + 0x14u) & 0x1u) != 0u) {
    }
    ink_hal_dcache_invalidate(dst, dst_len);
    return INK_OK;
}

void ink_hal_host_reset(void)
{
}

void ink_hal_host_set_tick(uint32_t ms)
{
    INK_UNUSED(ms);
}

uint32_t ink_hal_host_dcache_clean_count(void)
{
    return 0u;
}

uint32_t ink_hal_host_dcache_inv_count(void)
{
    return 0u;
}

void ink_hal_host_gpio_set(uint8_t pin, uint8_t level)
{
    INK_UNUSED(pin);
    INK_UNUSED(level);
}

void ink_hal_host_adc_set(uint8_t channel, uint16_t mv)
{
    INK_UNUSED(channel);
    INK_UNUSED(mv);
}

uint32_t ink_hal_host_lcdc_send_count(void)
{
    return 0u;
}

void ink_hal_host_nand_poke(uint32_t addr, const void *buf, size_t len)
{
    INK_UNUSED(addr);
    INK_UNUSED(buf);
    INK_UNUSED(len);
}

void ink_hal_host_i2c_set_reg(uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val)
{
    INK_UNUSED(bus);
    INK_UNUSED(addr);
    INK_UNUSED(reg);
    INK_UNUSED(val);
}

uint8_t ink_hal_host_i2c_get_reg(uint8_t bus, uint8_t addr, uint8_t reg)
{
    INK_UNUSED(bus);
    INK_UNUSED(addr);
    INK_UNUSED(reg);
    return 0u;
}

void ink_log_write(int level, const char *fmt, ...)
{
    INK_UNUSED(level);
    INK_UNUSED(fmt);
    /* 量产构建 INK_LOG_MAX=0，本函数不会被调用；
     * 调试构建由 BSP 接到 UART（UART 基址不在契约内，不在此臆造地址）。 */
}

#else /* !INK_TARGET_SF32 */

/* 主机构建时本文件不提供任何实现（hal_host.c 负责）。
 * 留一个 typedef 避免「空翻译单元」在严格模式下报警告。 */
typedef int ink_hal_sf32_tu_guard_t;

#endif /* INK_TARGET_SF32 */
