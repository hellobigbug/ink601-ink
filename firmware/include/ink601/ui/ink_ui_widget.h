/* ink_ui_widget.h —— 组件（ADR-11 组件清单）
 *
 * 组件全部是「数据 + 绘制 + 命中」三件套，不含业务逻辑：
 * 业务在 app 层，组件只负责把状态画成 16 灰阶的像素并回答「点中了吗」。
 */
#ifndef INK601_UI_INK_UI_WIDGET_H
#define INK601_UI_INK_UI_WIDGET_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/svc/ink_svc_canvas.h"
#include "ink601/ui/ink_ui_theme.h"

#define INK_WIDGET_MAX 48u
#define INK_WIDGET_LABEL_MAX 64u

typedef enum {
    INK_W_LABEL = 0,
    INK_W_BUTTON,
    INK_W_LIST_ITEM,
    INK_W_GRID_ITEM,
    INK_W_SWITCH,
    INK_W_SLIDER,
    INK_W_PROGRESS,
    INK_W_DIALOG,
    INK_W_TOAST,
    INK_W_EMPTY_STATE,
    INK_W_ERROR_STATE,
    INK_W_TYPE_COUNT
} ink_widget_type_t;

typedef struct {
    ink_widget_type_t type;
    ink_rect_t rect;
    char text[INK_WIDGET_LABEL_MAX];
    char text2[INK_WIDGET_LABEL_MAX]; /* 副标题 / 错误详情 */
    uint8_t value;                    /* switch: 0/1；slider/progress: 0..100 */
    uint8_t min;
    uint8_t max;
    bool visible;
    bool enabled;
    bool selected; /* 反白选中态 */
    uint16_t id;   /* 业务侧标识，命中后回传 */
    uint8_t icon;  /* 图标资源 id，0 = 无 */
    uint8_t gray;  /* 文字灰度覆盖，0xFF = 用主题默认 */
} ink_widget_t;

typedef struct {
    ink_widget_t items[INK_WIDGET_MAX];
    uint8_t count;
} ink_widget_list_t;

void ink_widget_list_init(ink_widget_list_t *l);
ink_widget_t *ink_widget_add(ink_widget_list_t *l, ink_widget_type_t type, const ink_rect_t *rect,
                             uint16_t id);
ink_widget_t *ink_widget_find(ink_widget_list_t *l, uint16_t id);

/* 绘制：把整个列表画到画布上（按添加顺序，后添加的在上层）。
 * theme 决定前景/背景灰度，夜间模式无需组件内部特判。 */
void ink_widget_draw(ink_canvas_t *c, const ink_widget_list_t *l, const ink_theme_t *theme);

/* 命中测试：返回被点中的组件 id，没有返回 -1。后添加的优先（上层）。 */
int32_t ink_widget_hit(const ink_widget_list_t *l, int16_t x, int16_t y);

/* 单个组件绘制（ink_widget_draw 内部调用，也可单独用）。 */
void ink_widget_draw_one(ink_canvas_t *c, const ink_widget_t *w, const ink_theme_t *theme);

/* 切换 switch 状态；不可见/禁用返回 false。 */
bool ink_widget_toggle(ink_widget_t *w);

#endif /* INK601_UI_INK_UI_WIDGET_H */
