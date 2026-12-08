/* svc_power.c —— 电源六态状态机 + 设备投票 + 超时阶梯（ADR-07）
 *
 * ★ 贯穿本文件的核心硬件事实：
 *   PA26（触摸 IRQ）**不在 AON 唤醒源 0–20 范围内**，所以 PM_STANDBY 下
 *   触摸无法唤醒。这是原厂同样存在的物理限制，不是可以「绕过」的 bug。
 *   产品化解法是设置项「触摸唤醒」：
 *     关闭（默认，最省电）：超时后进 PM_STANDBY，屏幕提示「开盖或按电源键唤醒」
 *     开启（更耗电）      ：超时后停在 PM_DEEP，触摸可唤醒
 */
#include "ink601/svc/ink_svc_power.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/drv/ink_drv_frontlight.h"
#include "ink601/hal/ink_hal.h"

static const char *const k_state_names[5] = {"ACTIVE", "LIGHT", "DEEP", "STANDBY", "HIBERNATE"};

const char *ink_pm_state_name(ink_pm_state_t st)
{
    if (((int)st < 0) || ((int)st > (int)INK_PM_HIBERNATE)) {
        return "?";
    }
    return k_state_names[(int)st];
}

void ink_pm_cfg_default(ink_pm_cfg_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    cfg->t_light_ms = INK_PM_T_LIGHT_MS;
    cfg->t_deep_ms = INK_PM_T_DEEP_MS;
    cfg->t_standby_ms = INK_PM_T_STANDBY_MS;
    cfg->t_hibernate_ms = INK_PM_T_HIBERNATE_MS;
    cfg->touch_wake = false;        /* 默认最省电 */
    cfg->hibernate_enabled = false; /* 默认关 */
}

void ink_pm_init(ink_pm_ctx_t *ctx, const ink_pm_cfg_t *cfg)
{
    if (ctx == NULL) {
        return;
    }
    ink_mem_set(ctx, 0, sizeof(*ctx));
    if (cfg != NULL) {
        ctx->cfg = *cfg;
    } else {
        ink_pm_cfg_default(&ctx->cfg);
    }
    ctx->state = INK_PM_ACTIVE;
}

void ink_pm_vote(ink_pm_ctx_t *ctx, uint8_t vote, bool on)
{
    if (ctx == NULL) {
        return;
    }
    if (on) {
        ctx->votes |= vote;
    } else {
        ctx->votes = (uint8_t)(ctx->votes & (uint8_t)(~vote));
    }
}

uint8_t ink_pm_votes(const ink_pm_ctx_t *ctx)
{
    return (ctx == NULL) ? 0u : ctx->votes;
}

bool ink_pm_can_wake(ink_pm_state_t st, ink_pm_event_t ev)
{
    switch (st) {
    case INK_PM_ACTIVE:
    case INK_PM_LIGHT:
        /* LIGHT 只断 CPU 核与高速时钟域，任意中断都能唤醒（含触摸 PA26）。 */
        return true;
    case INK_PM_DEEP:
        /* DEEP 保留 retention：RTC / 唤醒 IO / GPIO / LPTIM / BT，含触摸。 */
        return (ev == INK_PM_EV_INPUT) || (ev == INK_PM_EV_TICK) || (ev == INK_PM_EV_WAKE_HALL) ||
               (ev == INK_PM_EV_WAKE_KEY) || (ev == INK_PM_EV_WAKE_RTC) ||
               (ev == INK_PM_EV_WAKE_TOUCH) || (ev == INK_PM_EV_WAKE_BLE) ||
               (ev == INK_PM_EV_WAKE_CHARGER);
    case INK_PM_STANDBY:
        /* STANDBY：**仅** 霍尔 / 电源键 / RTC / BLE(LCPU)。
         * 触摸（PA26）不在 AON 0-20 内，所以 INK_PM_EV_WAKE_TOUCH 必然落在 default。 */
        return (ev == INK_PM_EV_WAKE_HALL) || (ev == INK_PM_EV_WAKE_KEY) ||
               (ev == INK_PM_EV_WAKE_RTC) || (ev == INK_PM_EV_WAKE_BLE);
    case INK_PM_HIBERNATE:
    default:
        /* HIBERNATE 全域掉电，只剩 RTC 与唤醒 IO。 */
        return (ev == INK_PM_EV_WAKE_RTC) || (ev == INK_PM_EV_WAKE_HALL) ||
               (ev == INK_PM_EV_WAKE_KEY);
    }
}

ink_pm_state_t ink_pm_next_state(const ink_pm_ctx_t *ctx)
{
    if (ctx == NULL) {
        return INK_PM_ACTIVE;
    }
    /* 有设备投票（渲染/送显中）→ 强制不低于 LIGHT。 */
    if (ctx->votes != 0u) {
        return (ctx->state == INK_PM_ACTIVE) ? INK_PM_ACTIVE : INK_PM_LIGHT;
    }
    switch (ctx->state) {
    case INK_PM_ACTIVE:
        return (ctx->idle_ms >= ctx->cfg.t_light_ms) ? INK_PM_LIGHT : INK_PM_ACTIVE;
    case INK_PM_LIGHT:
        return (ctx->idle_ms >= ctx->cfg.t_deep_ms) ? INK_PM_DEEP : INK_PM_LIGHT;
    case INK_PM_DEEP:
        /* 「触摸唤醒」开启 → 超时阶梯停在 DEEP，不再往 STANDBY 走。 */
        if (ctx->cfg.touch_wake) {
            return INK_PM_DEEP;
        }
        return (ctx->idle_ms >= ctx->cfg.t_standby_ms) ? INK_PM_STANDBY : INK_PM_DEEP;
    case INK_PM_STANDBY:
        if (!ctx->cfg.hibernate_enabled) {
            return INK_PM_STANDBY;
        }
        return (ctx->idle_ms >= ctx->cfg.t_hibernate_ms) ? INK_PM_HIBERNATE : INK_PM_STANDBY;
    case INK_PM_HIBERNATE:
    default:
        return INK_PM_HIBERNATE;
    }
}

