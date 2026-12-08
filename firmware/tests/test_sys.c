/* test_sys.c —— 画布 / NVM / .inkmeta / 电源 / 电池 / 前光 / 安全的单元测试
 *
 * 覆盖 ADR-03（4bpp 画布与脏矩形）、
 * ADR-07（电源六态与触摸唤醒的硬件限制）、ADR-09（电池曲线与滞回）、
 * ADR-08（前光色温映射）、ADR-10（路径安全与防回滚）。
 */
#include "test_framework.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/drv/ink_drv_battery.h"
#include "ink601/drv/ink_drv_frontlight.h"
#include "ink601/linker/ink_partitions.h"
#include "ink601/svc/ink_svc_canvas.h"
#include "ink601/svc/ink_svc_ota.h"
#include "ink601/svc/ink_svc_power.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/ui/ink_ui_theme.h"

/* ---- 画布 ---- */

void ink_test_run_canvas(void)
{
    static uint8_t fb[2048]; /* 128×32，行步进 128 px → 128*32/2 = 2048 B */
    ink_canvas_t c;
    uint8_t src8[7];
    uint8_t packed[4];
    uint8_t back8[7];
    ink_rect_t r;
    uint32_t i;

    INK_TEST_BEGIN("canvas: 4bpp 打包/解包往返（含奇数像素）");
    for (i = 0; i < 7u; ++i) {
        src8[i] = (uint8_t)(i * 37u);
    }
    ink_canvas_pack_8bpp_to_4bpp(src8, 7u, packed);
    ink_canvas_unpack_4bpp_to_8bpp(packed, 7u, back8);
    for (i = 0; i < 7u; ++i) {
        INK_CHECK_EQ(back8[i] >> 4, src8[i] >> 4);
    }
    /* 高位在前：偶数像素在 nibble 高位（ADR-03）。 */
    INK_CHECK_EQ(packed[0], (uint8_t)(((src8[0] >> 4) << 4) | (src8[1] >> 4)));
    /* 第 7 个像素不存在，低 nibble 保持 0（不能被下一轮写入污染）。 */
    INK_CHECK_EQ(packed[3], (uint8_t)((src8[6] >> 4) << 4));
    INK_TEST_END();

    INK_TEST_BEGIN("canvas: 像素读写与越界忽略");
    INK_CHECK_EQ(ink_canvas_init(&c, fb, 128, 32, 128), INK_OK);
    INK_CHECK_EQ(ink_canvas_init(&c, fb, 128, 32, 64), INK_ERR_ARG);
    ink_canvas_clear(&c, INK_GRAY_PAPER);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 0, 0), INK_GRAY_PAPER);
    ink_canvas_set_px(&c, 1, 1, 3u);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 1, 1), 3);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 0, 1), INK_GRAY_PAPER); /* 邻像素不受影响 */
    ink_canvas_set_px(&c, -1, 0, 5u);
    ink_canvas_set_px(&c, 128, 0, 5u);
    ink_canvas_set_px(&c, 0, 32, 5u);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 0, 0), INK_GRAY_PAPER);
    r = ink_rect_make(120, 28, 20, 20); /* 右下越界 → 裁剪到 (120,28,8,4) */
    ink_canvas_fill_rect(&c, &r, 0u);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 127, 31), 0);
    INK_CHECK_EQ(ink_canvas_get_px(&c, 119, 31), INK_GRAY_PAPER);
    INK_TEST_END();

    INK_TEST_BEGIN("canvas: 脏矩形合并与越界裁剪");
    ink_canvas_dirty_clear(&c);
    r = ink_rect_make(0, 0, 10, 10);
    ink_canvas_mark_dirty(&c, &r);
    r = ink_rect_make(10, 0, 10, 10); /* 贴边 → 合并 */
    ink_canvas_mark_dirty(&c, &r);
    INK_CHECK_EQ(ink_canvas_dirty_count(&c), 1);
    INK_CHECK_EQ(ink_canvas_dirty_get(&c, 0)->w, 20);
    r = ink_rect_make(40, 20, 10, 10); /* 不相邻 → 独立 */
    ink_canvas_mark_dirty(&c, &r);
    INK_CHECK_EQ(ink_canvas_dirty_count(&c), 2);
    INK_CHECK_EQ(ink_canvas_dirty_bounds(&c).w, 50);

    ink_canvas_dirty_clear(&c);
    r = ink_rect_make(-5, -5, 20, 20);
    ink_canvas_mark_dirty(&c, &r);
    INK_CHECK_EQ(ink_canvas_dirty_get(&c, 0)->x, 0);
    INK_CHECK_EQ(ink_canvas_dirty_get(&c, 0)->y, 0);
    INK_CHECK_EQ(ink_canvas_dirty_get(&c, 0)->w, 15);
    INK_CHECK_EQ(ink_canvas_dirty_get(&c, 0)->h, 15);

    /* 完全落在画布外的矩形必须被丢弃（裁剪后为空），不能占槽位。 */
    r = ink_rect_make(200, 200, 10, 10);
    ink_canvas_mark_dirty(&c, &r);
    INK_CHECK_EQ(ink_canvas_dirty_count(&c), 1);

    /* 槽位满 8 个时并入最后一个，绝不丢弃脏区（丢脏区 = 永久残影）。 */
    ink_canvas_dirty_clear(&c);
    for (i = 0; i < 12u; ++i) {
        r = ink_rect_make((int16_t)(i * 10), 0, 2, 2);
        ink_canvas_mark_dirty(&c, &r);
    }
    INK_CHECK_EQ(ink_canvas_dirty_count(&c), INK_CANVAS_MAX_DIRTY);
    INK_CHECK_EQ(ink_canvas_dirty_bounds(&c).w, 112);
    INK_TEST_END();
}

