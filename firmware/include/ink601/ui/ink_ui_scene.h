/* ink_ui_scene.h —— 场景栈（ADR-12）
 *
 * 场景栈最多 6 层，单前台应用。每个场景实现：
 *   on_create(ctx) / on_resume() / on_pause() / on_destroy()
 *   on_input(ev)  / on_render(canvas) / on_tick()
 *
 * 栈深上限是刻意的：墨水屏上「返回」是高频操作，深栈等于用户要按很多次，
 * 而且每层都可能持有一份排版缓存，6 层之外只会在内存预算上出问题。
 */
#ifndef INK601_UI_INK_UI_SCENE_H
#define INK601_UI_INK_UI_SCENE_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/svc/ink_svc_canvas.h"
#include "ink601/svc/ink_svc_input.h"
#include "ink601/ui/ink_ui_theme.h"

struct ink_app_ctx;
struct ink_scene;

typedef struct ink_scene {
    const char *name;
    void *priv; /* 场景私有状态，由 on_create 分配 */
    struct ink_app_ctx *ctx;
    ink_err_t (*on_create)(struct ink_scene *self, struct ink_app_ctx *ctx);
    void (*on_resume)(struct ink_scene *self);
    void (*on_pause)(struct ink_scene *self);
    void (*on_destroy)(struct ink_scene *self);
    void (*on_input)(struct ink_scene *self, const ink_input_t *ev);
    void (*on_render)(struct ink_scene *self, ink_canvas_t *canvas);
    void (*on_tick)(struct ink_scene *self, uint32_t dt_ms);
    bool full_refresh_on_enter; /* 进场景时需要整屏全刷（黑闪） */
} ink_scene_t;

typedef struct {
    ink_scene_t *stack[INK_SCENE_STACK_MAX];
    uint8_t depth;
    bool dirty;
    ink_rect_t dirty_rect;
} ink_scene_stack_t;

void ink_scene_stack_init(ink_scene_stack_t *s);
uint8_t ink_scene_depth(const ink_scene_stack_t *s);
ink_scene_t *ink_scene_top(const ink_scene_stack_t *s);

/* 压栈：超过 6 层返回 INK_ERR_OVERFLOW，不做静默丢弃。
 * ctx 会写进 scene->ctx，供场景回调取用。 */
ink_err_t ink_scene_push(ink_scene_stack_t *s, ink_scene_t *scene, struct ink_app_ctx *ctx);
ink_err_t ink_scene_pop(ink_scene_stack_t *s);
/* 回到根场景（清空除栈底外的所有层）。 */
void ink_scene_pop_to_root(ink_scene_stack_t *s);

/* 输入分发：只给栈顶场景。 */
void ink_scene_dispatch_input(ink_scene_stack_t *s, const ink_input_t *ev);
/* 渲染：只画栈顶场景。 */
void ink_scene_render(ink_scene_stack_t *s, ink_canvas_t *canvas);
/* 定时推进：只给栈顶场景。 */
void ink_scene_tick(ink_scene_stack_t *s, uint32_t dt_ms);

/* 脏区上报：场景在 on_render 里调用。 */
void ink_scene_mark_dirty(ink_scene_stack_t *s, const ink_rect_t *r);
bool ink_scene_is_dirty(const ink_scene_stack_t *s);
ink_rect_t ink_scene_dirty_rect(const ink_scene_stack_t *s);
void ink_scene_clear_dirty(ink_scene_stack_t *s);

#endif /* INK601_UI_INK_UI_SCENE_H */
