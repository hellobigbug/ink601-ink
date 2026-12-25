/* app_small_ui.c —— 五个小应用的场景实现（日历 / 计算器 / 待机 / 统计 / 看图）
 *
 * app_small.c 装「可单测的纯函数」，app_calc.c 装求值器；场景部分要碰画布与组件，单独放。
 * 五个应用共用同一套场景骨架（build / tap / paint 三个钩子），差异只在钩子里。
 */
#include "ink601/app/ink_app_small.h"
#include "ink601/ui/ink_ui_widget.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/ink_log.h"

#define CAL_X0 58
#define CAL_Y0 200
#define CAL_CELL 96
#define CALC_ID_KEY0 1000u
#define CALC_KEYS 20u
#define CALC_X0 58
#define CALC_Y0 380
#define CALC_CELL_W 160
#define CALC_CELL_H 96

typedef struct {
    const char *name;
    void (*build)(ink_widget_list_t *ui);
    void (*tap)(int32_t id);
    void (*paint)(ink_canvas_t *c, const ink_theme_t *th);
} small_scene_t;

static const ink_theme_t *theme_of(const struct ink_app_ctx *ctx)
{
    return ((ctx != NULL) && ctx->night_mode) ? ink_theme_night() : ink_theme_default();
}

static ink_err_t small_on_create(struct ink_scene *self, struct ink_app_ctx *ctx)
{
    INK_UNUSED(self);
    INK_UNUSED(ctx);
    return INK_OK;
}

static void small_on_render(struct ink_scene *self, ink_canvas_t *canvas)
{
    const small_scene_t *d = (const small_scene_t *)self->priv;
    const ink_theme_t *th = theme_of(self->ctx);
    ink_rect_t page = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);
    ink_widget_list_t ui;

    ink_canvas_fill_rect(canvas, &page, th->paper);
    if (d->paint != NULL) {
        d->paint(canvas, th);
    }
    d->build(&ui);
    ink_widget_draw(canvas, &ui, th);
}

static void small_on_input(struct ink_scene *self, const ink_input_t *ev)
{
    const small_scene_t *d = (const small_scene_t *)self->priv;
    ink_widget_list_t ui;
    int32_t id;

    if ((ev == NULL) || (ev->type != INK_EV_TAP) || (d->tap == NULL)) {
        return;
    }
    d->build(&ui);
    id = ink_widget_hit(&ui, ev->x, ev->y);
    if (id >= 0) {
        d->tap(id);
    }
}

static ink_scene_t *small_make(ink_scene_t *scene, const small_scene_t *d, ink_app_ctx_t *ctx)
{
    scene->name = d->name;
    scene->priv = (void *)(uintptr_t)d;
    scene->ctx = ctx;
    scene->on_create = small_on_create;
    scene->on_render = small_on_render;
    scene->on_input = small_on_input;
    scene->full_refresh_on_enter = false;
    return scene;
}

static void put_u32_pad(uint32_t v, uint8_t width, char *out, size_t cap)
{
    char tmp[16];
    size_t n;
    size_t i;
    size_t k = 0u;

    (void)ink_u32_to_dec(v, tmp, sizeof(tmp));
    n = ink_str_len(tmp);
    out[0] = '\0';
    for (i = n; i < (size_t)width; ++i) {
        k = ink_str_len(out);
        if ((k + 2u) > cap) {
            return;
        }
        out[k] = '0';
        out[k + 1u] = '\0';
    }
    k = ink_str_len(out);
    if ((k + n + 1u) <= cap) {
        ink_mem_copy(out + k, tmp, n + 1u);
    }
}

/* ---------------- 日历 ---------------- */

/* Howard Hinnant 的 civil_from_days：把「距 1970 的天数」换成年月日。
 * 不用 gmtime：freestanding 目标没有 time.h，且它依赖时区与 locale。 */
static void civil_from_days(int64_t z, uint16_t *out_y, uint8_t *out_m, uint8_t *out_d)
{
    int64_t zz = z + 719468;
    int64_t era = ((zz >= 0) ? zz : (zz - 146096)) / 146097;
    uint32_t doe = (uint32_t)(zz - (era * 146097));
    uint32_t yoe = (doe - (doe / 1460u) + (doe / 36524u) - (doe / 146096u)) / 365u;
    int64_t y = (int64_t)yoe + (era * 400);
    uint32_t doy = doe - ((365u * yoe) + (yoe / 4u) - (yoe / 100u));
    uint32_t mp = ((5u * doy) + 2u) / 153u;
    uint32_t d = doy - (((153u * mp) + 2u) / 5u) + 1u;
    uint32_t m = (mp < 10u) ? (mp + 3u) : (mp - 9u);

    y += (m <= 2u) ? 1 : 0;
    *out_y = (uint16_t)((y < 1) ? 1 : y);
    *out_m = (uint8_t)m;
    *out_d = (uint8_t)d;
}

