/* app_settings.c —— 设置（ADR-08 / ADR-09 / ADR-11 / ADR-07 的用户可见项）
 *
 * 设置全部落在 NVM KV 里，改完立即生效，不重启。原厂切语言要「写 NVM → 重启」，10 s 起步；
 * 这里改成热切换 + 一次全刷（ADR-11），代价是要在切换时主动抬 INK_HINT_LANGUAGE。
 * 关于「触摸唤醒」：PA26 不在 AON 唤醒源 0–20 内，PM_STANDBY 下触摸物理上无法唤醒。
 * 所以这个开关的语义不是「让 standby 支持触摸」，而是「超时后停在 PM_DEEP
 * 而不是 PM_STANDBY」——用更高的深睡电流换触摸可用。
 */
#include "ink601/app/ink_app_settings.h"
#include "ink601/svc/ink_svc_refresh.h"
#include "ink601/ui/ink_ui_widget.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/ink_log.h"

/* 应用层扩展入口（未进头文件，理由见 app_table.c 顶部与 README「已知限制」）。 */
void ink_app_raise_refresh_hint(uint8_t hint);
ink_err_t ink_settings_load_ghost(ink_ghost_t *g);
ink_err_t ink_settings_save_ghost(const ink_ghost_t *g);

#define SET_ID_BASE 0x0200u
#define SET_ROW_Y0 96
#define SET_ROW_H 72
#define SET_ROW_STEP 80

static ink_scene_t s_settings_scene;
static ink_settings_t s_set;
/* 当前选中项：选中项的副标题要显示硬件限制说明（尤其「触摸唤醒」）。 */
static uint8_t s_cursor;

void ink_settings_default(ink_settings_t *s)
{
    if (s == NULL) {
        return;
    }
    ink_mem_set(s, 0, sizeof(*s));
    s->font_size = 24u;
    s->line_height = 36u;
    s->margin = (uint16_t)INK_UI_MARGIN_DEFAULT;
    s->justify = 1u;
    s->night_mode = 0u;
    s->auto_page_ms = 0u;
    s->language = 0u;
    s->bl.cold = 0u;
    s->bl.warm = 0u;
    s->bl.bright = 0u;
    s->bl.ct = 50u;
    s->bl.gamma_tenths = INK_BL_GAMMA_DEFAULT_TENTHS;
    s->bl.curve = (uint8_t)INK_BL_CURVE_GAMMA;
    s->bl.enabled = false;
    s->touch_wake = 0u;
    s->pm_light_ms = INK_PM_T_LIGHT_MS;
    s->pm_deep_ms = INK_PM_T_DEEP_MS;
    s->pm_standby_ms = INK_PM_T_STANDBY_MS;
}

static void kv_put(uint16_t key, const void *val, uint16_t len)
{
    (void)ink_nvm_set(key, val, len);
}

static bool kv_get(uint16_t key, void *out, uint16_t cap, uint16_t *out_len)
{
    return ink_nvm_get(key, out, cap, out_len) == INK_OK;
}

