/* app_table.c —— 静态应用表 + 应用启动 / 退出（ADR-12）
 *
 * 为什么是编译期表而不是运行时注册：原厂用 10 个 .so 动态加载，同地址空间、
 * 无签名、还有 3 处「缺失放行」。静态表让「应用 id → 场景工厂」在链接期就固定，
 * 启动时不需要遍历文件系统、不需要验签，也不存在「找不到就放行」的攻击面。
 *
 * 本文件还顺带承载两件没有独立头文件的东西：
 *   1. files / ota / rss 三个「只有一页列表」的应用场景 —— 它们没有自己的头文件，
 *      为一页列表单开一个 .c + .h 不划算，实例与回调都收在这里；
 *   2. 应用层 → 刷新层的「强制全刷原因」信箱（INK_HINT_*）。
 *      头文件 ink_app.h 是上一阶段定稿的，不能改；这两个入口用文件内原型 +
 *      调用方本地 extern 声明（见 README「已知限制」）。
 */
#include "ink601/app/ink_app.h"
#include "ink601/app/ink_app_home.h"
#include "ink601/app/ink_app_library.h"
#include "ink601/app/ink_app_reader.h"
#include "ink601/app/ink_app_settings.h"
#include "ink601/app/ink_app_small.h"
#include "ink601/svc/ink_svc_refresh.h"
#include "ink601/ui/ink_ui_widget.h"
#include "ink601/ink_log.h"

/* rss 依赖 BLE 手机代理，默认不编入（ADR-12）。 */
#ifndef INK_ENABLE_RSS
#define INK_ENABLE_RSS 0
#endif

/* ---- 强制全刷原因信箱 ----
 * 语言切换 / 夜间模式切换 / 字体族切换必须走整屏全刷（ADR-04 表第一行），
 * 但「谁改的」在 app 层、「谁执行」在 main 的刷新决策里，中间需要一个信箱。 */
static uint8_t s_pending_hints;

void ink_app_raise_refresh_hint(uint8_t hint);
uint8_t ink_app_take_refresh_hints(void);

void ink_app_raise_refresh_hint(uint8_t hint)
{
    s_pending_hints = (uint8_t)(s_pending_hints | hint);
}

uint8_t ink_app_take_refresh_hints(void)
{
    uint8_t h = s_pending_hints;

    s_pending_hints = 0u;
    return h;
}

/* ---- 极简列表场景（files / ota / rss 共用） ---- */

#define SIMPLE_ID_TITLE 0xFF00u
#define SIMPLE_ID_HINT 0xFF01u
#define SIMPLE_ROW_Y0 96
#define SIMPLE_ROW_H 80
#define SIMPLE_ROW_STEP 88

typedef struct {
    const char *title;
    const char *const *rows;
    const char *const *hints;
    uint8_t row_count;
    const char *hint;
    uint16_t sel;
    ink_widget_list_t ui;
} simple_priv_t;

static simple_priv_t s_files_priv;
static simple_priv_t s_ota_priv;
static ink_scene_t s_files_scene;
static ink_scene_t s_ota_scene;
#if INK_ENABLE_RSS
static simple_priv_t s_rss_priv;
static ink_scene_t s_rss_scene;
#endif

static const ink_theme_t *theme_of(const struct ink_app_ctx *ctx)
{
    /* 主题只在渲染时取：夜间模式切换后不需要重建任何组件。 */
    return ((ctx != NULL) && ctx->night_mode) ? ink_theme_night() : ink_theme_default();
}

static void simple_rebuild(struct ink_scene *self)
{
    simple_priv_t *p = (simple_priv_t *)self->priv;
    ink_rect_t r;
    ink_widget_t *w;
    uint8_t i;

    ink_widget_list_init(&p->ui);
    r = ink_rect_make(32, 32, (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 32);
    w = ink_widget_add(&p->ui, INK_W_LABEL, &r, SIMPLE_ID_TITLE);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), p->title);
    }
    for (i = 0; i < p->row_count; ++i) {
        /* 行高 80 px > 触控目标下限 56 px（ADR-11）。 */
        r = ink_rect_make(32, (int16_t)(SIMPLE_ROW_Y0 + ((int16_t)i * SIMPLE_ROW_STEP)),
                          (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), SIMPLE_ROW_H);
        w = ink_widget_add(&p->ui, INK_W_LIST_ITEM, &r, (uint16_t)(i + 1u));
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text), p->rows[i]);
            w->selected = (p->sel == (uint16_t)(i + 1u));
        }
    }
    r = ink_rect_make(32, (int16_t)(INK_HW_PANEL_VISIBLE_H - 96),
                      (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 48);
    w = ink_widget_add(&p->ui, INK_W_TOAST, &r, SIMPLE_ID_HINT);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), p->hint);
    }
}

