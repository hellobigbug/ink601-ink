/* ink_svc_input.h —— 输入：触摸 / 电源键 / 霍尔 → 统一事件
 *
 * 手势判定是纯函数：给定按下点、抬起点与时间差，返回 tap / long_press / swipe_*。
 * 判定阈值全部来自 ink_config.h，测试可以直接验证边界。
 */
#ifndef INK601_SVC_INK_SVC_INPUT_H
#define INK601_SVC_INK_SVC_INPUT_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_EV_NONE = 0,
    INK_EV_TOUCH_DOWN,
    INK_EV_TOUCH_MOVE,
    INK_EV_TOUCH_UP,
    INK_EV_TAP,
    INK_EV_LONG_PRESS,
    INK_EV_SWIPE_LEFT,
    INK_EV_SWIPE_RIGHT,
    INK_EV_SWIPE_UP,
    INK_EV_SWIPE_DOWN,
    INK_EV_KEY_POWER,
    INK_EV_KEY_POWER_LONG,
    INK_EV_HALL_OPEN,
    INK_EV_HALL_CLOSE,
    INK_EV_CHARGER_IN,
    INK_EV_CHARGER_OUT,
    INK_EV_BLE_CONNECTED,
    INK_EV_BLE_DISCONNECTED
} ink_input_ev_t;

typedef struct {
    ink_input_ev_t type;
    int16_t x;
    int16_t y;
    uint32_t ts_ms;
} ink_input_t;

typedef struct {
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    uint32_t dt_ms;
} ink_gesture_t;

void ink_input_init(void);

/* 事件队列（容量 INK_EVQ_DEPTH）。 */
ink_err_t ink_input_push(const ink_input_t *ev);
ink_err_t ink_input_pop(ink_input_t *out);
uint16_t ink_input_pending(void);
void ink_input_clear(void);

/* 手势判定（纯函数）。 */
ink_input_ev_t ink_input_classify(const ink_gesture_t *g);

/* 轮询硬件：触摸（GT6972）+ 电源键（PA34）+ 霍尔（PA44）→ 推入队列。
 * 主机桩不会产生事件（除非调用 ink_input_host_inject）。 */
void ink_input_poll(void);
void ink_input_host_inject(const ink_gesture_t *g);

#endif /* INK601_SVC_INK_SVC_INPUT_H */
