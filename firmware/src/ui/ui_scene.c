/* ui_scene.c —— 场景栈（ADR-12）
 *
 * 栈深上限 6 层是刻意的：墨水屏上「返回」是高频操作，深栈等于用户要按很多次；
 * 而且每层都可能持有一份排版缓存，再深只会在内存预算上出问题。
 */
#include "ink601/ui/ink_ui_scene.h"

void ink_scene_stack_init(ink_scene_stack_t *s)
{
    if (s == NULL) {
        return;
    }
    ink_mem_set(s, 0, sizeof(*s));
}

uint8_t ink_scene_depth(const ink_scene_stack_t *s)
{
    return (s == NULL) ? 0u : s->depth;
}

ink_scene_t *ink_scene_top(const ink_scene_stack_t *s)
{
    if ((s == NULL) || (s->depth == 0u)) {
        return NULL;
    }
    return s->stack[s->depth - 1u];
}

static void mark_full_dirty(ink_scene_stack_t *s)
{
    s->dirty = true;
    s->dirty_rect = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);
}

ink_err_t ink_scene_push(ink_scene_stack_t *s, ink_scene_t *scene, struct ink_app_ctx *ctx)
{
    ink_scene_t *top;

    if ((s == NULL) || (scene == NULL)) {
        return INK_ERR_ARG;
    }
    if (s->depth >= INK_SCENE_STACK_MAX) {
        return INK_ERR_OVERFLOW; /* 不做静默丢弃 */
    }
    top = ink_scene_top(s);
    if ((top != NULL) && (top->on_pause != NULL)) {
        top->on_pause(top);
    }
    scene->ctx = ctx;
    if (scene->on_create != NULL) {
        ink_err_t err = scene->on_create(scene, ctx);
        if (err != INK_OK) {
            return err;
        }
    }
    s->stack[s->depth] = scene;
    s->depth++;
    if (scene->on_resume != NULL) {
        scene->on_resume(scene);
    }
    /* 进场景默认整屏脏：墨水屏没有动画，场景切换靠刷新方式表达。 */
    mark_full_dirty(s);
    return INK_OK;
}

ink_err_t ink_scene_pop(ink_scene_stack_t *s)
{
    ink_scene_t *top;

    if ((s == NULL) || (s->depth == 0u)) {
        return INK_ERR_STATE;
    }
    top = s->stack[s->depth - 1u];
    if (top->on_pause != NULL) {
        top->on_pause(top);
    }
    if (top->on_destroy != NULL) {
        top->on_destroy(top);
    }
    s->depth--;
    s->stack[s->depth] = NULL;
    top = ink_scene_top(s);
    if ((top != NULL) && (top->on_resume != NULL)) {
        top->on_resume(top);
    }
    mark_full_dirty(s);
    return INK_OK;
}

void ink_scene_pop_to_root(ink_scene_stack_t *s)
{
    if (s == NULL) {
        return;
    }
    while (s->depth > 1u) {
        (void)ink_scene_pop(s);
    }
}

void ink_scene_dispatch_input(ink_scene_stack_t *s, const ink_input_t *ev)
{
    ink_scene_t *top = ink_scene_top(s);

    /* 只给栈顶场景：单前台应用，后台场景不参与输入。 */
    if ((top != NULL) && (ev != NULL) && (top->on_input != NULL)) {
        top->on_input(top, ev);
    }
}

void ink_scene_render(ink_scene_stack_t *s, ink_canvas_t *canvas)
{
    ink_scene_t *top = ink_scene_top(s);

    if ((top == NULL) || (canvas == NULL)) {
        return;
    }
    if (top->on_render != NULL) {
        top->on_render(top, canvas);
    }
}

void ink_scene_tick(ink_scene_stack_t *s, uint32_t dt_ms)
{
    ink_scene_t *top = ink_scene_top(s);

    if ((top != NULL) && (top->on_tick != NULL)) {
        top->on_tick(top, dt_ms);
    }
}

void ink_scene_mark_dirty(ink_scene_stack_t *s, const ink_rect_t *r)
{
    if ((s == NULL) || ink_rect_is_empty(r)) {
        return;
    }
    if (s->dirty) {
        s->dirty_rect = ink_rect_union(&s->dirty_rect, r);
    } else {
        s->dirty_rect = *r;
        s->dirty = true;
    }
}

bool ink_scene_is_dirty(const ink_scene_stack_t *s)
{
    return (s != NULL) && s->dirty;
}

ink_rect_t ink_scene_dirty_rect(const ink_scene_stack_t *s)
{
    if (s == NULL) {
        return ink_rect_make(0, 0, 0, 0);
    }
    return s->dirty_rect;
}

void ink_scene_clear_dirty(ink_scene_stack_t *s)
{
    if (s == NULL) {
        return;
    }
    s->dirty = false;
    s->dirty_rect = ink_rect_make(0, 0, 0, 0);
}