static ink_err_t simple_on_create(struct ink_scene *self, struct ink_app_ctx *ctx)
{
    INK_UNUSED(ctx);
    simple_rebuild(self);
    return INK_OK;
}

static void simple_on_render(struct ink_scene *self, ink_canvas_t *canvas)
{
    simple_priv_t *p = (simple_priv_t *)self->priv;

    /* ink_widget_draw 内部按组件矩形逐个 mark_dirty，脏区自然收敛到实际绘制范围。 */
    ink_widget_draw(canvas, &p->ui, theme_of(self->ctx));
}

static void simple_on_input(struct ink_scene *self, const ink_input_t *ev)
{
    simple_priv_t *p = (simple_priv_t *)self->priv;
    int32_t id;

    if ((ev == NULL) || (ev->type != INK_EV_TAP)) {
        return;
    }
    id = ink_widget_hit(&p->ui, ev->x, ev->y);
    if ((id <= 0) || (id > (int32_t)p->row_count)) {
        return;
    }
    p->sel = (uint16_t)id;
    p->hint = ((p->hints != NULL) && (p->hints[id - 1] != NULL)) ? p->hints[id - 1] : "";
    simple_rebuild(self);
}

static ink_scene_t *simple_make(ink_scene_t *scene, simple_priv_t *priv, const char *name,
                                const char *title, const char *const *rows,
                                const char *const *hints, uint8_t row_count, ink_app_ctx_t *ctx)
{
    ink_mem_set(priv, 0, sizeof(*priv));
    priv->title = title;
    priv->rows = rows;
    priv->hints = hints;
    priv->row_count = row_count;
    priv->hint = "";
    scene->name = name;
    scene->priv = priv;
    scene->ctx = ctx;
    scene->on_create = simple_on_create;
    scene->on_render = simple_on_render;
    scene->on_input = simple_on_input;
    scene->full_refresh_on_enter = true;
    return scene;
}

/* files：导入与传书。传书期间不能睡（BLE 断了用户只会看到「传了一半」）。 */
static const char *const k_files_rows[] = {"SD 卡导入", "蓝牙传书", "USB 存储"};
static const char *const k_files_hints[] = {"把书放进 /sd0/ink601/books 后重新扫描",
                                            "等待手机连接；传输期间系统不休眠",
                                            "电脑挂载 user 分区后把书拷进 books 目录"};

/* ota：只写系统区。user / nvm 永不进升级包（ADR-02 / P3）。 */
static const char *const k_ota_rows[] = {"检查更新", "从 SD 卡升级", "从 USB 升级"};
static const char *const k_ota_hints[] = {"需要已烧录公钥，否则一律拒绝升级",
                                          "只接受带 ECDSA-P256 签名的包，不再插卡即刷",
                                          "包内出现 user / nvm 分区会被直接拒绝"};

static ink_scene_t *app_files_create(ink_app_ctx_t *ctx)
{
    return simple_make(&s_files_scene, &s_files_priv, "files", "文件与导入", k_files_rows,
                       k_files_hints, (uint8_t)INK_ARRAY_SIZE(k_files_rows), ctx);
}

static ink_scene_t *app_ota_create(ink_app_ctx_t *ctx)
{
    return simple_make(&s_ota_scene, &s_ota_priv, "ota", "系统升级", k_ota_rows, k_ota_hints,
                       (uint8_t)INK_ARRAY_SIZE(k_ota_rows), ctx);
}

#if INK_ENABLE_RSS
static const char *const k_rss_rows[] = {"订阅列表", "立即刷新"};
static const char *const k_rss_hints[] = {"需要手机代理在线才能拉取订阅",
                                          "通过 BLE 请求手机代抓，固件本身不出网"};

static ink_scene_t *app_rss_create(ink_app_ctx_t *ctx)
{
    return simple_make(&s_rss_scene, &s_rss_priv, "rss", "订阅", k_rss_rows, k_rss_hints,
                       (uint8_t)INK_ARRAY_SIZE(k_rss_rows), ctx);
}
#endif

/* ---- 静态应用表 ----
 * flags 取值理由：
 *   home              根场景（ADR-17）：开机 / 栈空回退都先到首页，而不是直接进书架。
 *                     必须整屏全刷 —— 首页组件位的底色是白/浅灰可配的，
 *                     局刷抹不掉上一个场景的版式。
 *   reader / library  进场景必须整屏全刷：阅读器与书架是灰度语义变化最大的两处，
 *                     局刷抹不掉上一屏的版式残影（ADR-11「全刷 = 场景切换」）。
 *   files / ota       传输与升级期间禁止低功耗：中途睡过去等于让用户重传。
 *   standby           息屏壁纸要保留场景状态，否则每次亮屏都要重建。 */