/* ---- 电源状态机 ---- */

void ink_test_run_power(void)
{
    ink_pm_ctx_t ctx;
    ink_pm_cfg_t cfg;
    uint32_t addr = 0u;
    uint32_t mask = 0u;

    INK_TEST_BEGIN("power: 超时阶梯 ACTIVE→LIGHT→DEEP→STANDBY");
    ink_pm_cfg_default(&cfg);
    ink_pm_init(&ctx, &cfg);
    INK_CHECK_EQ(ctx.state, INK_PM_ACTIVE);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 1999u), INK_PM_ACTIVE);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 1u), INK_PM_LIGHT);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 29999u), INK_PM_LIGHT);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 1u), INK_PM_DEEP);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 119999u), INK_PM_DEEP);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 1u), INK_PM_STANDBY);
    INK_CHECK(ctx.entered_low_power);
    /* hibernate 默认关：永远停在 STANDBY。 */
    INK_CHECK_EQ(ink_pm_tick(&ctx, 3600000u), INK_PM_STANDBY);
    INK_TEST_END();

    INK_TEST_BEGIN("power: 设备投票把下限抬到 LIGHT");
    ink_pm_init(&ctx, &cfg);
    ink_pm_vote(&ctx, INK_PM_VOTE_RENDER, true);
    INK_CHECK_EQ(ink_pm_votes(&ctx), INK_PM_VOTE_RENDER);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 100000u), INK_PM_ACTIVE);
    ink_pm_vote(&ctx, INK_PM_VOTE_RENDER, false);
    INK_CHECK_EQ(ink_pm_votes(&ctx), 0);
    ink_pm_init(&ctx, &cfg);
    (void)ink_pm_tick(&ctx, 2000u);
    (void)ink_pm_tick(&ctx, 30000u);
    INK_CHECK_EQ(ctx.state, INK_PM_DEEP);
    ink_pm_vote(&ctx, INK_PM_VOTE_EPD, true);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 1u), INK_PM_LIGHT);
    INK_TEST_END();

    INK_TEST_BEGIN("power: standby 下触摸无法唤醒（硬件事实）");
    INK_CHECK(!ink_pm_can_wake(INK_PM_STANDBY, INK_PM_EV_WAKE_TOUCH));
    INK_CHECK(ink_pm_can_wake(INK_PM_STANDBY, INK_PM_EV_WAKE_HALL));
    INK_CHECK(ink_pm_can_wake(INK_PM_STANDBY, INK_PM_EV_WAKE_KEY));
    INK_CHECK(ink_pm_can_wake(INK_PM_STANDBY, INK_PM_EV_WAKE_RTC));
    INK_CHECK(ink_pm_can_wake(INK_PM_STANDBY, INK_PM_EV_WAKE_BLE));
    INK_CHECK(ink_pm_can_wake(INK_PM_DEEP, INK_PM_EV_WAKE_TOUCH));
    INK_CHECK(ink_pm_can_wake(INK_PM_LIGHT, INK_PM_EV_WAKE_TOUCH));
    INK_CHECK(!ink_pm_can_wake(INK_PM_HIBERNATE, INK_PM_EV_WAKE_TOUCH));
    ink_pm_init(&ctx, &cfg);
    ctx.state = INK_PM_STANDBY;
    INK_CHECK_EQ(ink_pm_on_event(&ctx, INK_PM_EV_WAKE_TOUCH), INK_ERR_WAKE_UNSUPPORTED);
    INK_CHECK_EQ(ctx.state, INK_PM_STANDBY); /* 状态没有被偷偷改掉 */
    INK_CHECK_EQ(ink_pm_on_event(&ctx, INK_PM_EV_WAKE_HALL), INK_OK);
    INK_CHECK_EQ(ctx.state, INK_PM_ACTIVE);
    /* AON 映射：触摸（PA26）不在 0-20 内，必然失败。 */
    INK_CHECK_EQ(ink_pm_aon_map(INK_AON_SRC_TOUCH, &addr, &mask), INK_ERR_WAKE_UNSUPPORTED);
    INK_CHECK_EQ(ink_pm_aon_map(INK_AON_SRC_HALL, &addr, &mask), INK_OK);
    INK_CHECK_EQ(addr, (int64_t)INK_HW_PMU_AON_WAKE_REG0);
    INK_CHECK_EQ(mask, 2);
    INK_TEST_END();

    INK_TEST_BEGIN("power: 触摸唤醒开关开启时停在 DEEP");
    ink_pm_cfg_default(&cfg);
    cfg.touch_wake = true;
    ink_pm_init(&ctx, &cfg);
    (void)ink_pm_tick(&ctx, 2000u);
    (void)ink_pm_tick(&ctx, 30000u);
    INK_CHECK_EQ(ctx.state, INK_PM_DEEP);
    INK_CHECK_EQ(ink_pm_tick(&ctx, 600000u), INK_PM_DEEP);
    INK_CHECK_EQ(ink_pm_on_event(&ctx, INK_PM_EV_WAKE_TOUCH), INK_OK); /* 深睡下触摸可用 */
    INK_TEST_END();
}

