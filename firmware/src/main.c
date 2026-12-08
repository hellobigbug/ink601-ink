/* main.c —— 启动编排 + 主循环
 *
 * 启动顺序是刻意的（ADR-13 / ADR-07）：
 *   HAL → 事件队列 → 驱动 → 文件系统 → NVM → 波形 → EPD → 帧缓冲 →
 *   残影表 → 电源状态机 → 场景栈 → 应用表 → 主循环
 * 「NVM 在 EPD 之前」是因为刷新阈值、前光、语言都要从 NVM 读；
 * 「波形在 EPD 之前」是因为没有合法波形就不该给面板上电 ——
 * 用兜底波形把屏刷花比不刷更难恢复。
 *
 * 主循环单轮：输入事件 → 场景输入 → tick → 渲染 → 刷新决策 → 提交 EPD → 电源 tick。
 * 电源 tick 放在最后：渲染与送显期间靠 INK_PM_VOTE_RENDER 投票抬住 LIGHT，
 * 送完再让它有机会睡下去。
 */
#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/ink_version.h"
#include "ink601/ink_log.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/drv/ink_drv_battery.h"
#include "ink601/drv/ink_drv_charger.h"
#include "ink601/drv/ink_drv_epd.h"
#include "ink601/drv/ink_drv_frontlight.h"
#include "ink601/drv/ink_drv_misc.h"
#include "ink601/drv/ink_drv_touch.h"
#include "ink601/svc/ink_svc_canvas.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_event.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_input.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_power.h"
#include "ink601/svc/ink_svc_refresh.h"
#include "ink601/svc/ink_svc_waveform.h"
#include "ink601/app/ink_app.h"
#include "ink601/app/ink_app_settings.h"

/* 应用层扩展入口：ink_app.h / ink_app_settings.h 是上一阶段定稿的头文件，
 * 这两个入口没有进头文件，理由与调用方见 README「已知限制」。 */
uint8_t ink_app_take_refresh_hints(void);
ink_err_t ink_settings_load_ghost(ink_ghost_t *g);

#define INK_HOST_SMOKE_FRAMES 8u
/* 画布逻辑尺寸是可视区 758×1024，行步进 758 px = 379 B/行；
 * 缓冲按物理 1032 行分配（INK_FB_BYTES = 391,128 B）。多出的 8 行是驱动哑行，
 * 画布寻址不会触及，但送显时整帧一起送出。 */
#define INK_FB_ALLOC_BYTES INK_FB_BYTES
#define INK_WAVE_DEMO_BYTES                                                                  \
    (INK_WAVE_HEADER_BYTES + (INK_WAVE_ZONE_COUNT * INK_WAVE_ZONE_ENTRY_BYTES) +             \
     (INK_WAVE_ZONE_COUNT * 2u * INK_WAVE_FRAME_BYTES))

typedef struct {
    ink_canvas_t canvas;
    uint8_t *fb;
    ink_ghost_t *ghost;
    ink_wave_t wave;
    bool wave_ok;
    ink_pm_ctx_t pm;
    ink_app_ctx_t app;
    bool first_frame;
    uint32_t refreshes;
} ink_boot_t;

static ink_boot_t s_boot;

#if defined(INK_HOST)
static uint8_t s_demo_wave[INK_WAVE_DEMO_BYTES];

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* 主机侧没有 sysres 分区，用一份合成波形把「解析 → 温区选择 → 送显」整条链跑通。
 * 每温区 1 帧全刷 + 1 帧局刷，CRC 按解析器的口径逐温区回填。 */