ink_err_t ink_settings_save(const ink_settings_t *s)
{
    uint8_t cold;
    uint8_t warm;

    if (s == NULL) {
        return INK_ERR_ARG;
    }
    kv_put(INK_KV_FONT_SIZE, &s->font_size, (uint16_t)sizeof(s->font_size));
    kv_put(INK_KV_LINE_HEIGHT, &s->line_height, (uint16_t)sizeof(s->line_height));
    kv_put(INK_KV_MARGIN, &s->margin, (uint16_t)sizeof(s->margin));
    kv_put(INK_KV_JUSTIFY, &s->justify, 1u);
    kv_put(INK_KV_NIGHT_MODE, &s->night_mode, 1u);
    kv_put(INK_KV_AUTO_PAGE_MS, &s->auto_page_ms, (uint16_t)sizeof(s->auto_page_ms));
    kv_put(INK_KV_LANGUAGE, &s->language, 1u);
    /* ADR-08 规定 NVM 里存的是 bl_cold / bl_warm 两个通道值，而不是 brightness：
     * 存映射后的结果可以省掉每次开灯时的 gamma 运算，也避免「存了亮度但曲线
     * 变了导致实际亮度漂移」这种难以复现的问题。 */
    ink_bl_map(s->bl.bright, s->bl.ct, s->bl.gamma_tenths, s->bl.curve, &cold, &warm);
    kv_put(INK_KV_BL_COLD, &cold, 1u);
    kv_put(INK_KV_BL_WARM, &warm, 1u);
    kv_put(INK_KV_BL_GAMMA_TENTHS, &s->bl.gamma_tenths, 1u);
    kv_put(INK_KV_BL_CT, &s->bl.ct, 1u);
    kv_put(INK_KV_TOUCH_WAKE, &s->touch_wake, 1u);
    kv_put(INK_KV_PM_TIMEOUT_LIGHT, &s->pm_light_ms, (uint16_t)sizeof(s->pm_light_ms));
    kv_put(INK_KV_PM_TIMEOUT_DEEP, &s->pm_deep_ms, (uint16_t)sizeof(s->pm_deep_ms));
    kv_put(INK_KV_PM_TIMEOUT_STANDBY, &s->pm_standby_ms, (uint16_t)sizeof(s->pm_standby_ms));
    /* 显式改设置才落盘：改一次写一次 NAND，NAND 寿命与响应速度都还能接受。 */
    return ink_nvm_flush();
}

ink_err_t ink_settings_load(ink_settings_t *s)
{
    uint8_t cold = 0u;
    uint8_t warm = 0u;

    if (s == NULL) {
        return INK_ERR_ARG;
    }
    ink_settings_default(s);
    if (ink_nvm_count() == 0u) {
        return INK_ERR_EMPTY; /* 首次上电：调用方拿到的已经是默认值 */
    }
    (void)kv_get(INK_KV_FONT_SIZE, &s->font_size, (uint16_t)sizeof(s->font_size), NULL);
    (void)kv_get(INK_KV_LINE_HEIGHT, &s->line_height, (uint16_t)sizeof(s->line_height), NULL);
    (void)kv_get(INK_KV_MARGIN, &s->margin, (uint16_t)sizeof(s->margin), NULL);
    (void)kv_get(INK_KV_JUSTIFY, &s->justify, 1u, NULL);
    (void)kv_get(INK_KV_NIGHT_MODE, &s->night_mode, 1u, NULL);
    (void)kv_get(INK_KV_AUTO_PAGE_MS, &s->auto_page_ms, (uint16_t)sizeof(s->auto_page_ms), NULL);
    (void)kv_get(INK_KV_LANGUAGE, &s->language, 1u, NULL);
    (void)kv_get(INK_KV_BL_COLD, &cold, 1u, NULL);
    (void)kv_get(INK_KV_BL_WARM, &warm, 1u, NULL);
    (void)kv_get(INK_KV_BL_GAMMA_TENTHS, &s->bl.gamma_tenths, 1u, NULL);
    (void)kv_get(INK_KV_BL_CT, &s->bl.ct, 1u, NULL);
    (void)kv_get(INK_KV_TOUCH_WAKE, &s->touch_wake, 1u, NULL);
    (void)kv_get(INK_KV_PM_TIMEOUT_LIGHT, &s->pm_light_ms, (uint16_t)sizeof(s->pm_light_ms), NULL);
    (void)kv_get(INK_KV_PM_TIMEOUT_DEEP, &s->pm_deep_ms, (uint16_t)sizeof(s->pm_deep_ms), NULL);
    (void)kv_get(INK_KV_PM_TIMEOUT_STANDBY, &s->pm_standby_ms, (uint16_t)sizeof(s->pm_standby_ms), NULL);
    /* 读回来的 cold/warm 是上次映射的结果：只回填通道值，bright 保持默认，
     * 由用户在 UI 上重新调；反解 gamma 在定点下不唯一。 */
    s->bl.cold = cold;
    s->bl.warm = warm;
    s->bl.enabled = ((cold != 0u) || (warm != 0u));
    return INK_OK;
}

