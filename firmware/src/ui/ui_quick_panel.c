/* ui_quick_panel.c —— 下拉快捷面板（ADR-22）
 *
 * 布局、命中、填充灰度、脏矩形全部是纯函数；只有 release 会真的动系统
 * （蓝牙开关 / 手动全刷 / 锁屏 / 前光）。
 *
 * 关于「只刷新必要区域」：墨水屏上整屏重绘一次要几百毫秒，
 * 面板状态变化只是四个圆里的一个反白，把脏矩形收到那一个圆上，
 * 用户看到的就是「按下去立刻有反馈」，而不是一次黑闪。
 */
#include "ink601/ui/ink_ui_quick_panel.h"
#include "ink601/svc/ink_svc_ble.h"
#include "ink601/svc/ink_svc_refresh.h"
#include "ink601/drv/ink_drv_frontlight.h"

#define QP_NONE 0xFFu

void ink_qp_init(ink_quick_panel_t *p)
{
    if (p == NULL) {
        return;
    }
    ink_mem_set(p, 0, sizeof(*p));
    p->state = INK_QP_ST_IDLE;
    p->pressed = QP_NONE;
    p->last_executed = QP_NONE;
    p->frontlight_level = 0u;
    p->ble_on = false;
    p->ble_connected = false;
    p->has_bond = false;
    p->visible = false;
}

ink_rect_t ink_qp_button_rect(uint8_t idx)
{
    int32_t total;
    int32_t x0;
    int32_t x;

    if (idx >= (uint8_t)INK_QP_BTN_COUNT) {
        return ink_rect_make(0, 0, 0, 0);
    }
    /* 四个圆 + 三个间隙在 758 px 宽上居中：圆心距 = 直径 + 间隙。 */
    total = ((int32_t)INK_QP_BTN_COUNT * INK_QP_BTN_DIAMETER) +
            (((int32_t)INK_QP_BTN_COUNT - 1) * INK_QP_BTN_GAP);
    x0 = ((int32_t)INK_HW_PANEL_VISIBLE_W - total) / 2;
    if (x0 < 0) {
        x0 = 0;
    }
    x = x0 + ((int32_t)idx * (INK_QP_BTN_DIAMETER + INK_QP_BTN_GAP));
    if (x > 32767) {
        x = 32767;
    }
    return ink_rect_make((int16_t)x, INK_QP_PANEL_TOP, INK_QP_BTN_DIAMETER, INK_QP_BTN_DIAMETER);
}

uint8_t ink_qp_hit(const ink_quick_panel_t *p, int16_t x, int16_t y)
{
    uint8_t i;

    if ((p == NULL) || !p->visible) {
        return QP_NONE;
    }
    for (i = 0u; i < (uint8_t)INK_QP_BTN_COUNT; ++i) {
        ink_rect_t r = ink_qp_button_rect(i);
        /* 圆钮按外接正方形判命中：手指在圆角上误触的概率远高于在方角上漏触，
         * 快捷面板是「快速操作」，宁可判中。 */
        if (ink_rect_contains(&r, x, y)) {
            return i;
        }
    }
    return QP_NONE;
}

uint8_t ink_qp_fill_gray(ink_qp_state_t st, uint8_t base_gray)
{
    /* PRESSED = 圆内反白（15 − g）。这是形状/灰度反馈，不是缩放动画：
     * 墨水屏没有动画，缩放只会多刷几帧并留下残影（ADR-11 动效一节）。 */
    if (st == INK_QP_ST_PRESSED) {
        return (uint8_t)(15u - (uint8_t)(base_gray & 0x0Fu));
    }
    return (uint8_t)(base_gray & 0x0Fu);
}

ink_rect_t ink_qp_dirty_rect(const ink_quick_panel_t *p)
{
    ink_rect_t r = ink_rect_make(0, 0, 0, 0);
    ink_rect_t a;
    ink_rect_t b;

    if (p == NULL) {
        return r;
    }
    /* 脏矩形 = 「刚变化的圆」∪「正在按下的圆」。
     * 两者通常相同；只有在「按着 A 滑到 B」时才需要两块都刷。 */
    if (p->pressed != QP_NONE) {
        r = ink_qp_button_rect(p->pressed);
    }
    if (p->last_executed != QP_NONE) {
        a = ink_qp_button_rect(p->last_executed);
        b = ink_rect_union(&r, &a);
        r = b;
    }
    return r;
}