static void build_demo_wave(void)
{
    uint8_t *p = s_demo_wave;
    uint8_t *ztab = p + INK_WAVE_HEADER_BYTES;
    uint8_t *data = ztab + (INK_WAVE_ZONE_COUNT * INK_WAVE_ZONE_ENTRY_BYTES);
    uint32_t i;
    uint32_t j;

    put_u32(p + 0u, INK_WAVE_MAGIC);
    p[4] = INK_WAVE_VERSION;
    p[5] = INK_WAVE_ZONE_COUNT;
    p[6] = INK_WAVE_DRV_FULL;
    p[7] = INK_WAVE_DRV_PARTIAL;
    put_u32(p + 8u, INK_WAVE_FRAME_BYTES);
    put_u32(p + 12u, 1u);
    put_u32(p + 16u, 1u);
    put_u32(p + 20u, (uint32_t)(data - p));

    for (i = 0; i < INK_WAVE_ZONE_COUNT; ++i) {
        uint8_t *e = ztab + (i * INK_WAVE_ZONE_ENTRY_BYTES);
        uint8_t *full = data + ((i * 2u) * INK_WAVE_FRAME_BYTES);
        uint8_t *part = data + (((i * 2u) + 1u) * INK_WAVE_FRAME_BYTES);

        for (j = 0; j < INK_WAVE_FRAME_BYTES; ++j) {
            full[j] = (uint8_t)((i * 37u) + j);
            part[j] = (uint8_t)((i * 11u) ^ j);
        }
        put_u16(e + 0u, (uint16_t)g_ink_wave_zone_min[i]);
        put_u16(e + 2u, (uint16_t)g_ink_wave_zone_max[i]);
        put_u16(e + 4u, (uint16_t)(i * 2u));
        put_u16(e + 6u, (uint16_t)((i * 2u) + 1u));
        e[8] = 1u;
        e[9] = 1u;
        e[10] = INK_WAVE_DRV_FULL;
        e[11] = INK_WAVE_DRV_PARTIAL;
        put_u32(e + 12u, ink_crc32(full, INK_WAVE_FRAME_BYTES));
    }
}
#endif /* INK_HOST */

static void pm_cfg_from_nvm(ink_pm_cfg_t *cfg)
{
    ink_settings_t s;

    ink_pm_cfg_default(cfg);
    if (ink_settings_load(&s) != INK_OK) {
        return; /* 首次上电：默认值就是契约里的阶梯 */
    }
    cfg->t_light_ms = s.pm_light_ms;
    cfg->t_deep_ms = s.pm_deep_ms;
    cfg->t_standby_ms = s.pm_standby_ms;
    cfg->touch_wake = (s.touch_wake != 0u);
}

static ink_err_t boot(void)
{
    ink_pm_cfg_t pm_cfg;
    ink_settings_t set;
    uint16_t mv = 0u;
    int16_t temp = 25;
    ink_err_t err;

    ink_mem_set(&s_boot, 0, sizeof(s_boot));
    ink_hal_init();
    ink_evq_init(&g_ink_evq);
    ink_renderq_init(&g_ink_renderq);
    ink_jobq_init(&g_ink_jobq);

    (void)ink_misc_init();
    (void)ink_touch_init();
    (void)ink_bl_init();
    (void)ink_batt_init();
    (void)ink_chg_init();
    ink_input_init();

    err = ink_fs_mount();
    if (err != INK_OK) {
        return err; /* 文件系统挂不上就没法读设置与书籍，直接失败比半残运行好 */
    }
    (void)ink_nvm_load(); /* 读不到就走默认值，不阻断启动 */

    /* 波形必须在 EPD 上电之前就绪。 */
#if defined(INK_HOST)
    build_demo_wave();
    s_boot.wave_ok = (ink_wave_parse(s_demo_wave, sizeof(s_demo_wave), &s_boot.wave) == INK_OK);
#else
    /* 目标：从 sysres 分区读波形 bin（sysres 槽下的 waveform 目录）。骨架阶段没有
     * NAND 驱动，这里留 false；真机上没有合法波形时 commit 直接返回 INK_ERR_STATE。 */
    s_boot.wave_ok = false;
#endif

    if (ink_epd_init() != INK_OK) {
        return INK_ERR_IO;
    }
    (void)ink_epd_set_vcom(INK_HW_PANEL_VCOM_MV);
    (void)ink_epd_read_temp(&temp);

    /* 帧缓冲：391128 B × 2（front 送显 / back 绘制），放 PSRAM（ADR-16）。 */
    s_boot.fb = (uint8_t *)ink_hal_psram_alloc(INK_FB_ALLOC_BYTES);
    if (s_boot.fb == NULL) {
        return INK_ERR_NOMEM;
    }
    err = ink_canvas_init(&s_boot.canvas, s_boot.fb, INK_HW_PANEL_VISIBLE_W,
                          INK_HW_PANEL_VISIBLE_H, INK_HW_PANEL_STRIDE_PX);
    if (err != INK_OK) {
        return err;
    }
    ink_canvas_clear(&s_boot.canvas, INK_GRAY_PAPER);

    /* 残影分区表 12160 B，契约要求放 PSRAM。 */
    s_boot.ghost = (ink_ghost_t *)ink_hal_psram_alloc(sizeof(ink_ghost_t));
    if (s_boot.ghost == NULL) {
        return INK_ERR_NOMEM;
    }
    (void)ink_settings_load_ghost(s_boot.ghost);

    pm_cfg_from_nvm(&pm_cfg);
    ink_pm_init(&s_boot.pm, &pm_cfg);

    ink_app_ctx_init(&s_boot.app);
    if (ink_settings_load(&set) == INK_OK) {
        s_boot.app.night_mode = (set.night_mode != 0u);
        (void)ink_bl_apply(&set.bl);
    }
    (void)ink_batt_sample(&mv);
    INK_LOGI("%s %s boot: batt=%u mV temp=%d wave=%d\n", INK_FW_CODE, INK_FW_VERSION_STR,
             (unsigned)mv, (int)temp, (int)s_boot.wave_ok);

    s_boot.first_frame = true;
    /* ADR-17：开机 / 返回根场景先到首页，而不是直接进书架。 */
    return ink_app_launch(&s_boot.app, "home");
}