/* ---- 电池 ---- */

void ink_test_run_battery(void)
{
    uint32_t i;

    INK_TEST_BEGIN("battery: 曲线端点与插值单调性");
    INK_CHECK_EQ(ink_batt_percent_from_mv(INK_BATT_MV_FULL), 100);
    INK_CHECK_EQ(ink_batt_percent_from_mv(INK_BATT_MV_EMPTY), 0);
    INK_CHECK_EQ(ink_batt_percent_x10_from_mv(INK_BATT_MV_FULL), 1000);
    INK_CHECK_EQ(ink_batt_percent_x10_from_mv(INK_BATT_MV_EMPTY), 0);
    INK_CHECK_EQ(ink_batt_percent_from_mv(0u), 0); /* 表外钳位 */
    INK_CHECK_EQ(ink_batt_percent_from_mv(5000u), 100);
    INK_CHECK_EQ(ink_batt_mv_from_percent(100u), INK_BATT_MV_FULL);
    INK_CHECK_EQ(ink_batt_mv_from_percent(0u), INK_BATT_MV_EMPTY);
    INK_CHECK_EQ(ink_batt_mv_from_percent(200u), INK_BATT_MV_FULL);
    {
        bool mono = true;
        uint16_t prev = 0u;
        for (i = INK_BATT_MV_EMPTY; i <= INK_BATT_MV_FULL; ++i) {
            uint16_t p = ink_batt_percent_x10_from_mv((uint16_t)i);
            if (p < prev) {
                mono = false;
            }
            prev = p;
        }
        INK_CHECK(mono);
    }
    INK_TEST_END();

    INK_TEST_BEGIN("battery: 阈值滞回");
    INK_CHECK_EQ(ink_batt_level(4000u, INK_BATT_NORMAL), INK_BATT_NORMAL);
    INK_CHECK_EQ(ink_batt_level(INK_BATT_MV_LOW, INK_BATT_NORMAL), INK_BATT_LOW);
    /* 已在 LOW：必须涨到 3655+80 才回 NORMAL，否则警告会每隔几秒弹一次。 */
    INK_CHECK_EQ(ink_batt_level((uint16_t)(INK_BATT_MV_LOW + INK_BATT_LOW_HYST_MV - 1u),
                                INK_BATT_LOW),
                 INK_BATT_LOW);
    INK_CHECK_EQ(ink_batt_level((uint16_t)(INK_BATT_MV_LOW + INK_BATT_LOW_HYST_MV), INK_BATT_LOW),
                 INK_BATT_NORMAL);
    INK_CHECK_EQ(ink_batt_level(INK_BATT_MV_SHUTDOWN, INK_BATT_NORMAL), INK_BATT_SHUTDOWN);
    INK_CHECK_EQ(ink_batt_level((uint16_t)(INK_BATT_MV_SHUTDOWN + INK_BATT_SHUTDOWN_HYST_MV - 1u),
                                INK_BATT_SHUTDOWN),
                 INK_BATT_SHUTDOWN);
    INK_CHECK_EQ(ink_batt_level((uint16_t)(INK_BATT_MV_SHUTDOWN + INK_BATT_SHUTDOWN_HYST_MV),
                                INK_BATT_SHUTDOWN),
                 INK_BATT_LOW);
    INK_TEST_END();
}

