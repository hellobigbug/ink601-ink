/* drv_battery.c —— 电池计量（ADR-09）
 *
 * 纯 ADC（GPADC1 CH7）+ 101 项放电曲线表 + 线性插值。
 * 采样：3 次取中值 + 8 点滑动平均 + 500 ms 日志节流。
 *
 * 曲线表是原厂 `0x1024f958` 的逐项还原（ER_IROM1 rodata，{percent, voltage_mV}
 * 交替 uint16）。注意原始数据本身**不是严格单调**：20%/21% 同为 3657 mV、
 * 22%/23% 同为 3667 mV、50%/51% 同为 3839 mV，25%→26% 有一次 31 mV 的跳变。
 * 这些都是实测曲线的一部分，不要"顺手抹平"，否则低电量段会系统性偏乐观。
 */
#include "ink601/drv/ink_drv_battery.h"
#include "ink601/hal/ink_hal.h"

/* 下标 = 百分比（0..100），值 = mV。单调不减。 */
const uint16_t g_ink_batt_curve_mv[INK_BATT_CURVE_LEN] = {
    3480, 3490, 3497, 3506, 3514, 3522, 3530, 3538, 3546, 3555, /*   0..  9 */
    3563, 3571, 3580, 3589, 3598, 3608, 3618, 3628, 3638, 3648, /*  10.. 19 */
    3657, 3657, 3667, 3667, 3676, 3686, 3717, 3727, 3732, 3737, /*  20.. 29 */
    3742, 3747, 3752, 3757, 3762, 3767, 3772, 3777, 3782, 3787, /*  30.. 39 */
    3792, 3797, 3802, 3807, 3812, 3817, 3822, 3826, 3831, 3835, /*  40.. 49 */
    3839, 3839, 3843, 3847, 3851, 3856, 3860, 3865, 3870, 3874, /*  50.. 59 */
    3879, 3884, 3890, 3895, 3900, 3906, 3912, 3917, 3922, 3927, /*  60.. 69 */
    3932, 3939, 3944, 3949, 3953, 3959, 3964, 3968, 3973, 3977, /*  70.. 79 */
    3981, 3985, 3990, 3994, 3998, 4002, 4006, 4012, 4017, 4024, /*  80.. 89 */
    4030, 4038, 4046, 4055, 4064, 4075, 4086, 4100, 4116, 4149, /*  90.. 99 */
    4190                                                      /* 100 */
};

static uint16_t s_avg[INK_BATT_AVG_WINDOW];
static uint8_t s_avg_idx;
static uint8_t s_avg_cnt;
static uint16_t s_last_mv;
static uint32_t s_last_log_ms;
static ink_batt_level_t s_level;