ink_err_t ink_settings_load_ghost(ink_ghost_t *g)
{
    uint8_t g_full;
    uint8_t g_mean;
    uint16_t n_full;

    if (g == NULL) {
        return INK_ERR_ARG;
    }
    ink_ghost_init(g);
    g_full = g->g_full;
    g_mean = g->g_mean;
    n_full = g->n_full;
    (void)kv_get(INK_KV_GHOST_G_FULL, &g_full, 1u, NULL);
    (void)kv_get(INK_KV_GHOST_G_MEAN, &g_mean, 1u, NULL);
    (void)kv_get(INK_KV_GHOST_N_FULL, &n_full, (uint16_t)sizeof(n_full), NULL);
    ink_ghost_set_thresholds(g, g_full, g_mean, n_full);
    return INK_OK;
}

ink_err_t ink_settings_save_ghost(const ink_ghost_t *g)
{
    if (g == NULL) {
        return INK_ERR_ARG;
    }
    kv_put(INK_KV_GHOST_G_FULL, &g->g_full, 1u);
    kv_put(INK_KV_GHOST_G_MEAN, &g->g_mean, 1u);
    kv_put(INK_KV_GHOST_N_FULL, &g->n_full, (uint16_t)sizeof(g->n_full));
    return ink_nvm_flush();
}

/* 标题 / 副标题文案表与 KV 键映射在 app_settings_ext.c。 */

void ink_settings_set_language(ink_settings_t *s, uint8_t lang)
{
    if (s == NULL) {
        return;
    }
    s->language = (lang != 0u) ? 1u : 0u;
}

bool ink_settings_language_changed(const ink_settings_t *s, uint8_t new_lang)
{
    if (s == NULL) {
        return false;
    }
    return s->language != ((new_lang != 0u) ? 1u : 0u);
}

/* ---- 场景 ---- */
static const ink_theme_t *theme_of(const struct ink_app_ctx *ctx)
{
    return ((ctx != NULL) && ctx->night_mode) ? ink_theme_night() : ink_theme_default();
}

static void set_value_text(ink_settings_item_t item, char *out, size_t cap)
{
    char num[16];

    num[0] = '\0';
    switch (item) {
    case INK_SET_FONT_SIZE:
        (void)ink_u32_to_dec(s_set.font_size, num, sizeof(num));
        break;
    case INK_SET_LINE_HEIGHT:
        (void)ink_u32_to_dec(s_set.line_height, num, sizeof(num));
        break;
    case INK_SET_MARGIN:
        (void)ink_u32_to_dec(s_set.margin, num, sizeof(num));
        break;
    case INK_SET_JUSTIFY:
        (void)ink_str_copy(num, sizeof(num), s_set.justify ? "开" : "关");
        break;
    case INK_SET_NIGHT_MODE:
        (void)ink_str_copy(num, sizeof(num), s_set.night_mode ? "开" : "关");
        break;
    case INK_SET_AUTO_PAGE:
        (void)ink_u32_to_dec(s_set.auto_page_ms / 1000u, num, sizeof(num));
        break;
    case INK_SET_LANGUAGE:
        (void)ink_str_copy(num, sizeof(num), s_set.language ? "English" : "中文");
        break;
    case INK_SET_BL_BRIGHT:
        (void)ink_u32_to_dec(s_set.bl.bright, num, sizeof(num));
        break;
    case INK_SET_BL_CT:
        (void)ink_u32_to_dec(s_set.bl.ct, num, sizeof(num));
        break;
    case INK_SET_BL_GAMMA:
        (void)ink_u32_to_dec(s_set.bl.gamma_tenths, num, sizeof(num));
        break;
    case INK_SET_TOUCH_WAKE:
        (void)ink_str_copy(num, sizeof(num), s_set.touch_wake ? "开" : "关");
        break;
    case INK_SET_PM_TIMEOUT:
        (void)ink_u32_to_dec(s_set.pm_standby_ms / 1000u, num, sizeof(num));
        break;
    case INK_SET_MANUAL_FULL:
        (void)ink_str_copy(num, sizeof(num), "点一下即全刷");
        break;
    case INK_SET_ITEM_COUNT:
    default:
        break;
    }
    (void)ink_str_copy(out, cap, num);
}