static uint16_t s_cal_year = 2026u;
static uint8_t s_cal_month = 1u;
static uint8_t s_cal_day = 1u;
static ink_scene_t s_cal_scene;

static void cal_build(ink_widget_list_t *ui)
{
    ink_rect_t r;
    ink_widget_t *w;
    uint8_t dim;
    uint8_t first;
    uint8_t d;
    char num[24];

    ink_widget_list_init(ui);
    r = ink_rect_make(32, 32, 320, 32);
    w = ink_widget_add(ui, INK_W_LABEL, &r, 0u);
    if (w != NULL) {
        size_t n;
        put_u32_pad(s_cal_year, 4u, num, sizeof(num));
        (void)ink_str_copy(w->text, sizeof(w->text), num);
        n = ink_str_len(w->text);
        w->text[n] = '-';
        w->text[n + 1u] = '\0';
        put_u32_pad(s_cal_month, 2u, num, sizeof(num));
        (void)ink_str_copy(w->text + n + 1u, sizeof(w->text) - n - 1u, num);
    }
    dim = ink_cal_days_in_month(s_cal_year, s_cal_month);
    first = ink_cal_weekday(s_cal_year, s_cal_month, 1u);
    for (d = 1u; d <= dim; ++d) {
        uint32_t slot = (uint32_t)first + (uint32_t)d - 1u;
        /* 组件上限 32：1 个标题 + 最多 31 个日期刚好用满，所以不画星期表头。 */
        r = ink_rect_make((int16_t)(CAL_X0 + ((int16_t)(slot % 7u) * CAL_CELL)),
                          (int16_t)(CAL_Y0 + ((int16_t)(slot / 7u) * CAL_CELL)),
                          (int16_t)(CAL_CELL - 8), (int16_t)(CAL_CELL - 8));
        w = ink_widget_add(ui, INK_W_LABEL, &r, (uint16_t)d);
        if (w != NULL) {
            (void)ink_u32_to_dec(d, num, sizeof(num));
            (void)ink_str_copy(w->text, sizeof(w->text), num);
            w->selected = (d == s_cal_day);
        }
    }
}

static void cal_tap(int32_t id)
{
    if (id == 0) {
        /* 点标题 = 翻到下个月：没有别的入口时至少能走到别的月份看排版对不对。 */
        s_cal_month = (uint8_t)((s_cal_month % 12u) + 1u);
        if (s_cal_month == 1u) {
            s_cal_year = (uint16_t)(s_cal_year + 1u);
        }
        s_cal_day = 1u;
        return;
    }
    if ((id >= 1) && (id <= 31)) {
        s_cal_day = (uint8_t)id;
    }
}

static const small_scene_t k_cal_desc = {"calendar", cal_build, cal_tap, NULL};

ink_scene_t *ink_app_calendar_create(ink_app_ctx_t *ctx)
{
    uint64_t utc = ink_hal_rtc_now();

    civil_from_days((int64_t)(utc / 86400u), &s_cal_year, &s_cal_month, &s_cal_day);
    return small_make(&s_cal_scene, &k_cal_desc, ctx);
}

/* ---------------- 计算器 ---------------- */

static const char *const k_keys[CALC_KEYS] = {"7", "8", "9", "/", "4", "5", "6", "*", "1", "2",
                                              "3", "-", "0", ".", "=", "+", "C", "(", ")", "%"};
static char s_expr[64];
static char s_result[32];
static ink_scene_t s_calc_scene;