/* 把脏区按决策结果提交给 EPD。区域全刷要送两次：
 * 脏区走表 A、其余走表 B（ADR-04），驱动一次只能给一个矩形一套帧序列。 */
static ink_err_t commit(const ink_rect_t *dirty, ink_refresh_mode_t mode, int16_t temp_c)
{
    const uint8_t *frames_a = NULL;
    const uint8_t *frames_b = NULL;
    uint8_t cnt_a = 0u;
    uint8_t cnt_b = 0u;
    ink_rect_t full = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);
    ink_err_t err;

    if (!s_boot.wave_ok) {
        return INK_ERR_STATE;
    }
    err = ink_wave_get_frames(&s_boot.wave, temp_c, true, &frames_a, &cnt_a);
    if (err != INK_OK) {
        return err; /* 温度越界：没有兜底档，宁可不刷也不刷花 */
    }
    err = ink_wave_get_frames(&s_boot.wave, temp_c, false, &frames_b, &cnt_b);
    if (err != INK_OK) {
        return err;
    }
    /* 送显前必须 clean dcache：帧缓冲在 PSRAM，DMA 读到的是缓存里的旧帧 ——
     * 与字形缓存「雪花」是同一条教训（ADR-06）。 */
    ink_hal_dcache_clean(s_boot.fb, INK_FB_ALLOC_BYTES);

    switch (mode) {
    case INK_REFRESH_FULL:
        return ink_epd_send(s_boot.fb, &full, frames_a, cnt_a, INK_WAVE_DRV_FULL);
    case INK_REFRESH_REGION_FULL:
        err = ink_epd_send(s_boot.fb, dirty, frames_a, cnt_a, INK_WAVE_DRV_FULL);
        if (err != INK_OK) {
            return err;
        }
        return ink_epd_send(s_boot.fb, &full, frames_b, cnt_b, INK_WAVE_DRV_PARTIAL);
    case INK_REFRESH_PARTIAL:
    default:
        return ink_epd_send(s_boot.fb, dirty, frames_b, cnt_b, INK_WAVE_DRV_PARTIAL);
    }
}

