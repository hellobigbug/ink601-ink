/* ink_svc_power.h —— 电源六态状态机 + 设备投票 + 超时阶梯（ADR-07）
 *
 * 状态与断电范围：
 *   PM_ACTIVE     —                        （运行）
 *   PM_LIGHT      仅 CPU 核与高速时钟域     < 0.5 µs 唤醒，任意中断（含触摸 PA26）
 *   PM_DEEP       时钟树 + 多数外设域       250 µs，RTC/唤醒 IO/GPIO/LPTIM/BT（含触摸）
 *   PM_STANDBY    HCPU 主域 + PSRAM 主域    1 ms，**仅** 霍尔/电源键/RTC/BLE(LCPU)
 *   PM_HIBERNATE  全域掉电，PSRAM 不保留    > 2 ms，RTC/唤醒 IO
 *
 * ★ 硬件硬约束：PA26（触摸 IRQ）**不在 AON 唤醒源 0–20 范围内**，
 *   所以 PM_STANDBY 下触摸**无法唤醒**。这是原厂同样存在的物理事实，
 *   不是 bug，不能靠软件「绕过」。产品化解法是设置项「触摸唤醒」：
 *     关闭（默认，最省电）：超时后进 PM_STANDBY，屏幕提示「开盖或按电源键唤醒」
 *     开启（更耗电）      ：超时后停在 PM_DEEP，触摸可唤醒
 */
#ifndef INK601_SVC_INK_SVC_POWER_H
#define INK601_SVC_INK_SVC_POWER_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_PM_ACTIVE = 0,
    INK_PM_LIGHT = 1,
    INK_PM_DEEP = 2,
    INK_PM_STANDBY = 3,
    INK_PM_HIBERNATE = 4
} ink_pm_state_t;

typedef enum {
    INK_PM_EV_INPUT = 0,     /* 触摸 / 按键 / 霍尔 → 回到 ACTIVE */
    INK_PM_EV_TICK,          /* 定时器推进空闲计时 */
    INK_PM_EV_WAKE_HALL,
    INK_PM_EV_WAKE_KEY,
    INK_PM_EV_WAKE_RTC,
    INK_PM_EV_WAKE_TOUCH,
    INK_PM_EV_WAKE_BLE,
    INK_PM_EV_WAKE_CHARGER
} ink_pm_event_t;

/* 设备投票位：渲染/送显期间投 PM_LIGHT 票，强制不低于 LIGHT。 */
#define INK_PM_VOTE_RENDER (1u << 0)
#define INK_PM_VOTE_EPD (1u << 1)
#define INK_PM_VOTE_BLE (1u << 2)
#define INK_PM_VOTE_SVC (1u << 3)

typedef struct {
    uint32_t t_light_ms;
    uint32_t t_deep_ms;
    uint32_t t_standby_ms;
    uint32_t t_hibernate_ms;
    bool touch_wake;        /* 「触摸唤醒」设置 */
    bool hibernate_enabled; /* 默认关 */
} ink_pm_cfg_t;

typedef struct {
    ink_pm_state_t state;
    uint32_t idle_ms;   /* 当前状态已空闲时长 */
    uint8_t votes;
    ink_pm_cfg_t cfg;
    bool entered_low_power; /* 本轮是否已真正进过低功耗（供测试断言） */
} ink_pm_ctx_t;

void ink_pm_cfg_default(ink_pm_cfg_t *cfg);
void ink_pm_init(ink_pm_ctx_t *ctx, const ink_pm_cfg_t *cfg);

/* 投票：渲染/送显期间必须 hold 住 LIGHT。 */
void ink_pm_vote(ink_pm_ctx_t *ctx, uint8_t vote, bool on);
uint8_t ink_pm_votes(const ink_pm_ctx_t *ctx);

/* 纯函数：给定状态与空闲时长，返回应迁移到的状态。
 * 投票非 0 时不低于 LIGHT；touch_wake 开启时超时阶梯停在 DEEP。 */
ink_pm_state_t ink_pm_next_state(const ink_pm_ctx_t *ctx);

/* 推进空闲计时并迁移。 */
ink_pm_state_t ink_pm_tick(ink_pm_ctx_t *ctx, uint32_t dt_ms);

/* 事件：唤醒事件校验「该唤醒源在当前状态是否可用」，不可用返回
 * INK_ERR_WAKE_UNSUPPORTED（standby + 触摸就命中这条）。 */
ink_err_t ink_pm_on_event(ink_pm_ctx_t *ctx, ink_pm_event_t ev);

/* 纯函数：唤醒源可用性表。 */
bool ink_pm_can_wake(ink_pm_state_t st, ink_pm_event_t ev);

/* AON 唤醒源编号映射：0-15 → 0x500C0020 位图；16-20 → 0x500C0028 的 3bit 字段。
 * 触摸（PA26）不在 0-20 内，返回 INK_ERR_WAKE_UNSUPPORTED。 */
ink_err_t ink_pm_aon_map(uint8_t aon_src, uint32_t *out_addr, uint32_t *out_mask);

/* 真正进入低功耗：配置 AON 唤醒源 → 写 PMU 睡眠寄存器。 */
ink_err_t ink_pm_enter(ink_pm_ctx_t *ctx, ink_pm_state_t st);

/* 进入 HIBERNATE 前的收尾顺序（ADR-07）：
 *   fs_unmount_all() → nvm_flush() → 关前光 → 写 RTC 唤醒闹钟。 */
ink_err_t ink_pm_prepare_hibernate(void);

const char *ink_pm_state_name(ink_pm_state_t st);

#endif /* INK601_SVC_INK_SVC_POWER_H */
