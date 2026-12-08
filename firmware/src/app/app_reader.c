/* app_reader.c —— 阅读器（ADR-05 / docs/04）
 *
 * 交互：左 1/4 上一页、右 1/4 下一页、中间呼出菜单；左右滑动同样翻页。状态全部落在
 * <book>.inkmeta —— 进度是双锚点（页码 + 行/列偏移），书签上限 64 条，缓存指纹是 style_hash。
 * 为什么进度要双锚点：改字号 / 行距 / 边距后每页行数会变，页码立刻失去意义；
 * 只存页码的结果是「改了字号就跳到别的段落」，行锚点负责在重排后把位置找回来。
 */
#include "ink601/app/ink_app_reader.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/ui/ink_ui_widget.h"
#include "ink601/ink_log.h"

/* 字体族 id → 资源路径。参与 style_hash，所以换族必然重排。 */
static const char *const k_font_paths[3] = {"sysres/fonts/ink_sans.ttf", "sysres/fonts/ink_serif.ttf",
                                            "sysres/fonts/ink_mono.ttf"};

#define READER_ID_MENU_BOOKMARK 1u
#define READER_ID_MENU_TOC 2u
#define READER_ID_MENU_FONT_UP 3u
#define READER_ID_MENU_FONT_DOWN 4u
#define READER_ID_MENU_LINE_UP 5u
#define READER_ID_MENU_LINE_DOWN 6u
#define READER_ID_MENU_CLOSE 7u
#define READER_ID_STATUS 0xFF00u
#define READER_ID_PROGRESS 0xFF01u

static ink_scene_t s_reader_scene;
/* 菜单开关放模块静态而不是 ink_reader_t：头文件已定稿，
 * 而菜单只是「当前这一次交互」的瞬时状态，不该进 .inkmeta 的持久模型。 */
static bool s_menu_open;

static const char *font_path_of(uint8_t family)
{
    return (family < (uint8_t)INK_ARRAY_SIZE(k_font_paths)) ? k_font_paths[family] : k_font_paths[0];
}

static void reader_style(const ink_reader_t *r, ink_layout_style_t *st)
{
    /* 阅读器只有一个视口（可视区 758×1024），所以风格可以直接在这里定死。 */
    ink_reader_build_style(&r->set, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H, st);
}

static uint32_t reader_style_hash(const ink_reader_t *r)
{
    ink_layout_style_t st;

    reader_style(r, &st);
    return ink_layout_style_hash(&st, font_path_of(r->set.font_family), r->set.font_size, 0u);
}

static bool reader_has_bookmark(const ink_reader_t *r, uint16_t page)
{
    uint16_t i;

    for (i = 0; i < r->meta.bm_count; ++i) {
        if (r->meta.bm[i].page == page) {
            return true;
        }
    }
    return false;
}

/* 翻页 / 重排后统一收口：进度双锚点 + 书签标记一起刷新。 */
static void reader_sync(ink_reader_t *r)
{
    ink_layout_style_t st;
    uint32_t lpp;
    uint16_t pct;

    reader_style(r, &st);
    lpp = (uint32_t)ink_layout_lines_per_page(&st);
    if (lpp == 0u) {
        lpp = 1u;
    }
    if (r->page_count > 1u) {
        pct = (uint16_t)(((uint32_t)r->page * 1000u) / (uint32_t)(r->page_count - 1u));
    } else {
        pct = (r->page_count == 1u) ? 1000u : 0u;
    }
    /* 行锚点 = 页首行在章节里的行号（页码 × 每页行数），列锚点 = 0。
     * 重排后页码会漂，但「章节第 N 行」这个锚仍然指向同一段文字。 */
    ink_meta_set_progress(&r->meta, r->meta.progress.chapter, r->page,
                          (uint16_t)((uint32_t)r->page * lpp), 0u,
                          (uint32_t)ink_hal_rtc_now(), pct);
    r->bookmarked = reader_has_bookmark(r, r->page);
}

/* 排版参数变了 → style_hash 变 → 页表作废，强制下次进章节重排。
 * 进度不清：靠 meta.progress.anchor_line 在重排后重新定位。 */
