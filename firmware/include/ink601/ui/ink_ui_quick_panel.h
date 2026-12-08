/* ink_ui_quick_panel.h —— 下拉快捷面板（ADR-22）
 *
 * 从屏幕顶边向下滑呼出圆形按钮组；向上滑或点面板外部收起。
 * 四个圆钮：蓝牙 / 全刷 / 锁屏 / 前光亮度。
 * BC-601 没有 WiFi，所以第四个钮是**前光亮度**而不是 kiikoread 的 WiFi 钮。
 *
 * 状态机（ADR-11 动效一节）：按下 → PRESSED（圆内填充变化，**不是缩放**）→ 松手 → EXECUTED。
 * 墨水屏没有动画，「按下反馈」只能用形状与灰度表达：圆内反白就是最省刷新面积的反馈。
 */
#ifndef INK601_UI_INK_UI_QUICK_PANEL_H
#define INK601_UI_INK_UI_QUICK_PANEL_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_QP_BTN_BLE = 0,
    INK_QP_BTN_FULL_REFRESH, /* 手动全刷，清残影 */
    INK_QP_BTN_LOCK,         /* 按当前样式进入锁屏 */
    INK_QP_BTN_FRONT_LIGHT,  /* 前光亮度快捷档（替代 WiFi 钮） */
    INK_QP_BTN_COUNT
} ink_qp_button_t;

typedef enum {
    INK_QP_ST_IDLE = 0,
    INK_QP_ST_PRESSED = 1,  /* 圆内填充已变化，动作**未**执行 */
    INK_QP_ST_EXECUTED = 2  /* 松手，动作已执行 */
} ink_qp_state_t;

/* 面板动作的结果。区分「做了」与「为什么没做」，UI 才能给出对的提示。 */
typedef enum {
    INK_QP_ACT_NONE = 0,
    INK_QP_ACT_BLE_ON,
    INK_QP_ACT_BLE_OFF,
    INK_QP_ACT_BLE_NO_BOND,     /* 没有配对记录 → 不随意连接附近设备 */
    INK_QP_ACT_FULL_REFRESH,
    INK_QP_ACT_LOCK,
    INK_QP_ACT_FRONT_LIGHT,
    INK_QP_ACT_COUNT
} ink_qp_action_t;

typedef struct {
    ink_qp_state_t state;
    uint8_t pressed;          /* 当前按下的按钮下标，无则 0xFF */
    uint8_t last_executed;    /* 最近一次执行完的按钮下标，无则 0xFF */
    uint8_t frontlight_level; /* 0..100，步长 25 */
    bool ble_on;
    bool ble_connected;
    bool has_bond;            /* 有配对记录才允许主动重连 */
    bool visible;
} ink_quick_panel_t;

void ink_qp_init(ink_quick_panel_t *p);

/* 纯函数：第 idx 个圆钮的包围矩形（四个圆等距排在顶边下拉面板里）。 */
ink_rect_t ink_qp_button_rect(uint8_t idx);
/* 纯函数：命中测试。返回按钮下标，没点中返回 0xFF。 */
uint8_t ink_qp_hit(const ink_quick_panel_t *p, int16_t x, int16_t y);
/* 纯函数：圆内填充灰度。PRESSED 时反白，其余用底色 —— 按压反馈靠填充而不是缩放。 */
uint8_t ink_qp_fill_gray(ink_qp_state_t st, uint8_t base_gray);
/* 纯函数：状态改变时的**最小**脏矩形。只圈住受影响的圆，不整屏重绘。 */
ink_rect_t ink_qp_dirty_rect(const ink_quick_panel_t *p);

/* 按下：只进 PRESSED，不执行任何动作。 */
ink_err_t ink_qp_press(ink_quick_panel_t *p, uint8_t idx);
/* 松手：执行动作并返回结果。idx 与按下时不一致（手指滑出圆外）则取消。 */
ink_qp_action_t ink_qp_release(ink_quick_panel_t *p, uint8_t idx);
void ink_qp_cancel(ink_quick_panel_t *p);

/* 前光快捷档：0 → 25 → 50 → 75 → 100 → 0 循环。返回新亮度。 */
uint8_t ink_qp_cycle_frontlight(ink_quick_panel_t *p);

#endif /* INK601_UI_INK_UI_QUICK_PANEL_H */