static void calc_build(ink_widget_list_t *ui)
{
    ink_rect_t r;
    ink_widget_t *w;
    uint8_t i;

    ink_widget_list_init(ui);
    r = ink_rect_make(32, 64, (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 32);
    w = ink_widget_add(ui, INK_W_LABEL, &r, 0u);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), s_expr);
    }
    r = ink_rect_make(32, 128, (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 48);
    w = ink_widget_add(ui, INK_W_LABEL, &r, 1u);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), s_result);
        w->gray = INK_GRAY_INK_2;
    }
    for (i = 0; i < CALC_KEYS; ++i) {
        r = ink_rect_make((int16_t)(CALC_X0 + ((int16_t)(i % 4u) * CALC_CELL_W)),
                          (int16_t)(CALC_Y0 + ((int16_t)(i / 4u) * CALC_CELL_H)),
                          (int16_t)(CALC_CELL_W - 8), (int16_t)(CALC_CELL_H - 8));
        w = ink_widget_add(ui, INK_W_BUTTON, &r, (uint16_t)(CALC_ID_KEY0 + i));
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text), k_keys[i]);
        }
    }
}

static void calc_tap(int32_t id)
{
    uint32_t k = (uint32_t)id - CALC_ID_KEY0;
    const char *t;
    size_t n;

    if (k >= CALC_KEYS) {
        return;
    }
    t = k_keys[k];
    if (ink_str_eq(t, "C")) {
        s_expr[0] = '\0';
        s_result[0] = '\0';
        return;
    }
    if (ink_str_eq(t, "=")) {
        int64_t v = 0;
        /* 求值失败时显示「错误」而不是上一个结果：把失败藏起来比不显示更糟。 */
        (void)ink_str_copy(s_result, sizeof(s_result), (ink_calc_eval(s_expr, &v) == INK_OK) ? "" : "错误");
        if (s_result[0] == '\0') {
            (void)ink_calc_format(v, s_result, sizeof(s_result));
        }
        return;
    }
    n = ink_str_len(s_expr);
    if ((n + 2u) > sizeof(s_expr)) {
        return; /* 表达式缓冲满了：拒绝输入而不是截断出半个算式 */
    }
    s_expr[n] = t[0];
    s_expr[n + 1u] = '\0';
}

static const small_scene_t k_calc_desc = {"calculator", calc_build, calc_tap, NULL};

ink_scene_t *ink_app_calculator_create(ink_app_ctx_t *ctx)
{
    s_expr[0] = '\0';
    s_result[0] = '\0';
    return small_make(&s_calc_scene, &k_calc_desc, ctx);
}

/* ---------------- 待机壁纸 ---------------- */

static ink_scene_t s_standby_scene;

static void standby_paint(ink_canvas_t *c, const ink_theme_t *th)
{
    const ink_wallpaper_t *wp = ink_standby_wallpaper();
    uint32_t x;
    uint32_t y;

    INK_UNUSED(th);
    if ((wp->bmp4 == NULL) || (wp->w == 0u) || (wp->h == 0u)) {
        return;
    }
    for (y = 0; y < wp->h; ++y) {
        for (x = 0; x < wp->w; ++x) {
            size_t off = ((size_t)y * (size_t)wp->w) + (size_t)x;
            uint8_t b = wp->bmp4[off >> 1];
            uint8_t g = ((off & 1u) == 0u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
            ink_canvas_set_px(c, (int16_t)x, (int16_t)y, g);
        }
    }
}

static void standby_build(ink_widget_list_t *ui)
{
    const ink_wallpaper_t *wp = ink_standby_wallpaper();
    ink_rect_t r;
    ink_widget_t *w;
    uint64_t utc = ink_hal_rtc_now();
    uint32_t mins = (uint32_t)((utc / 60u) % 1440u);
    char hh[8];
    char mm[8];

    ink_widget_list_init(ui);
    if (!wp->show_clock) {
        return;
    }
    put_u32_pad(mins / 60u, 2u, hh, sizeof(hh));
    put_u32_pad(mins % 60u, 2u, mm, sizeof(mm));
    r = ink_rect_make(32, 48, 320, 48);
    w = ink_widget_add(ui, INK_W_LABEL, &r, 0u);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), hh);
        w->text[2] = ':';
        (void)ink_str_copy(w->text + 3, sizeof(w->text) - 3u, mm);
    }
}

static const small_scene_t k_standby_desc = {"standby", standby_build, NULL, standby_paint};

ink_scene_t *ink_app_standby_create(ink_app_ctx_t *ctx)
{
    return small_make(&s_standby_scene, &k_standby_desc, ctx);
}

/* ---------------- 阅读统计 ---------------- */

static ink_stats_t s_stats;
static ink_scene_t s_stats_scene;

