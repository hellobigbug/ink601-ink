/* ui_widget.c —— 组件绘制与命中（ADR-11）
 *
 * 关于文字渲染：骨架阶段不接真实字库（FreeType 由 svc_font 提供），
 * 这里用「按码点生成的确定性 5×7 伪字形」占位。好处是「某个组件确实画出了
 * 前景像素、确实落在它的矩形里」可以被单元测试断言；换成真实字形只需要
 * 把 draw_char 换成 ink_font_glyph + ink_canvas_blit_glyph。
 */
#include "ink601/ui/ink_ui_widget.h"

#define GLYPH_W 5
#define GLYPH_H 7
#define GLYPH_ADV 6

static void draw_char(ink_canvas_t *c, uint8_t ch, int16_t x, int16_t y, uint8_t gray,
                      uint8_t scale)
{
    uint8_t row;
    uint8_t col;

    for (row = 0; row < GLYPH_H; ++row) {
        for (col = 0; col < GLYPH_W; ++col) {
            uint8_t on = (uint8_t)(((ch >> (col % 8u)) ^ (ch >> (row % 8u)) ^
                                    (uint8_t)((row * 3u) + col)) &
                                   1u);
            if (on == 0u) {
                continue;
            }
            if (scale <= 1u) {
                ink_canvas_set_px(c, (int16_t)(x + (int16_t)col), (int16_t)(y + (int16_t)row), gray);
            } else {
                ink_rect_t r = ink_rect_make((int16_t)(x + ((int16_t)col * (int16_t)scale)),
                                             (int16_t)(y + ((int16_t)row * (int16_t)scale)),
                                             (int16_t)scale, (int16_t)scale);
                ink_canvas_fill_rect(c, &r, gray);
            }
        }
    }
}

static int16_t text_width(const char *s, uint8_t scale)
{
    return (int16_t)((int32_t)ink_str_len(s) * (int32_t)GLYPH_ADV * (int32_t)scale);
}

static void draw_text(ink_canvas_t *c, const char *s, int16_t x, int16_t y, uint8_t gray,
                      uint8_t scale)
{
    size_t i = 0u;

    if ((c == NULL) || (s == NULL)) {
        return;
    }
    while (s[i] != '\0') {
        draw_char(c, (uint8_t)s[i], x, y, gray, scale);
        x = (int16_t)(x + (int16_t)(GLYPH_ADV * scale));
        ++i;
    }
}

static void draw_border(ink_canvas_t *c, const ink_rect_t *r, uint8_t gray)
{
    ink_rect_t t;

    t = ink_rect_make(r->x, r->y, r->w, 1);
    ink_canvas_fill_rect(c, &t, gray);
    t = ink_rect_make(r->x, (int16_t)(r->y + r->h - 1), r->w, 1);
    ink_canvas_fill_rect(c, &t, gray);
    t = ink_rect_make(r->x, r->y, 1, r->h);
    ink_canvas_fill_rect(c, &t, gray);
    t = ink_rect_make((int16_t)(r->x + r->w - 1), r->y, 1, r->h);
    ink_canvas_fill_rect(c, &t, gray);
}

void ink_widget_list_init(ink_widget_list_t *l)
{
    if (l == NULL) {
        return;
    }
    ink_mem_set(l, 0, sizeof(*l));
}

ink_widget_t *ink_widget_add(ink_widget_list_t *l, ink_widget_type_t type, const ink_rect_t *rect,
                             uint16_t id)
{
    ink_widget_t *w;

    if ((l == NULL) || (rect == NULL)) {
        return NULL;
    }
    if (l->count >= INK_WIDGET_MAX) {
        return NULL;
    }
    w = &l->items[l->count];
    ink_mem_set(w, 0, sizeof(*w));
    w->type = type;
    w->rect = *rect;
    w->id = id;
    w->visible = true;
    w->enabled = true;
    w->gray = 0xFFu; /* 0xFF = 用主题默认前景 */
    w->max = 100u;
    l->count++;
    return w;
}

ink_widget_t *ink_widget_find(ink_widget_list_t *l, uint16_t id)
{
    uint8_t i;

    if (l == NULL) {
        return NULL;
    }
    for (i = 0; i < l->count; ++i) {
        if (l->items[i].id == id) {
            return &l->items[i];
        }
    }
    return NULL;
}