static void loop_once(uint32_t dt_ms)
{
    ink_input_t ev;
    ink_rect_t dirty;
    ink_refresh_req_t req;
    ink_refresh_mode_t mode;
    int16_t temp = 25;
    ink_rect_t full = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);

    ink_input_poll();
    while (ink_input_pop(&ev) == INK_OK) {
        (void)ink_pm_on_event(&s_boot.pm, INK_PM_EV_INPUT);
        /* 电源键长按 = 手动全刷（可配，默认关）：这是 ADR-21 的第二个入口。
         * 放在事件分发之前，是因为长按不该被当前场景当成普通输入吃掉。 */
        if ((ev.type == INK_EV_KEY_POWER_LONG) && ink_settings_power_long_full()) {
            ink_settings_manual_full();
        }
        ink_scene_dispatch_input(&s_boot.app.scenes, &ev);
    }
    ink_scene_tick(&s_boot.app.scenes, dt_ms);

    /* OTA / 传书期间禁止低功耗：睡过去等于让用户重传。 */
    ink_pm_vote(&s_boot.pm, INK_PM_VOTE_SVC,
                (s_boot.app.app != NULL) &&
                    ((s_boot.app.app->flags & INK_APP_FLAG_NO_SLEEP) != 0u));

    /* ADR-21 手动全刷：**省去重复绘制** —— 不跑场景渲染，直接把当前帧缓冲
     * 整屏送显。再画一遍只会把残影原样画回来，白白多一次全刷时间。
     * 必须放在 dirty 检查之前：手动全刷的语义就是「即使画面没变也要刷」。 */
    if (ink_refresh_manual_full_take()) {
        (void)ink_epd_read_temp(&temp);
        ink_pm_vote(&s_boot.pm, INK_PM_VOTE_RENDER, true);
        ink_pm_vote(&s_boot.pm, INK_PM_VOTE_EPD, true);
        ink_ghost_note_full(s_boot.ghost);
        if (commit(&full, INK_REFRESH_FULL, temp) == INK_OK) {
            s_boot.refreshes++;
        }
        ink_pm_vote(&s_boot.pm, INK_PM_VOTE_EPD, false);
        ink_pm_vote(&s_boot.pm, INK_PM_VOTE_RENDER, false);
        (void)ink_pm_tick(&s_boot.pm, dt_ms);
        return;
    }

    if (!ink_scene_is_dirty(&s_boot.app.scenes)) {
        (void)ink_pm_tick(&s_boot.pm, dt_ms);
        return;
    }

    ink_pm_vote(&s_boot.pm, INK_PM_VOTE_RENDER, true);
    ink_canvas_dirty_clear(&s_boot.canvas);
    ink_scene_render(&s_boot.app.scenes, &s_boot.canvas);
    dirty = ink_canvas_dirty_bounds(&s_boot.canvas);
    if (ink_rect_is_empty(&dirty)) {
        dirty = ink_scene_dirty_rect(&s_boot.app.scenes);
    }
    ink_scene_clear_dirty(&s_boot.app.scenes);

    (void)ink_epd_read_temp(&temp);
    req.hints = ink_app_take_refresh_hints();
    if (s_boot.first_frame) {
        /* 唤醒首帧必须整屏全刷：上一次断电前的图像还在面板上。 */
        req.hints = (uint8_t)(req.hints | INK_HINT_WAKE_FIRST);
        s_boot.first_frame = false;
    }
    req.temp_c = temp;
    req.g_full = s_boot.ghost->g_full;
    req.g_mean = s_boot.ghost->g_mean;
    req.n_full = s_boot.ghost->n_full;
    mode = ink_ghost_apply(s_boot.ghost, &dirty, &req);

    ink_pm_vote(&s_boot.pm, INK_PM_VOTE_EPD, true);
    if (commit(&dirty, mode, temp) == INK_OK) {
        s_boot.refreshes++;
        if (mode == INK_REFRESH_PARTIAL) {
            /* 局刷后累加残影：真实灰度变化量要靠对比前后帧，
             * 骨架阶段用「整块统一变化量」近似（偏保守，方向是更早全刷）。 */
            ink_ghost_accumulate_uniform(s_boot.ghost, &dirty, 24u,
                                         ink_ghost_k_temp_x10(temp));
        }
    }
    ink_pm_vote(&s_boot.pm, INK_PM_VOTE_EPD, false);
    ink_pm_vote(&s_boot.pm, INK_PM_VOTE_RENDER, false);
    ink_ghost_note_page(s_boot.ghost);
    (void)ink_pm_tick(&s_boot.pm, dt_ms);
}

int ink_main(void)
{
    ink_err_t err = boot();

    if (err != INK_OK) {
        INK_LOGE("boot failed: %s\n", ink_err_str(err));
        return -1;
    }
#if defined(INK_HOST)
    {
        /* 冒烟：注入一次点击，让「输入队列 → 场景输入 → 渲染 → 刷新决策 → 送显」
         * 整条链真的跑一遍，而不是只启动不跑。 */
        ink_gesture_t g;
        g.x0 = 100;
        g.y0 = 200;
        g.x1 = 100;
        g.y1 = 200;
        g.dt_ms = 50u;
        ink_input_host_inject(&g);
    }
    {
        uint32_t i;
        for (i = 0; i < INK_HOST_SMOKE_FRAMES; ++i) {
            loop_once(INK_GUI_FRAME_BUDGET_MS);
        }
    }
    INK_LOGI("smoke ok: refreshes=%u lcdc=%u\n", (unsigned)s_boot.refreshes,
             (unsigned)ink_hal_host_lcdc_send_count());
    return (s_boot.refreshes > 0u) ? 0 : -1;
#else
    for (;;) {
        loop_once(INK_GUI_FRAME_BUDGET_MS);
    }
#endif
}

#if defined(INK_TARGET_SF32)
int main(void)
{
    /* 目标上 ink_main 不返回；启动失败时它自己已经停在错误分支，
     * 这里只保证「返回」这件事永远不会发生（否则会跳回 BootROM）。 */
    (void)ink_main();
    for (;;) {
    }
}
#elif defined(INK_HOST_MAIN)
/* 主机独立冒烟程序入口。单元测试构建（tests/test_main.c）自带 main，
 * 所以只有显式定义 INK_HOST_MAIN 时才生成这里的 main，避免重复符号。 */
int main(void)
{
    return (ink_main() == 0) ? 0 : 1;
}
#endif