static void set_build_ui(ink_widget_list_t *ui)
{
    ink_rect_t r;
    ink_widget_t *w;
    uint8_t i;
    bool en = (s_set.language != 0u);

    ink_widget_list_init(ui);
    for (i = 0; i < (uint8_t)INK_SET_ITEM_COUNT; ++i) {
        r = ink_rect_make(32, (int16_t)(SET_ROW_Y0 + ((int16_t)i * SET_ROW_STEP)),
                          (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), SET_ROW_H);
        w = ink_widget_add(ui, INK_W_LIST_ITEM, &r, (uint16_t)(SET_ID_BASE + i));
        if (w == NULL) {
            continue;
        }
        (void)ink_str_copy(w->text, sizeof(w->text),
                           ink_settings_item_title((ink_settings_item_t)i, en));
        set_value_text((ink_settings_item_t)i, w->text2, sizeof(w->text2));
        w->selected = (s_cursor == i);
        /* 只有选中项带硬件限制说明：13 行全带会挤掉数值，而「触摸唤醒」的深睡电流代价必须让人看到。 */
        if (w->selected) {
            size_t n = ink_str_len(w->text2);
            if ((n + 2u) < sizeof(w->text2)) {
                w->text2[n] = ' ';
                (void)ink_str_copy(w->text2 + n + 1u, sizeof(w->text2) - n - 1u,
                                   ink_settings_item_note((ink_settings_item_t)i, en));
            }
        }
    }
}

static void set_apply_change(ink_settings_item_t item, struct ink_app_ctx *ctx)
{
    switch (item) {
    case INK_SET_FONT_SIZE:
        s_set.font_size = (uint16_t)((s_set.font_size >= 126u) ? INK_FONT_SIZE_MIN
                                                             : (uint16_t)(s_set.font_size + 2u));
        break;
    case INK_SET_LINE_HEIGHT:
        s_set.line_height = (uint16_t)((s_set.line_height >= 180u) ? 24u
                                                                 : (uint16_t)(s_set.line_height + 4u));
        break;
    case INK_SET_MARGIN:
        s_set.margin = (uint16_t)ink_theme_margin_snap((int16_t)(s_set.margin + 8));
        if (s_set.margin > 48u) {
            s_set.margin = 24u;
        }
        break;
    case INK_SET_JUSTIFY:
        s_set.justify = (uint8_t)(s_set.justify ? 0u : 1u);
        break;
    case INK_SET_NIGHT_MODE:
        s_set.night_mode = (uint8_t)(s_set.night_mode ? 0u : 1u);
        if (ctx != NULL) {
            ctx->night_mode = (s_set.night_mode != 0u);
        }
        ink_app_raise_refresh_hint(INK_HINT_INVERSE); /* 整屏语义变了，局刷抹不掉旧版式 */
        break;
    case INK_SET_AUTO_PAGE:
        s_set.auto_page_ms = (s_set.auto_page_ms == 0u) ? 30000u : 0u;
        break;
    case INK_SET_LANGUAGE: {
        uint8_t want = (uint8_t)(s_set.language ? 0u : 1u);
        if (ink_settings_language_changed(&s_set, want)) {
            ink_settings_set_language(&s_set, want);
            ink_app_raise_refresh_hint(INK_HINT_LANGUAGE); /* 热切换 + 一次全刷，不重启 */
        }
        break;
    }
    case INK_SET_BL_BRIGHT:
        s_set.bl.bright = (uint8_t)((s_set.bl.bright >= 100u) ? 0u : (uint8_t)(s_set.bl.bright + 10u));
        s_set.bl.enabled = (s_set.bl.bright != 0u);
        break;
    case INK_SET_BL_CT:
        s_set.bl.ct = (uint8_t)((s_set.bl.ct >= 100u) ? 0u : (uint8_t)(s_set.bl.ct + 10u));
        break;
    case INK_SET_BL_GAMMA:
        s_set.bl.gamma_tenths = (uint8_t)((s_set.bl.gamma_tenths >= INK_BL_GAMMA_MAX_TENTHS) ? INK_BL_GAMMA_MIN_TENTHS : (uint8_t)(s_set.bl.gamma_tenths + 1u));
        break;
    case INK_SET_TOUCH_WAKE:
        s_set.touch_wake = (uint8_t)(s_set.touch_wake ? 0u : 1u);
        break;
    case INK_SET_PM_TIMEOUT:
        /* 三级阶梯一起翻档：2/30/120 s → 5/60/300 s → 10/120/600 s → 回到第一档。 */
        if (s_set.pm_light_ms == INK_PM_T_LIGHT_MS) {
            s_set.pm_light_ms = 5000u;
            s_set.pm_deep_ms = 60000u;
            s_set.pm_standby_ms = 300000u;
        } else if (s_set.pm_light_ms == 5000u) {
            s_set.pm_light_ms = 10000u;
            s_set.pm_deep_ms = 120000u;
            s_set.pm_standby_ms = 600000u;
        } else {
            s_set.pm_light_ms = INK_PM_T_LIGHT_MS;
            s_set.pm_deep_ms = INK_PM_T_DEEP_MS;
            s_set.pm_standby_ms = INK_PM_T_STANDBY_MS;
        }
        break;
    case INK_SET_MANUAL_FULL:
        /* 「研墨」是动作不是状态：登记一次手动全刷请求，不改任何持久化设置。
         * 主循环取到请求后跳过重渲染、直接整屏全刷（ADR-21）。 */
        ink_settings_manual_full();
        return;
    case INK_SET_ITEM_COUNT:
    default:
        break;
    }
    (void)ink_settings_save(&s_set);
}