/* ---- 前光 ---- */

void ink_test_run_frontlight(void)
{
    uint8_t cold = 0u;
    uint8_t warm = 0u;
    uint8_t prev = 0u;
    uint8_t b;
    bool mono = true;

    INK_TEST_BEGIN("frontlight: 亮度 0 输出 0 / 色温两端全暖全冷");
    ink_bl_map(0u, 50u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_GAMMA, &cold, &warm);
    INK_CHECK_EQ(cold, 0);
    INK_CHECK_EQ(warm, 0);
    ink_bl_map(100u, 100u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_GAMMA, &cold, &warm);
    INK_CHECK_EQ(cold, 255); /* ct=100 全冷 */
    INK_CHECK_EQ(warm, 0);
    ink_bl_map(100u, 0u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_GAMMA, &cold, &warm);
    INK_CHECK_EQ(cold, 0);
    INK_CHECK_EQ(warm, 255); /* ct=0 全暖 */
    ink_bl_map(100u, 50u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_GAMMA, &cold, &warm);
    INK_CHECK_EQ(cold, 128);
    INK_CHECK_EQ(warm, 128);
    /* 越界输入必须钳位，不能让寄存器写爆。 */
    ink_bl_map(200u, 200u, 0u, (uint8_t)INK_BL_CURVE_GAMMA, &cold, &warm);
    INK_CHECK_EQ(cold, 255);
    INK_CHECK_EQ(warm, 0);
    INK_TEST_END();

    INK_TEST_BEGIN("frontlight: gamma 曲线单调 + 线性/抛物线两档");
    /* gamma 0.6：亮度从 0 到 100 必须单调不减（曲线细节由 Q16 定点幂决定，
     * 见 README「已知限制」里关于 ink_pow_q16 精度的说明）。 */
    for (b = 0u; b <= 100u; ++b) {
        ink_bl_map(b, 100u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_GAMMA, &cold, &warm);
        if (cold < prev) {
            mono = false;
        }
        prev = cold;
    }
    INK_CHECK(mono);
    INK_CHECK_EQ(prev, 255);
    ink_bl_map(50u, 100u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_LINEAR, &cold, &warm);
    INK_CHECK(cold >= 127);
    INK_CHECK(cold <= 129);
    ink_bl_map(50u, 100u, INK_BL_GAMMA_DEFAULT_TENTHS, (uint8_t)INK_BL_CURVE_PARABOLA, &cold,
               &warm);
    INK_CHECK(cold > 0u);
    INK_CHECK(cold < 255u);
    INK_CHECK_EQ(ink_pow_q16(0u, 0x9999u), 0u);
    INK_CHECK_EQ(ink_pow_q16(0x10000u, 0x9999u), 0x10000u); /* 1^γ = 1 */
    INK_CHECK_EQ(ink_pow_q16(0x10000u, 0u), 0x10000u);      /* x^0 = 1 */
    /* 关键回归：0.5^0.6 ≈ 0.6598（Q16 ≈ 43238）。
     * 早期把指数当整数处理的实现会算出 x^1.19 ≈ 0.438（Q16 ≈ 28700），
     * 亮度 < 100 时曲线完全不成立。 */
    {
        uint32_t v = ink_pow_q16(0x8000u, 0x9999u);
        INK_CHECK(v > 42000u);
        INK_CHECK(v < 44500u);
    }
    INK_TEST_END();
}

/* ---- 安全 ---- */