uint16_t ink_batt_percent_x10_from_mv(uint16_t mv)
{
    uint16_t lo;
    uint16_t hi;

    if (mv <= g_ink_batt_curve_mv[0]) {
        return 0u;
    }
    if (mv >= g_ink_batt_curve_mv[INK_BATT_CURVE_LEN - 1u]) {
        return 1000u;
    }
    /* 二分找区间 [curve[lo], curve[hi])，再线性插值。 */
    lo = 0u;
    hi = (uint16_t)(INK_BATT_CURVE_LEN - 1u);
    while ((uint16_t)(hi - lo) > 1u) {
        uint16_t mid = (uint16_t)((lo + hi) / 2u);
        if (g_ink_batt_curve_mv[mid] <= mv) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    {
        uint32_t v0 = g_ink_batt_curve_mv[lo];
        uint32_t v1 = g_ink_batt_curve_mv[hi];
        uint32_t span = v1 - v0;

        if (span == 0u) {
            return (uint16_t)((uint32_t)lo * 10u);
        }
        return (uint16_t)(((uint32_t)lo * 10u) + (((uint32_t)(mv - v0) * 10u) / span));
    }
}

uint8_t ink_batt_percent_from_mv(uint16_t mv)
{
    /* 四舍五入到整数百分比。 */
    return (uint8_t)(((uint32_t)ink_batt_percent_x10_from_mv(mv) + 5u) / 10u);
}

uint16_t ink_batt_mv_from_percent(uint8_t percent)
{
    if (percent > 100u) {
        percent = 100u;
    }
    return g_ink_batt_curve_mv[percent];
}

ink_batt_level_t ink_batt_level(uint16_t mv, ink_batt_level_t prev)
{
    /* 滞回的意义：阈值附近电压会因负载波动来回跳，
     * 没有滞回的话「低电警告」会每隔几秒弹一次。 */
    if (prev == INK_BATT_SHUTDOWN) {
        if (mv >= (uint16_t)(INK_BATT_MV_SHUTDOWN + INK_BATT_SHUTDOWN_HYST_MV)) {
            return (mv <= INK_BATT_MV_LOW) ? INK_BATT_LOW : INK_BATT_NORMAL;
        }
        return INK_BATT_SHUTDOWN;
    }
    if (mv <= INK_BATT_MV_SHUTDOWN) {
        return INK_BATT_SHUTDOWN;
    }
    if (prev == INK_BATT_LOW) {
        if (mv >= (uint16_t)(INK_BATT_MV_LOW + INK_BATT_LOW_HYST_MV)) {
            return INK_BATT_NORMAL;
        }
        return INK_BATT_LOW;
    }
    if (mv <= INK_BATT_MV_LOW) {
        return INK_BATT_LOW;
    }
    return INK_BATT_NORMAL;
}

ink_err_t ink_batt_init(void)
{
    ink_mem_set(s_avg, 0, sizeof(s_avg));
    s_avg_idx = 0u;
    s_avg_cnt = 0u;
    s_last_mv = INK_BATT_MV_EMPTY;
    s_last_log_ms = 0u;
    s_level = INK_BATT_NORMAL;
    return INK_OK;
}

void ink_batt_host_reset(void)
{
    (void)ink_batt_init();
}

static uint16_t median3(uint16_t a, uint16_t b, uint16_t c)
{
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    if (b > c) {
        uint16_t t = b;
        b = c;
        c = t;
    }
    if (a > b) {
        uint16_t t = a;
        a = b;
        b = t;
    }
    return b;
}

ink_err_t ink_batt_sample(uint16_t *out_mv)
{
    uint16_t s[INK_BATT_SAMPLE_COUNT];
    uint16_t med;
    uint32_t sum = 0u;
    uint8_t i;

    for (i = 0; i < INK_BATT_SAMPLE_COUNT; ++i) {
        if (ink_hal_adc_read_mv(INK_HW_GPADC1_CH_BATTERY, &s[i]) != INK_OK) {
            return INK_ERR_IO;
        }
    }
    /* 3 次取中值：抗单次尖峰（原厂只有 3 次采样、无平均，尖峰会直接进 UI）。 */
    med = median3(s[0], s[1], s[2]);
    s_avg[s_avg_idx] = med;
    s_avg_idx = (uint8_t)((s_avg_idx + 1u) % INK_BATT_AVG_WINDOW);
    if (s_avg_cnt < INK_BATT_AVG_WINDOW) {
        s_avg_cnt++;
    }
    for (i = 0; i < s_avg_cnt; ++i) {
        sum += s_avg[i];
    }
    s_last_mv = (uint16_t)(sum / s_avg_cnt);
    s_level = ink_batt_level(s_last_mv, s_level);
    if (out_mv != NULL) {
        *out_mv = s_last_mv;
    }
    return INK_OK;
}

uint16_t ink_batt_last_mv(void)
{
    return s_last_mv;
}

uint8_t ink_batt_percent(void)
{
    return ink_batt_percent_from_mv(s_last_mv);
}

ink_batt_level_t ink_batt_level_now(void)
{
    return s_level;
}

bool ink_batt_should_log(uint32_t now_ms)
{
    /* 500 ms 节流：电池日志如果不节流，会把串口/Flash 写爆。 */
    if ((now_ms - s_last_log_ms) < INK_BATT_LOG_THROTTLE_MS) {
        return false;
    }
    s_last_log_ms = now_ms;
    return true;
}