static ink_err_t set_on_create(struct ink_scene *self, struct ink_app_ctx *ctx)
{
    INK_UNUSED(self);
    s_cursor = 0u;
    if (ink_settings_load(&s_set) == INK_ERR_EMPTY) {
        (void)ink_settings_save(&s_set); /* 首次上电：把默认值落盘，避免每次都走空分支 */
    }
    if (ctx != NULL) {
        ctx->night_mode = (s_set.night_mode != 0u);
    }
    return INK_OK;
}

static void set_on_render(struct ink_scene *self, ink_canvas_t *canvas)
{
    ink_widget_list_t ui;
    ink_rect_t page = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);

    ink_canvas_fill_rect(canvas, &page, theme_of(self->ctx)->paper);
    set_build_ui(&ui);
    ink_widget_draw(canvas, &ui, theme_of(self->ctx));
}

static void set_on_input(struct ink_scene *self, const ink_input_t *ev)
{
    ink_widget_list_t ui;
    int32_t id;

    if ((ev == NULL) || (ev->type != INK_EV_TAP)) {
        return;
    }
    set_build_ui(&ui);
    id = ink_widget_hit(&ui, ev->x, ev->y);
    if ((id < (int32_t)SET_ID_BASE) || (id >= (int32_t)(SET_ID_BASE + INK_SET_ITEM_COUNT))) {
        return;
    }
    s_cursor = (uint8_t)((uint32_t)id - SET_ID_BASE);
    set_apply_change((ink_settings_item_t)s_cursor, self->ctx);
}

ink_scene_t *ink_app_settings_create(ink_app_ctx_t *ctx)
{
    s_settings_scene.name = "settings";
    s_settings_scene.priv = &s_set;
    s_settings_scene.ctx = ctx;
    s_settings_scene.on_create = set_on_create;
    s_settings_scene.on_render = set_on_render;
    s_settings_scene.on_input = set_on_input;
    s_settings_scene.full_refresh_on_enter = false;
    return &s_settings_scene;
}