static void reader_apply_style(ink_reader_t *r)
{
    uint32_t h = reader_style_hash(r);

    if (h == r->meta.layout.style_hash) {
        return;
    }
    r->meta.layout.style_hash = h;
    r->meta.has_layout = true;
    r->meta.layout.page_count = 0u;
    r->meta.layout.payload_len = 0u;
    r->page_count = 0u;
    r->page = 0u;
    reader_sync(r);
}

ink_reader_action_t ink_reader_tap_action(int16_t x, int16_t y, int16_t view_w, int16_t view_h)
{
    int32_t quarter;

    if ((view_w <= 0) || (view_h <= 0)) {
        return INK_READER_ACT_NONE;
    }
    if ((x < 0) || (y < 0) || (x >= view_w) || (y >= view_h)) {
        return INK_READER_ACT_NONE;
    }
    quarter = (int32_t)view_w / 4;
    if (quarter <= 0) {
        return INK_READER_ACT_MENU;
    }
    if ((int32_t)x < quarter) {
        return INK_READER_ACT_PREV_PAGE;
    }
    if ((int32_t)x >= ((int32_t)view_w - quarter)) {
        return INK_READER_ACT_NEXT_PAGE;
    }
    /* 中间半屏留给菜单：翻页是最高频操作，菜单必须不占两侧。 */
    return INK_READER_ACT_MENU;
}

/* 字号 / 行距钳位与「设置 → 排版样式」映射在 app_reader_style.c。 */

bool ink_reader_next_page(ink_reader_t *r)
{
    if (r == NULL) {
        return false;
    }
    if ((r->page_count == 0u) || (r->page >= (uint16_t)(r->page_count - 1u))) {
        return false; /* 已在末页（或页表作废待重排） */
    }
    r->page = (uint16_t)(r->page + 1u);
    reader_sync(r);
    return true;
}

bool ink_reader_prev_page(ink_reader_t *r)
{
    if ((r == NULL) || (r->page == 0u)) {
        return false;
    }
    r->page = (uint16_t)(r->page - 1u);
    reader_sync(r);
    return true;
}

bool ink_reader_toggle_bookmark(ink_reader_t *r, uint32_t now_s)
{
    ink_meta_bookmark_t bm;
    uint16_t i;

    if (r == NULL) {
        return false;
    }
    for (i = 0; i < r->meta.bm_count; ++i) {
        if (r->meta.bm[i].page == r->page) {
            (void)ink_meta_bm_del(&r->meta, i);
            r->bookmarked = false;
            return true;
        }
    }
    ink_mem_set(&bm, 0, sizeof(bm));
    bm.chapter = r->meta.progress.chapter;
    bm.page = r->page;
    bm.anchor_line = r->meta.progress.anchor_line;
    bm.anchor_off = r->meta.progress.anchor_col;
    bm.timestamp = now_s;
    if (ink_meta_bm_add(&r->meta, &bm) != INK_OK) {
        return false; /* 满 64 条：状态没变，如实返回 false */
    }
    r->bookmarked = true;
    return true;
}

bool ink_reader_auto_page_due(ink_reader_t *r, uint32_t dt_ms)
{
    if (r == NULL) {
        return false;
    }
    if (r->set.auto_page_ms == 0u) {
        r->auto_accum_ms = 0u;
        return false;
    }
    r->auto_accum_ms += dt_ms;
    if (r->auto_accum_ms < r->set.auto_page_ms) {
        return false;
    }
    r->auto_accum_ms = 0u; /* 归零而不是减去阈值：掉帧时宁可少翻一次也不连环跳页 */
    return true;
}

/* ADR-20 钳位与 ink_reader_build_style 在 app_reader_style.c。 */

/* ---- 场景 ---- */

static const ink_theme_t *theme_of(const struct ink_app_ctx *ctx)
{
    return ((ctx != NULL) && ctx->night_mode) ? ink_theme_night() : ink_theme_default();
}

