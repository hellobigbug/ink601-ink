/* svc_input.c —— 输入事件队列 + 手势判定
 *
 * 手势判定是纯函数：阈值全在 ink_config.h，边界可以被单测直接钉住。
 * 队列是定长环形缓冲，无动态分配 —— 墨水屏上的内存抖动会直接变成刷新卡顿。
 */
#include "ink601/svc/ink_svc_input.h"
#include "ink601/drv/ink_drv_touch.h"
#include "ink601/drv/ink_drv_misc.h"
#include "ink601/hal/ink_hal.h"

static ink_input_t s_q[INK_EVQ_DEPTH];
static uint16_t s_head;
static uint16_t s_tail;
static uint16_t s_count;

/* poll 用的边沿状态 */
static bool s_prev_down;
static bool s_prev_key;
static bool s_prev_hall;
static int16_t s_x0;
static int16_t s_y0;
static uint32_t s_t0;

void ink_input_init(void)
{
    s_head = 0u;
    s_tail = 0u;
    s_count = 0u;
    s_prev_down = false;
    s_prev_key = false;
    s_prev_hall = false;
    s_x0 = 0;
    s_y0 = 0;
    s_t0 = 0u;
}

ink_err_t ink_input_push(const ink_input_t *ev)
{
    if (ev == NULL) {
        return INK_ERR_ARG;
    }
    if (s_count >= INK_EVQ_DEPTH) {
        return INK_ERR_OVERFLOW; /* 不覆盖旧事件：丢输入比乱序更糟 */
    }
    s_q[s_tail] = *ev;
    s_tail = (uint16_t)((s_tail + 1u) % INK_EVQ_DEPTH);
    s_count++;
    return INK_OK;
}

ink_err_t ink_input_pop(ink_input_t *out)
{
    if (out == NULL) {
        return INK_ERR_ARG;
    }
    if (s_count == 0u) {
        return INK_ERR_EMPTY;
    }
    *out = s_q[s_head];
    s_head = (uint16_t)((s_head + 1u) % INK_EVQ_DEPTH);
    s_count--;
    return INK_OK;
}

uint16_t ink_input_pending(void)
{
    return s_count;
}

void ink_input_clear(void)
{
    s_head = 0u;
    s_tail = 0u;
    s_count = 0u;
}

ink_input_ev_t ink_input_classify(const ink_gesture_t *g)
{
    int32_t dx;
    int32_t dy;
    int32_t adx;
    int32_t ady;

    if (g == NULL) {
        return INK_EV_NONE;
    }
    dx = (int32_t)g->x1 - (int32_t)g->x0;
    dy = (int32_t)g->y1 - (int32_t)g->y0;
    adx = (dx < 0) ? -dx : dx;
    ady = (dy < 0) ? -dy : dy;

    if ((adx <= INK_TAP_MAX_MOVE) && (ady <= INK_TAP_MAX_MOVE)) {
        /* 位移很小：区分点击与长按（长按用于呼出菜单）。 */
        return (g->dt_ms >= INK_LONG_PRESS_MS) ? INK_EV_LONG_PRESS : INK_EV_TAP;
    }
    /* 主轴判定：横向位移占优才算左右滑动。 */
    if (adx >= ady) {
        if (adx >= INK_SWIPE_MIN_DX) {
            return (dx < 0) ? INK_EV_SWIPE_LEFT : INK_EV_SWIPE_RIGHT;
        }
    } else {
        if (ady >= INK_SWIPE_MIN_DY) {
            return (dy < 0) ? INK_EV_SWIPE_UP : INK_EV_SWIPE_DOWN;
        }
    }
    return INK_EV_NONE;
}

static void push_ev(ink_input_ev_t type, int16_t x, int16_t y, uint32_t ts)
{
    ink_input_t ev;

    ev.type = type;
    ev.x = x;
    ev.y = y;
    ev.ts_ms = ts;
    (void)ink_input_push(&ev);
}

void ink_input_poll(void)
{
    ink_touch_frame_t fr;
    bool down;
    bool key;
    bool hall;
    uint32_t now = ink_hal_tick_ms();

    if (ink_touch_read(&fr) == INK_OK) {
        down = (fr.count > 0u);
        if (down && !s_prev_down) {
            s_x0 = fr.pts[0].x;
            s_y0 = fr.pts[0].y;
            s_t0 = now;
            push_ev(INK_EV_TOUCH_DOWN, s_x0, s_y0, now);
        } else if (down && s_prev_down) {
            push_ev(INK_EV_TOUCH_MOVE, fr.pts[0].x, fr.pts[0].y, now);
        } else if (!down && s_prev_down) {
            ink_gesture_t g;
            g.x0 = s_x0;
            g.y0 = s_y0;
            g.x1 = fr.count > 0u ? fr.pts[0].x : s_x0;
            g.y1 = fr.count > 0u ? fr.pts[0].y : s_y0;
            g.dt_ms = now - s_t0;
            push_ev(INK_EV_TOUCH_UP, g.x1, g.y1, now);
            push_ev(ink_input_classify(&g), g.x1, g.y1, now);
        }
        s_prev_down = down;
    }

    key = ink_key_power_pressed();
    if (key && !s_prev_key) {
        push_ev(INK_EV_KEY_POWER, 0, 0, now);
    }
    s_prev_key = key;

    hall = ink_hall_is_open();
    if (hall != s_prev_hall) {
        push_ev(hall ? INK_EV_HALL_OPEN : INK_EV_HALL_CLOSE, 0, 0, now);
    }
    s_prev_hall = hall;
}

void ink_input_host_inject(const ink_gesture_t *g)
{
    uint32_t now = ink_hal_tick_ms();

    if (g == NULL) {
        return;
    }
    push_ev(INK_EV_TOUCH_DOWN, g->x0, g->y0, now);
    push_ev(INK_EV_TOUCH_UP, g->x1, g->y1, now);
    push_ev(ink_input_classify(g), g->x1, g->y1, now);
}