const ink_app_def_t g_ink_app_table[] = {
    {"home", "首页", 0u, INK_APP_FLAG_FULL_REFRESH, ink_app_home_create},
    {"library", "书架", 1u, INK_APP_FLAG_FULL_REFRESH, ink_app_library_create},
    {"reader", "阅读", 2u, INK_APP_FLAG_FULL_REFRESH, ink_app_reader_create},
    {"settings", "设置", 3u, 0u, ink_app_settings_create},
    {"files", "文件与导入", 4u, INK_APP_FLAG_NO_SLEEP, app_files_create},
    {"ota", "系统升级", 5u, INK_APP_FLAG_NO_SLEEP, app_ota_create},
    {"calendar", "日历", 6u, 0u, ink_app_calendar_create},
    {"calculator", "计算器", 7u, 0u, ink_app_calculator_create},
    {"viewer", "看图", 8u, 0u, ink_app_viewer_create},
    {"standby", "壁纸", 9u, INK_APP_FLAG_KEEP_ALIVE, ink_app_standby_create},
    {"stats", "阅读统计", 10u, 0u, ink_app_stats_create},
#if INK_ENABLE_RSS
    {"rss", "订阅", 11u, INK_APP_FLAG_KEEP_ALIVE, app_rss_create},
#endif
};

const uint8_t g_ink_app_table_count = (uint8_t)INK_ARRAY_SIZE(g_ink_app_table);

const ink_app_def_t *ink_app_find(const char *id)
{
    uint8_t i;

    if (id == NULL) {
        return NULL;
    }
    for (i = 0; i < g_ink_app_table_count; ++i) {
        if (ink_str_eq(g_ink_app_table[i].id, id)) {
            return &g_ink_app_table[i];
        }
    }
    return NULL; /* 找不到就是找不到：不做「缺失放行」 */
}

const ink_app_def_t *ink_app_at(uint8_t idx)
{
    return (idx < g_ink_app_table_count) ? &g_ink_app_table[idx] : NULL;
}

void ink_app_ctx_init(ink_app_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    ink_mem_set(ctx, 0, sizeof(*ctx));
    ink_scene_stack_init(&ctx->scenes);
    ctx->night_mode = false;
    ctx->ble_connected = false;
}

ink_err_t ink_app_launch(ink_app_ctx_t *ctx, const char *id)
{
    const ink_app_def_t *def;
    ink_scene_t *scene;
    ink_err_t err;

    if ((ctx == NULL) || (id == NULL)) {
        return INK_ERR_ARG;
    }
    def = ink_app_find(id);
    if (def == NULL) {
        return INK_ERR_NOT_FOUND;
    }
    if (def->create == NULL) {
        return INK_ERR_UNSUPPORTED;
    }
    scene = def->create(ctx);
    if (scene == NULL) {
        return INK_ERR_NOMEM;
    }
    scene->full_refresh_on_enter = ((def->flags & INK_APP_FLAG_FULL_REFRESH) != 0u);

    err = ink_scene_push(&ctx->scenes, scene, ctx);
    if (err != INK_OK) {
        /* 压栈失败（典型是栈满 6 层）时场景已经跑过 on_create，
         * 必须显式销毁，否则会漏掉一份排版缓存与一块 retention SRAM。 */
        if (scene->on_destroy != NULL) {
            scene->on_destroy(scene);
        }
        return err;
    }
    ctx->app = def;
    return INK_OK;
}

void ink_app_exit(ink_app_ctx_t *ctx)
{
    const ink_app_def_t *home;

    if ((ctx == NULL) || (ctx->scenes.depth == 0u)) {
        return;
    }
    (void)ink_scene_pop(&ctx->scenes);
    if (ctx->scenes.depth > 0u) {
        return; /* 上层场景（比如阅读器里的菜单）自己还在，不需要回书架 */
    }
    /* 栈空了 = 整个应用退出。首页是唯一没有上一级的场景（ADR-17：
     * 开机 / 返回根场景先到首页，而不是直接进书架）。
     * 这里不能拿 ctx->app 做守卫：ink_scene_pop 不会清 ctx->app，
     * 退出后它仍指向旧应用，用它判断会漏掉回退。 */
    ctx->app = NULL;
    home = ink_app_find("home");
    if (home != NULL) {
        (void)ink_app_launch(ctx, home->id);
    }
}