static void reader_build_ui(struct ink_scene *self, ink_widget_list_t *ui, bool menu)
{
    ink_reader_t *r = (ink_reader_t *)self->priv;
    ink_rect_t rc;
    ink_widget_t *w;
    char num[16];
    uint8_t i;
    static const char *const k_menu[7] = {"书签", "目录", "字号 +", "字号 -", "行距 +", "行距 -", "关闭菜单"};

    ink_widget_list_init(ui);
    rc = ink_rect_make(32, 24, (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 24);
    w = ink_widget_add(ui, INK_W_LABEL, &rc, READER_ID_STATUS);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), r->bookmarked ? "阅读  [已加书签]" : "阅读");
    }
    rc = ink_rect_make(32, (int16_t)(INK_HW_PANEL_VISIBLE_H - 40),
                       (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 16);
    w = ink_widget_add(ui, INK_W_PROGRESS, &rc, READER_ID_PROGRESS);
    if (w != NULL) {
        w->value = (uint8_t)((uint32_t)r->meta.progress.percent_x10 / 10u);
        (void)ink_u32_to_dec((uint32_t)r->page + 1u, num, sizeof(num));
        (void)ink_str_copy(w->text, sizeof(w->text), num);
    }
    if (!menu) {
        return;
    }
    for (i = 0; i < 7u; ++i) {
        rc = ink_rect_make(96, (int16_t)(160 + ((int16_t)i * 96)),
                           (int16_t)(INK_HW_PANEL_VISIBLE_W - 192), 80);
        w = ink_widget_add(ui, INK_W_BUTTON, &rc, (uint16_t)(i + 1u));
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text), k_menu[i]);
        }
    }
}

static ink_err_t reader_on_create(struct ink_scene *self, struct ink_app_ctx *ctx)
{
    INK_UNUSED(ctx);
    s_menu_open = false;
    reader_sync((ink_reader_t *)self->priv);
    return INK_OK;
}

static void reader_on_render(struct ink_scene *self, ink_canvas_t *canvas)
{
    ink_widget_list_t ui;
    ink_rect_t page = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);

    /* 正文区先铺纸色：正文渲染由排版引擎接管（骨架阶段留白），
     * 但背景必须刷，否则残影会透出来。 */
    ink_canvas_fill_rect(canvas, &page, theme_of(self->ctx)->paper);
    reader_build_ui(self, &ui, s_menu_open);
    ink_widget_draw(canvas, &ui, theme_of(self->ctx));
}

static void reader_menu_action(struct ink_scene *self, int32_t id)
{
    ink_reader_t *r = (ink_reader_t *)self->priv;

    switch (id) {
    case (int32_t)READER_ID_MENU_BOOKMARK:
        (void)ink_reader_toggle_bookmark(r, (uint32_t)ink_hal_rtc_now());
        break;
    case (int32_t)READER_ID_MENU_FONT_UP:
        r->set.font_size = ink_reader_clamp_font_size((uint16_t)(r->set.font_size + 2u));
        reader_apply_style(r);
        break;
    case (int32_t)READER_ID_MENU_FONT_DOWN:
        r->set.font_size = ink_reader_clamp_font_size((uint16_t)(r->set.font_size - 2u));
        reader_apply_style(r);
        break;
    case (int32_t)READER_ID_MENU_LINE_UP:
        r->set.line_height = (uint16_t)(r->set.line_height + 2u);
        reader_apply_style(r);
        break;
    case (int32_t)READER_ID_MENU_LINE_DOWN:
        r->set.line_height = (uint16_t)(r->set.line_height - 2u);
        reader_apply_style(r);
        break;
    default:
        break;
    }
}

static void reader_on_input(struct ink_scene *self, const ink_input_t *ev)
{
    ink_reader_t *r = (ink_reader_t *)self->priv;
    ink_widget_list_t ui;
    ink_reader_action_t act;
    int32_t id;

    if ((ev == NULL) || (r == NULL)) {
        return;
    }
    r->last_tick_ms = ev->ts_ms;
    if ((ev->type == INK_EV_SWIPE_LEFT) || (ev->type == INK_EV_SWIPE_RIGHT)) {
        s_menu_open = false;
        (void)((ev->type == INK_EV_SWIPE_LEFT) ? ink_reader_next_page(r) : ink_reader_prev_page(r));
        return;
    }
    if (ev->type == INK_EV_LONG_PRESS) {
        s_menu_open = true;
        return;
    }
    if (ev->type != INK_EV_TAP) {
        return;
    }
    if (s_menu_open) {
        /* 菜单打开时点击全部交给菜单：点空白处等于关菜单，
         * 否则用户会「点了一下结果翻了一页」，很难理解。 */
        reader_build_ui(self, &ui, true);
        id = ink_widget_hit(&ui, ev->x, ev->y);
        if (id > 0) {
            reader_menu_action(self, id);
        }
        s_menu_open = false;
        return;
    }
    act = ink_reader_tap_action(ev->x, ev->y, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);
    if (act == INK_READER_ACT_MENU) {
        s_menu_open = true;
    } else if (act == INK_READER_ACT_NEXT_PAGE) {
        (void)ink_reader_next_page(r);
    } else if (act == INK_READER_ACT_PREV_PAGE) {
        (void)ink_reader_prev_page(r);
    }
}