void ink_widget_draw_one(ink_canvas_t *c, const ink_widget_t *w, const ink_theme_t *theme)
{
    uint8_t fg;
    uint8_t bg;

    if ((c == NULL) || (w == NULL) || (theme == NULL) || !w->visible) {
        return;
    }
    fg = (w->gray != 0xFFu) ? w->gray : theme->ink;
    bg = theme->paper;
    if (w->selected) {
        /* 选中态 = 反白：墨水屏上这是最强的视觉强调，且不需要额外灰阶。 */
        uint8_t t = fg;
        fg = bg;
        bg = t;
    }
    if (!w->enabled) {
        fg = theme->ink3; /* 禁用态用三级灰 */
    }

    switch (w->type) {
    case INK_W_LABEL:
        draw_text(c, w->text, w->rect.x, w->rect.y, fg, 1u);
        break;

    case INK_W_BUTTON: {
        ink_canvas_fill_rect(c, &w->rect, bg);
        draw_border(c, &w->rect, fg);
        draw_text(c, w->text, (int16_t)(w->rect.x + 8),
                  (int16_t)(w->rect.y + ((w->rect.h - GLYPH_H) / 2)), fg, 1u);
        break;
    }

    case INK_W_LIST_ITEM: {
        ink_rect_t sep = ink_rect_make(w->rect.x, (int16_t)(w->rect.y + w->rect.h - 1), w->rect.w, 1);
        ink_canvas_fill_rect(c, &w->rect, bg);
        draw_text(c, w->text, (int16_t)(w->rect.x + 8), (int16_t)(w->rect.y + 8), fg, 1u);
        if (w->text2[0] != '\0') {
            draw_text(c, w->text2, (int16_t)(w->rect.x + 8),
                      (int16_t)(w->rect.y + 8 + GLYPH_H + 6), theme->ink2, 1u);
        }
        ink_canvas_fill_rect(c, &sep, theme->ink3);
        break;
    }

    case INK_W_GRID_ITEM: {
        ink_rect_t cover = ink_rect_make((int16_t)(w->rect.x + 8), (int16_t)(w->rect.y + 8),
                                         (int16_t)(w->rect.w - 16),
                                         (int16_t)(w->rect.h - 16 - GLYPH_H - 8));
        ink_canvas_fill_rect(c, &w->rect, bg);
        draw_border(c, &w->rect, fg);
        /* 封面占位：真实封面是 4bpp 灰度图（user/covers/<id>.inkc）。
         * 占位块用 --ink-4（ADR-11 的「占位」），不是 --card：
         * 卡片底是「有内容的面」，占位是「还没内容」，两者灰度必须能区分开。 */
        ink_canvas_fill_rect(c, &cover, theme->ink4);
        draw_text(c, w->text, (int16_t)(w->rect.x + 8),
                  (int16_t)(w->rect.y + w->rect.h - GLYPH_H - 6), fg, 1u);
        break;
    }

    case INK_W_SWITCH: {
        int16_t kw = (int16_t)(w->rect.w / 2);
        ink_rect_t knob;
        /* 关闭态轨道用 --ink-3（ADR-11 把「滑块轨道、禁用态」都归在 --ink-3）。
         * 原来用 --ink-4 是把「浅分隔/占位」当轨道用，语义错位。 */
        ink_canvas_fill_rect(c, &w->rect, (w->value != 0u) ? fg : theme->ink3);
        knob = ink_rect_make(
            (int16_t)(w->rect.x + ((w->value != 0u) ? (w->rect.w - kw) : 0) + 2),
            (int16_t)(w->rect.y + 2), (int16_t)(kw - 4), (int16_t)(w->rect.h - 4));
        ink_canvas_fill_rect(c, &knob, theme->paper);
        break;
    }

    case INK_W_SLIDER: {
        ink_rect_t track = ink_rect_make(w->rect.x, (int16_t)(w->rect.y + (w->rect.h / 2) - 2),
                                         w->rect.w, 4);
        uint8_t span = (w->max > w->min) ? (uint8_t)(w->max - w->min) : 1u;
        uint8_t v = w->value;
        int16_t fill_w;
        ink_rect_t fill;
        ink_rect_t knob;

        if (v > w->max) {
            v = w->max;
        }
        if (v < w->min) {
            v = w->min;
        }
        fill_w = (int16_t)(((int32_t)(v - w->min) * (int32_t)w->rect.w) / (int32_t)span);
        fill = ink_rect_make(track.x, track.y, fill_w, track.h);
        /* 轨道 = --ink-3（ADR-11）。--ink-4 只留给「浅分隔、占位」。 */
        ink_canvas_fill_rect(c, &track, theme->ink3);
        ink_canvas_fill_rect(c, &fill, fg);
        knob = ink_rect_make((int16_t)(track.x + fill_w - 4),
                             (int16_t)(w->rect.y + (w->rect.h / 2) - 8), 8, 16);
        ink_canvas_fill_rect(c, &knob, fg);
        break;
    }

    case INK_W_PROGRESS: {
        ink_rect_t fill;
        uint8_t v = (w->value > 100u) ? 100u : w->value;
        int16_t fill_w = (int16_t)(((int32_t)v * (int32_t)(w->rect.w - 2)) / 100);

        ink_canvas_fill_rect(c, &w->rect, bg);
        draw_border(c, &w->rect, fg);
        fill = ink_rect_make((int16_t)(w->rect.x + 1), (int16_t)(w->rect.y + 1), fill_w,
                             (int16_t)(w->rect.h - 2));
        ink_canvas_fill_rect(c, &fill, fg);
        break;
    }

    case INK_W_DIALOG: {
        ink_canvas_fill_rect(c, &w->rect, theme->paper);
        draw_border(c, &w->rect, theme->ink);
        draw_text(c, w->text, (int16_t)(w->rect.x + 16), (int16_t)(w->rect.y + 16), theme->ink, 2u);
        if (w->text2[0] != '\0') {
            draw_text(c, w->text2, (int16_t)(w->rect.x + 16),
                      (int16_t)(w->rect.y + 16 + (GLYPH_H * 2) + 12), theme->ink2, 1u);
        }
        break;
    }

    case INK_W_TOAST: {
        int16_t tw = text_width(w->text, 1u);
        int16_t x = (int16_t)(w->rect.x + ((w->rect.w - tw) / 2));
        ink_canvas_fill_rect(c, &w->rect, theme->ink);
        draw_text(c, w->text, x, (int16_t)(w->rect.y + ((w->rect.h - GLYPH_H) / 2)), theme->paper,
                  1u);
        break;
    }

    case INK_W_EMPTY_STATE: {
        int16_t tw = text_width(w->text, 2u);
        draw_text(c, w->text, (int16_t)(w->rect.x + ((w->rect.w - tw) / 2)),
                  (int16_t)(w->rect.y + (w->rect.h / 2) - GLYPH_H), theme->ink2, 2u);
        if (w->text2[0] != '\0') {
            int16_t tw2 = text_width(w->text2, 1u);
            draw_text(c, w->text2, (int16_t)(w->rect.x + ((w->rect.w - tw2) / 2)),
                      (int16_t)(w->rect.y + (w->rect.h / 2) + 8), theme->ink3, 1u);
        }
        break;
    }

    case INK_W_ERROR_STATE:
    default: {
        ink_canvas_fill_rect(c, &w->rect, theme->paper);
        draw_border(c, &w->rect, theme->ink);
        draw_text(c, w->text, (int16_t)(w->rect.x + 16), (int16_t)(w->rect.y + 16), theme->ink, 2u);
        if (w->text2[0] != '\0') {
            draw_text(c, w->text2, (int16_t)(w->rect.x + 16),
                      (int16_t)(w->rect.y + 16 + (GLYPH_H * 2) + 12), theme->ink3, 1u);
        }
        break;
    }
    }
}