ink_pm_state_t ink_pm_tick(ink_pm_ctx_t *ctx, uint32_t dt_ms)
{
    ink_pm_state_t next;

    if (ctx == NULL) {
        return INK_PM_ACTIVE;
    }
    ctx->idle_ms += dt_ms;
    next = ink_pm_next_state(ctx);
    if (next != ctx->state) {
        ctx->state = next;
        ctx->idle_ms = 0u; /* 进入新状态后重新计时 */
        if (next != INK_PM_ACTIVE) {
            ctx->entered_low_power = true;
        }
    }
    return ctx->state;
}

ink_err_t ink_pm_on_event(ink_pm_ctx_t *ctx, ink_pm_event_t ev)
{
    if (ctx == NULL) {
        return INK_ERR_ARG;
    }
    if (!ink_pm_can_wake(ctx->state, ev)) {
        return INK_ERR_WAKE_UNSUPPORTED;
    }
    if (ev == INK_PM_EV_TICK) {
        return INK_OK;
    }
    /* 任何真实输入/唤醒都回到 ACTIVE。 */
    ctx->state = INK_PM_ACTIVE;
    ctx->idle_ms = 0u;
    ctx->entered_low_power = false;
    return INK_OK;
}

ink_err_t ink_pm_aon_map(uint8_t aon_src, uint32_t *out_addr, uint32_t *out_mask)
{
    /* 寄存器映射属于硬件知识，真源在 HAL；这里只是给上层一个纯查询入口。 */
    return ink_hal_pmu_aon_map(aon_src, out_addr, out_mask);
}

static void config_wake_sources(ink_pm_state_t st)
{
    /* RTC / 霍尔 / 电源键在所有低功耗态都要开：这是 standby 唯一能回来的三条路。 */
    (void)ink_hal_pmu_wake_enable(INK_AON_SRC_RTC, true);
    (void)ink_hal_pmu_wake_enable(INK_AON_SRC_HALL, true);
    (void)ink_hal_pmu_wake_enable(INK_AON_SRC_POWER_KEY, true);
    (void)ink_hal_pmu_wake_enable(INK_AON_SRC_BLE, (st != INK_PM_HIBERNATE));
    (void)ink_hal_pmu_wake_enable(INK_AON_SRC_CHARGER, (st == INK_PM_LIGHT) || (st == INK_PM_DEEP));
    /* 显式请求一次「触摸唤醒源」：因为 PA26 不在 AON 0-20 内，
     * 这里必然返回 INK_ERR_WAKE_UNSUPPORTED。把硬件事实写进运行期行为，
     * 未来有人试图「打开 standby 触摸唤醒」时会立刻撞到错误，而不是静默失效。 */
    (void)ink_hal_pmu_wake_enable(INK_AON_SRC_TOUCH, true);
}

ink_err_t ink_pm_prepare_hibernate(void)
{
    ink_err_t err;

    /* ADR-07 规定的顺序：unmount → nvm flush → 关前光 → 写 RTC 闹钟。
     * 顺序不能改：先关前光再 flush 的话，flush 期间的日志会打在黑屏上；
     * 先写闹钟再 unmount 的话，唤醒时文件系统还挂着。 */
    err = ink_fs_unmount_all();
    if (err != INK_OK) {
        return err;
    }
    err = ink_nvm_flush();
    if (err != INK_OK) {
        return err;
    }
    (void)ink_bl_enable(false);
    return ink_hal_rtc_set_alarm(ink_hal_rtc_now() + 3600u, 0u);
}

ink_err_t ink_pm_enter(ink_pm_ctx_t *ctx, ink_pm_state_t st)
{
    uint8_t mode;
    ink_err_t err;

    if (ctx == NULL) {
        return INK_ERR_ARG;
    }
    switch (st) {
    case INK_PM_LIGHT:
        mode = INK_HW_PMU_SLEEP_LIGHT;
        break;
    case INK_PM_DEEP:
        mode = INK_HW_PMU_SLEEP_DEEP;
        break;
    case INK_PM_STANDBY:
        mode = INK_HW_PMU_SLEEP_STANDBY;
        break;
    case INK_PM_HIBERNATE:
        err = ink_pm_prepare_hibernate();
        if (err != INK_OK) {
            return err;
        }
        /* HIBERNATE 需要全域掉电（PSRAM 不保留），由冷启动路径接手；
         * 这里先落到 standby，剩下的交给 bootloader。 */
        mode = INK_HW_PMU_SLEEP_STANDBY;
        break;
    default:
        return INK_ERR_ARG;
    }

    config_wake_sources(st);
    ctx->state = st;
    ctx->idle_ms = 0u;
    if (st != INK_PM_ACTIVE) {
        ctx->entered_low_power = true;
    }
    return ink_hal_pmu_enter(mode);
}