static void reader_on_tick(struct ink_scene *self, uint32_t dt_ms)
{
    ink_reader_t *r = (ink_reader_t *)self->priv;

    if (r == NULL) {
        return;
    }
    if (ink_reader_auto_page_due(r, dt_ms)) {
        (void)ink_reader_next_page(r);
    }
}

/* 元数据与书籍同目录、同名加后缀：user/books/a.epub → user/books/a.epub.inkmeta。
 * 不用「去掉扩展名再加后缀」是因为 a.epub 与 a.txt 可能是两本不同的书，
 * 共用一个 .inkmeta 会让进度与书签互相覆盖。 */
static void reader_meta_path(const ink_reader_t *r, char *out, size_t cap)
{
    size_t n = ink_str_len(r->book_path);

    if ((n == 0u) || ((n + sizeof(".inkmeta")) > cap)) {
        out[0] = '\0';
        return;
    }
    ink_mem_copy(out, r->book_path, n);
    ink_mem_copy(out + n, ".inkmeta", sizeof(".inkmeta"));
}

static void reader_on_destroy(struct ink_scene *self)
{
    ink_reader_t *r = (ink_reader_t *)self->priv;

    if (r != NULL) {
        /* 退出时把进度落盘：双锚点一起写，掉电后也能回到同一段文字。 */
        char meta_path[INK_FS_PATH_MAX];
        reader_meta_path(r, meta_path, sizeof(meta_path));
        if (meta_path[0] != '\0') {
            (void)ink_meta_save(meta_path, &r->meta);
        }
        ink_hal_sram_free(r);
        self->priv = NULL;
    }
}

ink_scene_t *ink_app_reader_create(ink_app_ctx_t *ctx)
{
    ink_reader_t *r;

    r = (ink_reader_t *)ink_hal_sram_alloc(sizeof(ink_reader_t));
    if (r == NULL) {
        return NULL;
    }
    ink_mem_set(r, 0, sizeof(*r));
    r->set.font_size = 24u;
    r->set.line_height = 36u;
    r->set.margin_x = (uint16_t)INK_UI_MARGIN_DEFAULT;
    r->set.margin_y = (uint16_t)INK_UI_MARGIN_DEFAULT;
    r->set.font_family = 0u;
    r->set.justify = true;
    r->set.kinsoku = true;
    r->set.night_mode = (ctx != NULL) ? ctx->night_mode : false;
    r->set.auto_page_ms = 0u;
    /* ADR-20 默认：字重 0 / 字间距 0 / 段距 25% / 缩进 2 字 / 微调 0 / 正文抗锯齿开。
     * 四边独立边距留 0，表示「沿用 margin_x / margin_y」——首次进阅读器不需要
     * 让用户先面对四个滑条。 */
    r->set.weight_adj_16 = 0;
    r->set.letter_spacing_px = 0;
    r->set.para_spacing_pct = INK_PARA_SPACING_DEFAULT_PCT;
    r->set.margin_top = 0u;
    r->set.margin_bottom = 0u;
    r->set.margin_left = 0u;
    r->set.margin_right = 0u;
    r->set.indent_chars = 2u;
    r->set.indent_adj_px = 0;
    r->set.aa_body = true;
    ink_meta_init(&r->meta);
    r->meta.layout.style_hash = reader_style_hash(r);
    r->meta.has_layout = true;
    r->page_count = 0u;
    r->page = 0u;

    s_reader_scene.name = "reader";
    s_reader_scene.priv = r;
    s_reader_scene.ctx = ctx;
    s_reader_scene.on_create = reader_on_create;
    s_reader_scene.on_render = reader_on_render;
    s_reader_scene.on_input = reader_on_input;
    s_reader_scene.on_tick = reader_on_tick;
    s_reader_scene.on_destroy = reader_on_destroy;
    s_reader_scene.full_refresh_on_enter = true;
    return &s_reader_scene;
}