static void stats_build(ink_widget_list_t *ui)
{
    ink_rect_t r;
    ink_widget_t *w;
    char num[24];
    uint8_t i;
    static const char *const k_label[3] = {"今日阅读（秒）", "今日页数", "平均每页（秒）"};
    uint32_t val[3];

    val[0] = s_stats.read_seconds;
    val[1] = s_stats.pages;
    val[2] = ink_stats_avg_seconds_per_page(&s_stats);
    ink_widget_list_init(ui);
    r = ink_rect_make(32, 32, 320, 32);
    w = ink_widget_add(ui, INK_W_LABEL, &r, 0u);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), "阅读统计");
    }
    for (i = 0; i < 3u; ++i) {
        r = ink_rect_make(32, (int16_t)(128 + ((int16_t)i * 96)),
                          (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 80);
        w = ink_widget_add(ui, INK_W_LIST_ITEM, &r, (uint16_t)(i + 1u));
        if (w == NULL) {
            continue;
        }
        (void)ink_str_copy(w->text, sizeof(w->text), k_label[i]);
        (void)ink_u32_to_dec(val[i], num, sizeof(num));
        (void)ink_str_copy(w->text2, sizeof(w->text2), num);
    }
}

static const small_scene_t k_stats_desc = {"stats", stats_build, NULL, NULL};

ink_scene_t *ink_app_stats_create(ink_app_ctx_t *ctx)
{
    ink_stats_init(&s_stats);
    return small_make(&s_stats_scene, &k_stats_desc, ctx);
}

/* ---------------- 看图 ---------------- */

static ink_viewer_t s_viewer;
static ink_scene_t s_viewer_scene;

static void viewer_paint(ink_canvas_t *c, const ink_theme_t *th)
{
    int32_t sw;
    int32_t sh;
    int32_t x;
    int32_t y;

    INK_UNUSED(th);
    if ((s_viewer.bmp4 == NULL) || (s_viewer.w == 0u) || (s_viewer.h == 0u)) {
        return;
    }
    sw = ((int32_t)s_viewer.w * (int32_t)s_viewer.zoom) / 100;
    sh = ((int32_t)s_viewer.h * (int32_t)s_viewer.zoom) / 100;
    if ((sw <= 0) || (sh <= 0)) {
        return;
    }
    /* 最近邻放大：墨水屏上双线性插值只会产生更多中间灰阶，在 16 灰面板上反而更糊。 */
    for (y = 0; y < sh; ++y) {
        int32_t sy = (y * (int32_t)s_viewer.h) / sh;
        int32_t dy = (int32_t)s_viewer.off_y + y;
        if ((dy < 0) || (dy >= (int32_t)c->h)) {
            continue;
        }
        for (x = 0; x < sw; ++x) {
            int32_t sx = (x * (int32_t)s_viewer.w) / sw;
            int32_t dx = (int32_t)s_viewer.off_x + x;
            size_t off;
            uint8_t b;
            if ((dx < 0) || (dx >= (int32_t)c->w)) {
                continue;
            }
            off = ((size_t)sy * (size_t)s_viewer.w) + (size_t)sx;
            b = s_viewer.bmp4[off >> 1];
            ink_canvas_set_px(c, (int16_t)dx, (int16_t)dy,
                              ((off & 1u) == 0u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu));
        }
    }
}

static void viewer_build(ink_widget_list_t *ui)
{
    ink_rect_t r;
    ink_widget_t *w;
    char num[16];

    ink_widget_list_init(ui);
    r = ink_rect_make(32, (int16_t)(INK_HW_PANEL_VISIBLE_H - 56), 200, 32);
    w = ink_widget_add(ui, INK_W_LABEL, &r, 0u);
    if (w != NULL) {
        (void)ink_u32_to_dec(s_viewer.zoom, num, sizeof(num));
        (void)ink_str_copy(w->text, sizeof(w->text), num);
        w->text[ink_str_len(w->text)] = '%';
        w->text[ink_str_len(w->text) + 1u] = '\0';
    }
}

static void viewer_tap(int32_t id)
{
    INK_UNUSED(id);
    /* 点击 = 放大一档；缩小与平移由滑动/双指手势接进来（骨架阶段只有点击）。 */
    ink_viewer_zoom(&s_viewer, 25);
}

static const small_scene_t k_viewer_desc = {"viewer", viewer_build, viewer_tap, viewer_paint};

ink_scene_t *ink_app_viewer_create(ink_app_ctx_t *ctx)
{
    return small_make(&s_viewer_scene, &k_viewer_desc, ctx);
}