void ink_test_run_sec(void)
{
    char out[64];
    uint8_t pub[INK_OTA_PUBKEY_BYTES];
    uint8_t sig[INK_OTA_SIG_BYTES];

    INK_TEST_BEGIN("sec: 路径安全（拒绝 .. / 绝对路径 / 盘符 / 控制字符）");
    INK_CHECK(!ink_path_is_safe("user/../etc/passwd"));
    INK_CHECK(!ink_path_is_safe(".."));
    INK_CHECK(!ink_path_is_safe("a/b/../../c"));
    INK_CHECK(!ink_path_is_safe("C:/windows"));
    INK_CHECK(!ink_path_is_safe("a\\b"));
    INK_CHECK(!ink_path_is_safe(""));
    INK_CHECK(!ink_path_is_safe(NULL));
    INK_CHECK(ink_path_is_safe("user/books/a.txt"));
    INK_CHECK_EQ(ink_path_join_safe("user/books", "a.txt", out, sizeof(out)), INK_OK);
    INK_CHECK(ink_str_eq(out, "user/books/a.txt"));
    INK_CHECK_EQ(ink_path_join_safe("user/books/", "a.txt", out, sizeof(out)), INK_OK);
    INK_CHECK(ink_str_eq(out, "user/books/a.txt"));
    INK_CHECK_EQ(ink_path_join_safe("user/books", "../etc/passwd", out, sizeof(out)),
                 INK_ERR_PATH);
    INK_CHECK_EQ(ink_path_join_safe("user/books", "/abs/path", out, sizeof(out)), INK_ERR_PATH);
    INK_CHECK_EQ(ink_path_join_safe("user/books", "a.txt", out, 8u), INK_ERR_OVERFLOW);
    INK_TEST_END();

    INK_TEST_BEGIN("sec: 防回滚只拒绝更旧的包（相等放行）");
    INK_CHECK_EQ(ink_sec_rollback_check(1u, 2u), INK_ERR_ROLLBACK);
    INK_CHECK_EQ(ink_sec_rollback_check(2u, 2u), INK_OK); /* 同版本重刷必须允许 */
    INK_CHECK_EQ(ink_sec_rollback_check(3u, 2u), INK_OK);
    INK_CHECK_EQ(ink_ota_check_rollback(1u, 5u), INK_ERR_ROLLBACK);
    INK_CHECK_EQ(ink_ota_check_rollback(5u, 5u), INK_OK);
    INK_CHECK_EQ(ink_ota_check_rollback(6u, 5u), INK_OK);
    INK_TEST_END();

    INK_TEST_BEGIN("sec: OTA 分区白名单 + 未烧录公钥一律拒绝");
    INK_CHECK(ink_ota_part_allowed((uint32_t)INK_PART_FTABLE));
    INK_CHECK(ink_ota_part_allowed((uint32_t)INK_PART_APP_A));
    INK_CHECK(ink_ota_part_allowed((uint32_t)INK_PART_APP_B));
    INK_CHECK(ink_ota_part_allowed((uint32_t)INK_PART_SYSRES_B));
    INK_CHECK(!ink_ota_part_allowed((uint32_t)INK_PART_USER));
    INK_CHECK(!ink_ota_part_allowed((uint32_t)INK_PART_NVM));
    INK_CHECK(!ink_ota_part_allowed((uint32_t)INK_PART_RESERVED));
    INK_CHECK(!ink_ota_part_allowed(0u));
    INK_CHECK(!ink_ota_part_allowed(99u));
    /* A/B 永远写非活动槽。 */
    INK_CHECK_EQ(ink_ota_target_slot(INK_PART_APP_A), INK_PART_APP_B);
    INK_CHECK_EQ(ink_ota_target_slot(INK_PART_APP_B), INK_PART_APP_A);
    INK_CHECK_EQ(ink_ota_target_sysres(INK_PART_SYSRES_A), INK_PART_SYSRES_B);

    ink_sec_host_set_pubkey(false);
    INK_CHECK(!ink_sec_pubkey_present());
    INK_CHECK_EQ(ink_sec_get_pubkey(pub), INK_ERR_NOT_FOUND);
    ink_mem_set(sig, 0, sizeof(sig));
    INK_CHECK_EQ(ink_sec_ecdsa_verify((const uint8_t *)"x", 1u, sig, pub), INK_ERR_SIGNATURE);
    INK_TEST_END();
}