ink_err_t ink_qp_press(ink_quick_panel_t *p, uint8_t idx)
{
    if (p == NULL) {
        return INK_ERR_ARG;
    }
    if (idx >= (uint8_t)INK_QP_BTN_COUNT) {
        return INK_ERR_RANGE;
    }
    /* 只进 PRESSED：动作必须等松手。ADR-22「按下先给圆内反馈，松手才执行」——
     * 按下就执行会让「按错了想取消」变得不可能。 */
    p->state = INK_QP_ST_PRESSED;
    p->pressed = idx;
    return INK_OK;
}

void ink_qp_cancel(ink_quick_panel_t *p)
{
    if (p == NULL) {
        return;
    }
    p->state = INK_QP_ST_IDLE;
    p->pressed = QP_NONE;
}

uint8_t ink_qp_cycle_frontlight(ink_quick_panel_t *p)
{
    if (p == NULL) {
        return 0u;
    }
    p->frontlight_level =
        (uint8_t)((p->frontlight_level >= 100u) ? 0u : (uint8_t)(p->frontlight_level + 25u));
    return p->frontlight_level;
}

static ink_qp_action_t exec_ble(ink_quick_panel_t *p)
{
    if (p->ble_on) {
        /* 关蓝牙永远允许，哪怕当前没连上：用户按这个钮的意图就是「别再连了」。
         * 「未连接也能立即关闭」是 ADR-22 明确要求的行为 —— 反过来做会让
         * 用户在「连不上但一直广播」的状态里没有任何办法退出。 */
        (void)ink_ble_stop_adv();
        (void)ink_ble_disconnect();
        p->ble_on = false;
        p->ble_connected = false;
        return INK_QP_ACT_BLE_OFF;
    }
    if (!p->has_bond) {
        /* 没有配对记录就不广播、不扫描附近设备：
         * 随手连上一个陌生设备比不连危险得多（ADR-22）。 */
        return INK_QP_ACT_BLE_NO_BOND;
    }
    (void)ink_ble_start_adv();
    p->ble_on = true;
    return INK_QP_ACT_BLE_ON;
}

static ink_qp_action_t exec_frontlight(ink_quick_panel_t *p)
{
    ink_bl_state_t st;

    (void)ink_qp_cycle_frontlight(p);
    if (ink_bl_get(&st) != INK_OK) {
        ink_mem_set(&st, 0, sizeof(st));
        st.ct = 50u;
        st.gamma_tenths = INK_BL_GAMMA_DEFAULT_TENTHS;
        st.curve = (uint8_t)INK_BL_CURVE_GAMMA;
    }
    st.bright = p->frontlight_level;
    st.enabled = (st.bright != 0u);
    (void)ink_bl_apply(&st);
    return INK_QP_ACT_FRONT_LIGHT;
}

ink_qp_action_t ink_qp_release(ink_quick_panel_t *p, uint8_t idx)
{
    ink_qp_action_t act = INK_QP_ACT_NONE;

    if ((p == NULL) || (idx >= (uint8_t)INK_QP_BTN_COUNT)) {
        return INK_QP_ACT_NONE;
    }
    if ((p->state != INK_QP_ST_PRESSED) || (p->pressed != idx)) {
        /* 手指滑到别的圆上再松手 = 取消。返回 NONE 让 UI 知道什么都没发生。 */
        ink_qp_cancel(p);
        return INK_QP_ACT_NONE;
    }
    switch ((ink_qp_button_t)idx) {
    case INK_QP_BTN_BLE:
        act = exec_ble(p);
        break;
    case INK_QP_BTN_FULL_REFRESH:
        /* 手动全刷：省去重复绘制，直接对当前帧缓冲全刷（ADR-21）。 */
        ink_refresh_manual_full();
        act = INK_QP_ACT_FULL_REFRESH;
        break;
    case INK_QP_BTN_LOCK:
        act = INK_QP_ACT_LOCK; /* 锁屏样式与壁纸由锁屏模块决定，这里只发意图 */
        break;
    case INK_QP_BTN_FRONT_LIGHT:
        act = exec_frontlight(p);
        break;
    case INK_QP_BTN_COUNT:
    default:
        act = INK_QP_ACT_NONE;
        break;
    }
    p->state = INK_QP_ST_EXECUTED;
    p->last_executed = idx;
    p->pressed = QP_NONE;
    return act;
}