void ink_widget_draw(ink_canvas_t *c, const ink_widget_list_t *l, const ink_theme_t *theme)
{
    uint8_t i;

    if ((c == NULL) || (l == NULL) || (theme == NULL)) {
        return;
    }
    /* 按添加顺序绘制：后添加的在上层。 */
    for (i = 0; i < l->count; ++i) {
        if (!l->items[i].visible) {
            continue;
        }
        ink_widget_draw_one(c, &l->items[i], theme);
        ink_canvas_mark_dirty(c, &l->items[i].rect);
    }
}

int32_t ink_widget_hit(const ink_widget_list_t *l, int16_t x, int16_t y)
{
    int32_t i;

    if (l == NULL) {
        return -1;
    }
    /* 从上层往下找：弹窗/Toast 压在列表上面时必须先命中它们。 */
    for (i = (int32_t)l->count - 1; i >= 0; --i) {
        const ink_widget_t *w = &l->items[i];
        if (!w->visible || !w->enabled) {
            continue;
        }
        if (ink_rect_contains(&w->rect, x, y)) {
            return (int32_t)w->id;
        }
    }
    return -1;
}

bool ink_widget_toggle(ink_widget_t *w)
{
    if ((w == NULL) || (w->type != INK_W_SWITCH) || !w->visible || !w->enabled) {
        return false;
    }
    w->value = (w->value != 0u) ? 0u : 1u;
    return true;
}
