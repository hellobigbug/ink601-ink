/* test_adr21_22.c —— ADR-21 分区刷新强度 + ADR-22 快捷面板的单元测试
 *
 * ADR-21：区域类别 → 强度、计划构建 / 并集 / 强区判定、
 *         同轮扫描同步（commit_count 恒为 1）、手动全刷的三个入口。
 * ADR-22：四圆钮布局与命中、按下 → PRESSED → 松手 → EXECUTED 状态机、
 *         最小脏矩形、蓝牙「未连接也能关 / 无配对不乱连」、前光快捷档。
 */
#include "test_framework.h"
#include "ink601/app/ink_app_settings.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_refresh.h"
#include "ink601/ui/ink_ui_quick_panel.h"

/* ================= ADR-21 分区刷新强度 ================= */

void ink_test_run_adr21(void)
{
    ink_refresh_plan_t plan;
    ink_rect_t r;
    ink_rect_t a;
    ink_rect_t b;
    ink_rect_t d;
    uint8_t i;

    INK_TEST_BEGIN("adr21: 区域类别 → 刷新强度（封面/材质/图片/正文强，其余柔和）");
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_COVER), INK_REFRESH_INTENSITY_STRONG);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_SHELF_MATERIAL),
                 INK_REFRESH_INTENSITY_STRONG);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_IMAGE), INK_REFRESH_INTENSITY_STRONG);
    /* 正文文字区归强：成像质量优先（柔和差分会把上一页的字缘灰留在新页上）。
     * 但这只影响「刷多强」，翻页仍走局刷波形，不因此全刷。 */
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_BODY_TEXT), INK_REFRESH_INTENSITY_STRONG);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_STATUS_BAR),
                 INK_REFRESH_INTENSITY_SOFT);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_HEADER), INK_REFRESH_INTENSITY_SOFT);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_PAGER), INK_REFRESH_INTENSITY_SOFT);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_SETTINGS_LIST),
                 INK_REFRESH_INTENSITY_SOFT);
    INK_CHECK_EQ(ink_refresh_intensity_of(INK_REFRESH_KIND_COUNT), INK_REFRESH_INTENSITY_SOFT);
    INK_TEST_END();

    INK_TEST_BEGIN("adr21: 正文归强但翻页仍走局刷 —— 强度不改变「刷不刷」");
    /* plan_build 用正文类别建出来的计划必须是强区，
     * 而全刷/区域全刷的决策仍然只由 ADR-04 的残影预算决定。 */
    r = ink_rect_make(0, 96, 758, 800);
    INK_CHECK_EQ(ink_refresh_plan_build(&plan, &r, INK_REFRESH_KIND_BODY_TEXT), INK_OK);
    INK_CHECK_EQ(plan.zones[0].intensity, INK_REFRESH_INTENSITY_STRONG);
    INK_CHECK(ink_refresh_plan_has_strong(&plan));
    /* 残影分很低的正文页：决策仍是局刷，不是全刷。
     * req 传 NULL → 用 ghost 自己的阈值（G_FULL=96 / G_MEAN=48 / N_FULL=64）。 */
    {
        static ink_ghost_t g;
        ink_rect_t dirty = ink_rect_make(0, 96, 758, 800);
        ink_ghost_init(&g);
        INK_CHECK_EQ(ink_ghost_decide(&g, &dirty, NULL), INK_REFRESH_PARTIAL);
        /* 同一个脏区、残影分打满：才轮到区域全刷 —— 决策与强度无关。 */
        ink_ghost_accumulate_uniform(&g, &dirty, 255u, ink_ghost_k_temp_x10(20));
        INK_CHECK_EQ(ink_ghost_decide(&g, &dirty, NULL), INK_REFRESH_REGION_FULL);
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr21: 计划构建 / 并集 / 强区判定");
    ink_refresh_plan_init(&plan);
    INK_CHECK_EQ(plan.count, 0);
    d = ink_refresh_plan_bounds(&plan);
    INK_CHECK(ink_rect_is_empty(&d));
    r = ink_rect_make(0, 0, 758, 40);
    INK_CHECK_EQ(ink_refresh_plan_build(&plan, &r, INK_REFRESH_KIND_STATUS_BAR), INK_OK);
    INK_CHECK_EQ(plan.count, 1);
    INK_CHECK_EQ(plan.zones[0].intensity, INK_REFRESH_INTENSITY_SOFT);
    INK_CHECK(!ink_refresh_plan_has_strong(&plan));
    a = ink_rect_make(0, 96, 200, 300);
    INK_CHECK_EQ(ink_refresh_plan_add(&plan, &a, INK_REFRESH_KIND_COVER), INK_OK);
    INK_CHECK_EQ(plan.count, 2);
    INK_CHECK(ink_refresh_plan_has_strong(&plan));
    b = ink_refresh_plan_bounds(&plan);
    INK_CHECK_EQ(b.x, 0);
    INK_CHECK_EQ(b.y, 0);
    INK_CHECK_EQ(b.w, 758);
    INK_CHECK_EQ(b.h, 396); /* 40 与 96+300 的并集 */
    /* 空脏区 = 没有计划。 */
    INK_CHECK_EQ(ink_refresh_plan_build(&plan, &r, INK_REFRESH_KIND_COVER), INK_OK);
    d = ink_rect_make(0, 0, 0, 0);
    INK_CHECK_EQ(ink_refresh_plan_build(&plan, &d, INK_REFRESH_KIND_COVER), INK_ERR_EMPTY);
    INK_CHECK_EQ(ink_refresh_plan_build(NULL, &a, INK_REFRESH_KIND_COVER), INK_ERR_ARG);
    INK_CHECK_EQ(ink_refresh_plan_add(NULL, &a, INK_REFRESH_KIND_COVER), INK_ERR_ARG);
    INK_CHECK_EQ(ink_refresh_plan_add(&plan, &d, INK_REFRESH_KIND_COVER), INK_ERR_ARG); /* 空矩形 */
    d = ink_refresh_plan_bounds(NULL);
    INK_CHECK(ink_rect_is_empty(&d));
    INK_CHECK(!ink_refresh_plan_has_strong(NULL));
    /* 计划槽位上限 8。 */
    ink_refresh_plan_init(&plan);
    for (i = 0u; i < (uint8_t)INK_REFRESH_PLAN_MAX; ++i) {
        INK_CHECK_EQ(ink_refresh_plan_add(&plan, &a, INK_REFRESH_KIND_COVER), INK_OK);
    }
    INK_CHECK_EQ(ink_refresh_plan_add(&plan, &a, INK_REFRESH_KIND_COVER), INK_ERR_OVERFLOW);
    INK_TEST_END();

    INK_TEST_BEGIN("adr21: 同轮扫描同步 —— 一次提交恒为 1 次扫描");
    ink_refresh_plan_init(&plan);
    INK_CHECK_EQ(ink_refresh_plan_commit_count(&plan), 1); /* 空计划也是 1 */
    a = ink_rect_make(0, 0, 758, 40);
    (void)ink_refresh_plan_add(&plan, &a, INK_REFRESH_KIND_STATUS_BAR); /* 柔和 */
    b = ink_rect_make(0, 96, 758, 300);
    (void)ink_refresh_plan_add(&plan, &b, INK_REFRESH_KIND_COVER); /* 强 */
    INK_CHECK_EQ(plan.count, 2);
    INK_CHECK(ink_refresh_plan_has_strong(&plan));
    /* 强弱区并存也必须只提交一次：分多段等待正是 ADR-21 要消灭的行为。 */
    INK_CHECK_EQ(ink_refresh_plan_commit_count(&plan), 1);
    INK_CHECK_EQ(ink_refresh_plan_commit_count(NULL), 1);
    /* 送显矩形是并集：LCDC 一次只写一组 x/y/w/h，
     * 所以同轮扫描只能拿并集一次送出去，不能按 zones[] 逐块送。 */
    d = ink_refresh_plan_bounds(&plan);
    INK_CHECK_EQ(d.x, 0);
    INK_CHECK_EQ(d.y, 0);
    INK_CHECK_EQ(d.w, 758);
    INK_CHECK_EQ(d.h, 396);
    INK_CHECK_EQ(plan.union_rect.x, d.x);
    INK_CHECK_EQ(plan.union_rect.y, d.y);
    INK_CHECK_EQ(plan.union_rect.w, d.w);
    INK_CHECK_EQ(plan.union_rect.h, d.h);
    /* 正文强区与状态栏柔和区并存：仍然是 1 次提交 + 1 个并集矩形。 */
    ink_refresh_plan_init(&plan);
    INK_CHECK(ink_rect_is_empty(&plan.union_rect));
    (void)ink_refresh_plan_add(&plan, &a, INK_REFRESH_KIND_STATUS_BAR);
    (void)ink_refresh_plan_add(&plan, &b, INK_REFRESH_KIND_BODY_TEXT);
    INK_CHECK_EQ(ink_refresh_plan_commit_count(&plan), 1);
    INK_CHECK_EQ(plan.union_rect.h, 396);
    /* 空矩形不参与并集：append 失败时 union_rect 不能被污染。 */
    {
        ink_rect_t empty = ink_rect_make(0, 0, 0, 0);
        ink_refresh_plan_t before = plan;
        INK_CHECK_EQ(ink_refresh_plan_add(&plan, &empty, INK_REFRESH_KIND_COVER), INK_ERR_ARG);
        INK_CHECK_EQ(plan.count, before.count);
        INK_CHECK_EQ(plan.union_rect.w, before.union_rect.w);
        INK_CHECK_EQ(plan.union_rect.h, before.union_rect.h);
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr21: 手动全刷请求（三个入口共用同一个标志）");
    ink_nvm_reset();
    ink_refresh_manual_full_reset();
    INK_CHECK_EQ(ink_refresh_manual_full_count(), 0);
    INK_CHECK(!ink_refresh_manual_full_take());
    /* 入口一：快捷面板。 */
    ink_refresh_manual_full();
    INK_CHECK_EQ(ink_refresh_manual_full_count(), 1);
    INK_CHECK(ink_refresh_manual_full_take());
    INK_CHECK(!ink_refresh_manual_full_take()); /* 取走即清：一次请求只刷一次 */
    /* 入口二：设置「研墨」。 */
    ink_settings_manual_full();
    INK_CHECK_EQ(ink_refresh_manual_full_count(), 2);
    INK_CHECK(ink_refresh_manual_full_take());
    /* 入口三：电源键长按（可配，默认关）。 */
    INK_CHECK(!ink_settings_power_long_full());
    ink_settings_set_power_long_full(true);
    INK_CHECK(ink_settings_power_long_full());
    ink_settings_manual_full();
    INK_CHECK_EQ(ink_refresh_manual_full_count(), 3);
    INK_CHECK(ink_refresh_manual_full_take());
    ink_settings_set_power_long_full(false);
    INK_CHECK(!ink_settings_power_long_full());
    /* 「研墨」是动作不占独立 KV 键，但它绑在电源键长按那份开关上。 */
    INK_CHECK_EQ(ink_settings_kv_key(INK_SET_MANUAL_FULL), INK_KV_POWER_LONG_FULL);
    INK_CHECK(ink_str_eq(ink_settings_title(INK_SET_MANUAL_FULL), "研墨"));
    INK_CHECK(ink_str_len(ink_settings_item_note(INK_SET_MANUAL_FULL, false)) > 0u);
    INK_CHECK(ink_str_len(ink_settings_item_title(INK_SET_MANUAL_FULL, true)) > 0u);
    INK_CHECK(ink_str_len(ink_settings_item_title((ink_settings_item_t)99, false)) > 0u);
    INK_CHECK_EQ(ink_settings_item_note((ink_settings_item_t)99, false)[0], '\0');
    INK_TEST_END();
}

/* ================= ADR-22 快捷面板 ================= */

void ink_test_run_adr22(void)
{
    ink_quick_panel_t p;
    ink_rect_t r0;
    ink_rect_t r1;
    ink_rect_t r3;
    ink_rect_t d;
    uint8_t hit;
    uint8_t i;

    INK_TEST_BEGIN("adr22: 四个圆钮布局与命中（蓝牙 / 全刷 / 锁屏 / 前光）");
    ink_qp_init(&p);
    INK_CHECK_EQ(INK_QP_BTN_COUNT, 4);
    r0 = ink_qp_button_rect(0u);
    r1 = ink_qp_button_rect(1u);
    r3 = ink_qp_button_rect(3u);
    INK_CHECK_EQ(r0.w, INK_QP_BTN_DIAMETER);
    INK_CHECK_EQ(r0.h, INK_QP_BTN_DIAMETER);
    INK_CHECK(r0.x > 0); /* 居中：左边留白 */
    INK_CHECK_EQ(r1.x - r0.x, INK_QP_BTN_DIAMETER + INK_QP_BTN_GAP);
    INK_CHECK(r3.x + r3.w < INK_HW_PANEL_VISIBLE_W);
    d = ink_qp_button_rect(9u); /* 越界下标 → 空矩形，不是越界访问 */
    INK_CHECK(ink_rect_is_empty(&d));
    /* 触控目标 ≥ 56 px（ADR-11）。 */
    INK_CHECK(r0.w >= INK_UI_TOUCH_MIN_PX);
    /* 面板收起时点不中任何钮。 */
    INK_CHECK_EQ(ink_qp_hit(&p, (int16_t)(r0.x + 10), (int16_t)(r0.y + 10)), 0xFF);
    p.visible = true;
    hit = ink_qp_hit(&p, (int16_t)(r0.x + 10), (int16_t)(r0.y + 10));
    INK_CHECK_EQ(hit, INK_QP_BTN_BLE);
    hit = ink_qp_hit(&p, (int16_t)(r3.x + 10), (int16_t)(r3.y + 10));
    INK_CHECK_EQ(hit, INK_QP_BTN_FRONT_LIGHT);
    INK_CHECK_EQ(ink_qp_hit(&p, 5, 5), 0xFF); /* 面板外 */
    INK_CHECK_EQ(ink_qp_hit(NULL, 0, 0), 0xFF);
    INK_TEST_END();

    INK_TEST_BEGIN("adr22: 状态机 按下 → PRESSED（圆内填充变化，不是缩放）→ 松手 → EXECUTED");
    ink_qp_init(&p);
    p.visible = true;
    INK_CHECK_EQ(p.state, INK_QP_ST_IDLE);
    INK_CHECK_EQ(ink_qp_fill_gray(INK_QP_ST_IDLE, 15u), 15);
    INK_CHECK_EQ(ink_qp_fill_gray(INK_QP_ST_PRESSED, 15u), 0); /* 圆内反白 */
    INK_CHECK_EQ(ink_qp_fill_gray(INK_QP_ST_PRESSED, 0u), 15);
    INK_CHECK_EQ(ink_qp_fill_gray(INK_QP_ST_EXECUTED, 15u), 15);
    /* 按下只给反馈，不执行。 */
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_BLE), INK_OK);
    INK_CHECK_EQ(p.state, INK_QP_ST_PRESSED);
    INK_CHECK_EQ(p.pressed, INK_QP_BTN_BLE);
    INK_CHECK_EQ(ink_qp_press(&p, 9u), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_qp_press(NULL, 0u), INK_ERR_ARG);
    /* 圆钮尺寸不变：按压反馈是填充而不是缩放（墨水屏没有动画）。 */
    INK_CHECK_EQ(ink_qp_button_rect(INK_QP_BTN_BLE).w, INK_QP_BTN_DIAMETER);
    INK_CHECK_EQ(ink_qp_button_rect(INK_QP_BTN_BLE).h, INK_QP_BTN_DIAMETER);
    INK_TEST_END();

    INK_TEST_BEGIN("adr22: 状态改变只刷新必要区域（最小脏矩形）");
    ink_qp_init(&p);
    p.visible = true;
    d = ink_qp_dirty_rect(&p);
    INK_CHECK(ink_rect_is_empty(&d));
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_LOCK), INK_OK);
    d = ink_qp_dirty_rect(&p);
    r1 = ink_qp_button_rect(INK_QP_BTN_LOCK);
    INK_CHECK_EQ(d.x, r1.x);
    INK_CHECK_EQ(d.y, r1.y);
    INK_CHECK_EQ(d.w, INK_QP_BTN_DIAMETER); /* 只圈住那一个圆，不是整屏 */
    INK_CHECK_EQ(d.h, INK_QP_BTN_DIAMETER);
    INK_CHECK(d.w < INK_HW_PANEL_VISIBLE_W);
    ink_qp_cancel(&p);
    INK_CHECK_EQ(p.state, INK_QP_ST_IDLE);
    d = ink_qp_dirty_rect(&p);
    INK_CHECK(ink_rect_is_empty(&d));
    d = ink_qp_dirty_rect(NULL);
    INK_CHECK(ink_rect_is_empty(&d));
    INK_TEST_END();

    INK_TEST_BEGIN("adr22: 蓝牙未连接也能立即关闭；没有配对记录不随意连接");
    ink_qp_init(&p);
    p.visible = true;
    p.ble_on = true;
    p.ble_connected = false; /* 没连上 */
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_BLE), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_BLE), INK_QP_ACT_BLE_OFF);
    INK_CHECK(!p.ble_on);
    INK_CHECK_EQ(p.state, INK_QP_ST_EXECUTED);
    /* 没有配对记录：不开广播，不连附近设备。 */
    p.has_bond = false;
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_BLE), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_BLE), INK_QP_ACT_BLE_NO_BOND);
    INK_CHECK(!p.ble_on);
    /* 有配对记录才重连。 */
    p.has_bond = true;
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_BLE), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_BLE), INK_QP_ACT_BLE_ON);
    INK_CHECK(p.ble_on);
    INK_TEST_END();

    INK_TEST_BEGIN("adr22: 全刷钮触发手动全刷；滑出圆外松手 = 取消；前光档循环");
    ink_refresh_manual_full_reset();
    ink_qp_init(&p);
    p.visible = true;
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_FULL_REFRESH), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_FULL_REFRESH), INK_QP_ACT_FULL_REFRESH);
    INK_CHECK_EQ(ink_refresh_manual_full_count(), 1); /* 快捷面板是手动全刷入口之一 */
    INK_CHECK(ink_refresh_manual_full_take());
    /* 按着 A 滑到 B 再松手 = 取消，什么都不做。 */
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_BLE), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_LOCK), INK_QP_ACT_NONE);
    INK_CHECK_EQ(p.state, INK_QP_ST_IDLE);
    INK_CHECK_EQ(ink_refresh_manual_full_count(), 1); /* 取消不产生全刷 */
    /* 没按就松手 = 无动作。 */
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_LOCK), INK_QP_ACT_NONE);
    INK_CHECK_EQ(ink_qp_release(NULL, 0u), INK_QP_ACT_NONE);
    INK_CHECK_EQ(ink_qp_release(&p, 9u), INK_QP_ACT_NONE);
    /* 锁屏钮只发意图。 */
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_LOCK), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_LOCK), INK_QP_ACT_LOCK);
    /* 前光快捷档 0 → 25 → 50 → 75 → 100 → 0（替代 WiFi 钮）。 */
    INK_CHECK_EQ(p.frontlight_level, 0);
    for (i = 0u; i < 4u; ++i) {
        INK_CHECK_EQ(ink_qp_cycle_frontlight(&p), (uint8_t)((i + 1u) * 25u));
    }
    INK_CHECK_EQ(ink_qp_cycle_frontlight(&p), 0); /* 第 5 档回到 0 */
    INK_CHECK_EQ(ink_qp_cycle_frontlight(NULL), 0);
    INK_CHECK_EQ(ink_qp_press(&p, INK_QP_BTN_FRONT_LIGHT), INK_OK);
    INK_CHECK_EQ(ink_qp_release(&p, INK_QP_BTN_FRONT_LIGHT), INK_QP_ACT_FRONT_LIGHT);
    INK_CHECK_EQ(p.frontlight_level, 25);
    INK_TEST_END();
}
