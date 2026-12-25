/* app_home.c —— 首页组件桌面（ADR-17）
 *
 * 配置全部是纯函数（默认 / 设槽 / 交换 / 循环样式 / 天气态），可完整单测；
 * 只有 load/save 碰 NVM。场景本身只负责把配置画成组件位。
 */
#include "ink601/app/ink_app_home.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/ui/ink_ui_widget.h"
#include "ink601/ink_log.h"

#define HOME_ID_SLOT_L 0x0300u
#define HOME_ID_SLOT_R 0x0301u
#define HOME_ID_CONTINUE 0x0302u
#define HOME_ID_STATS 0x0303u
#define HOME_SLOT_Y 96
#define HOME_SLOT_H 320
#define HOME_GAP 24

static ink_scene_t s_home_scene;
static ink_home_config_t s_cfg;
static bool s_inited;

void ink_home_default(ink_home_config_t *c)
{
    if (c == NULL) {
        return;
    }
    ink_mem_set(c, 0, sizeof(*c));
    c->dual = false;
    c->slot[INK_HOME_SLOT_LEFT] = INK_HOME_W_CLOCK_WIDE;
    c->slot[INK_HOME_SLOT_RIGHT] = INK_HOME_W_CLOCK_WIDE;
    c->swapped = false;
    c->bg = INK_HOME_BG_WHITE;
    c->signature[0] = '\0';
}

bool ink_home_is_clock(ink_home_widget_type_t t)
{
    return (t >= INK_HOME_W_CLOCK_WIDE) && (t <= INK_HOME_W_CLOCK_LACE);
}

bool ink_home_is_weather(ink_home_widget_type_t t)
{
    return (t >= INK_HOME_W_WEATHER_STD) && (t <= INK_HOME_W_WEATHER_WIDE);
}

ink_err_t ink_home_set_slot(ink_home_config_t *c, ink_home_slot_t slot,
                            ink_home_widget_type_t type)
{
    if (c == NULL) {
        return INK_ERR_ARG;
    }
    if (((int)slot < 0) || ((int)slot >= (int)INK_HOME_SLOT_COUNT)) {
        return INK_ERR_RANGE;
    }
    if (((int)type < 0) || ((int)type >= (int)INK_HOME_W_TYPE_COUNT)) {
        return INK_ERR_RANGE;
    }
    c->slot[slot] = type;
    return INK_OK;
}

void ink_home_swap(ink_home_config_t *c)
{
    ink_home_widget_type_t tmp;

    if (c == NULL) {
        return;
    }
    /* 交换 = 真换两个槽位的内容，而不是只翻一个 bool：
     * 只有一个真源（slot[]），swapped 只是「上一次操作是交换」的记录，
     * 这样 load/save 不会出现「bool 与内容不一致」的中间态。 */
    tmp = c->slot[INK_HOME_SLOT_LEFT];
    c->slot[INK_HOME_SLOT_LEFT] = c->slot[INK_HOME_SLOT_RIGHT];
    c->slot[INK_HOME_SLOT_RIGHT] = tmp;
    c->swapped = !c->swapped;
}

ink_home_widget_type_t ink_home_cycle_style(ink_home_config_t *c, ink_home_slot_t slot)
{
    ink_home_widget_type_t cur;
    ink_home_widget_type_t nxt;

    if ((c == NULL) || ((int)slot < 0) || ((int)slot >= (int)INK_HOME_SLOT_COUNT)) {
        return INK_HOME_W_CLOCK_WIDE;
    }
    cur = c->slot[slot];
    nxt = cur;
    if (ink_home_is_clock(cur)) {
        nxt = (cur == INK_HOME_W_CLOCK_LACE) ? INK_HOME_W_CLOCK_WIDE
                                             : (ink_home_widget_type_t)((int)cur + 1);
    } else if (ink_home_is_weather(cur)) {
        nxt = (cur == INK_HOME_W_WEATHER_WIDE) ? INK_HOME_W_WEATHER_STD
                                               : (ink_home_widget_type_t)((int)cur + 1);
    }
    /* 封面族只有一个样式，循环后仍是它自己 —— 返回值不变，UI 就不必重绘。 */
    c->slot[slot] = nxt;
    return nxt;
}

uint8_t ink_home_bg_gray(ink_home_bg_t bg)
{
    /* ADR-11：--paper = G15，--surface = G13。首页不是阅读页，
     * 所以浅灰底是默认推荐值，白底只是可选项。 */
    return (bg == INK_HOME_BG_LIGHT_GRAY) ? 13u : 15u;
}

ink_home_weather_state_t ink_home_weather_state(bool ble_agent, bool has_data, uint32_t data_age_s)
{
    if (!ble_agent) {
        /* 无代理优先于缓存：代理断了之后旧数据已经没有来源保证，
         * 继续显示会让用户以为「刚才就是这个温度」。 */
        return INK_HOME_WEATHER_NO_AGENT;
    }
    if (!has_data) {
        return INK_HOME_WEATHER_NO_AGENT;
    }
    return (data_age_s > INK_HOME_WEATHER_STALE_S) ? INK_HOME_WEATHER_STALE
                                                   : INK_HOME_WEATHER_OK;
}

const char *ink_home_weather_text(ink_home_weather_state_t st)
{
    switch (st) {
    case INK_HOME_WEATHER_OK:
        return "天气";
    case INK_HOME_WEATHER_STALE:
        return "数据已过期";
    case INK_HOME_WEATHER_NO_AGENT:
    default:
        return "未连接"; /* 绝不能是空串：空白会被读成「没有天气」 */
    }
}

void ink_home_signature_set(ink_home_config_t *c, const char *sig)
{
    if (c == NULL) {
        return;
    }
    if (sig == NULL) {
        c->signature[0] = '\0';
        return;
    }
    /* 超长直接截断成空：签名是装饰性文字，截一半的签名比不显示更难看。 */
    if (ink_str_copy(c->signature, sizeof(c->signature), sig) != INK_OK) {
        c->signature[0] = '\0';
    }
}

bool ink_home_signature_visible(const ink_home_config_t *c)
{
    return (c != NULL) && (c->signature[0] != '\0');
}

/* ---- NVM ---- */

static void kv_put_u8(uint16_t key, uint8_t v)
{
    (void)ink_nvm_set(key, &v, 1u);
}

static uint8_t kv_get_u8(uint16_t key, uint8_t fallback)
{
    uint8_t v = fallback;

    if (ink_nvm_get(key, &v, 1u, NULL) != INK_OK) {
        return fallback;
    }
    return v;
}

ink_err_t ink_home_save(const ink_home_config_t *c)
{
    if (c == NULL) {
        return INK_ERR_ARG;
    }
    kv_put_u8(INK_KV_HOME_DUAL, c->dual ? 1u : 0u);
    kv_put_u8(INK_KV_HOME_SLOT_LEFT, (uint8_t)c->slot[INK_HOME_SLOT_LEFT]);
    kv_put_u8(INK_KV_HOME_SLOT_RIGHT, (uint8_t)c->slot[INK_HOME_SLOT_RIGHT]);
    kv_put_u8(INK_KV_HOME_SWAPPED, c->swapped ? 1u : 0u);
    kv_put_u8(INK_KV_HOME_BG, (uint8_t)c->bg);
    /* 签名连同结尾的 NUL 一起存：NVM 不接受 len == 0，
     * 存 NUL 能让「空签名」与「没存过」在读回来时都得到空串。 */
    (void)ink_nvm_set(INK_KV_HOME_SIGNATURE, c->signature,
                      (uint16_t)(ink_str_len(c->signature) + 1u));
    return ink_nvm_flush();
}

ink_err_t ink_home_load(ink_home_config_t *c)
{
    uint8_t raw;

    if (c == NULL) {
        return INK_ERR_ARG;
    }
    ink_home_default(c);
    if (ink_nvm_count() == 0u) {
        return INK_ERR_EMPTY;
    }
    c->dual = (kv_get_u8(INK_KV_HOME_DUAL, 0u) != 0u);
    /* 组件类型来自 NVM，可能是被写坏的野值：越界一律回落到默认，
     * 绝不让野值流进渲染层变成「未知组件」。 */
    raw = kv_get_u8(INK_KV_HOME_SLOT_LEFT, (uint8_t)INK_HOME_W_CLOCK_WIDE);
    c->slot[INK_HOME_SLOT_LEFT] = (raw < (uint8_t)INK_HOME_W_TYPE_COUNT)
                                      ? (ink_home_widget_type_t)raw
                                      : INK_HOME_W_CLOCK_WIDE;
    raw = kv_get_u8(INK_KV_HOME_SLOT_RIGHT, (uint8_t)INK_HOME_W_CLOCK_WIDE);
    c->slot[INK_HOME_SLOT_RIGHT] = (raw < (uint8_t)INK_HOME_W_TYPE_COUNT)
                                       ? (ink_home_widget_type_t)raw
                                       : INK_HOME_W_CLOCK_WIDE;
    c->swapped = (kv_get_u8(INK_KV_HOME_SWAPPED, 0u) != 0u);
    raw = kv_get_u8(INK_KV_HOME_BG, (uint8_t)INK_HOME_BG_WHITE);
    c->bg = (raw <= (uint8_t)INK_HOME_BG_LIGHT_GRAY) ? (ink_home_bg_t)raw : INK_HOME_BG_WHITE;
    if (ink_nvm_get(INK_KV_HOME_SIGNATURE, c->signature, (uint16_t)sizeof(c->signature), NULL) !=
        INK_OK) {
        c->signature[0] = '\0';
    }
    c->signature[INK_HOME_SIGNATURE_MAX - 1u] = '\0';
    return INK_OK;
}

/* ---- 场景 ---- */

static const ink_theme_t *theme_of(const struct ink_app_ctx *ctx)
{
    return ((ctx != NULL) && ctx->night_mode) ? ink_theme_night() : ink_theme_default();
}

static const char *widget_title(ink_home_widget_type_t t, bool ble_agent)
{
    if (ink_home_is_clock(t)) {
        return "时钟";
    }
    if (ink_home_is_weather(t)) {
        /* 天气组件在无 BLE 代理时显示「未连接」，不是空白（ADR-17）。 */
        return ink_home_weather_text(ink_home_weather_state(ble_agent, false, 0u));
    }
    return "继续阅读";
}

static void home_build_ui(ink_widget_list_t *ui, const struct ink_app_ctx *ctx)
{
    ink_rect_t r;
    ink_widget_t *w;
    uint16_t id;
    bool agent = (ctx != NULL) && ctx->ble_connected;

    ink_widget_list_init(ui);
    if (s_cfg.dual) {
        int16_t half = (int16_t)((INK_HW_PANEL_VISIBLE_W - 64 - HOME_GAP) / 2);
        r = ink_rect_make(32, HOME_SLOT_Y, half, HOME_SLOT_H);
        id = HOME_ID_SLOT_L;
        w = ink_widget_add(ui, INK_W_GRID_ITEM, &r, id);
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text),
                               widget_title(s_cfg.slot[INK_HOME_SLOT_LEFT], agent));
        }
        r = ink_rect_make((int16_t)(32 + half + HOME_GAP), HOME_SLOT_Y, half, HOME_SLOT_H);
        w = ink_widget_add(ui, INK_W_GRID_ITEM, &r, HOME_ID_SLOT_R);
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text),
                               widget_title(s_cfg.slot[INK_HOME_SLOT_RIGHT], agent));
        }
    } else {
        r = ink_rect_make(32, HOME_SLOT_Y, (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), HOME_SLOT_H);
        w = ink_widget_add(ui, INK_W_GRID_ITEM, &r, HOME_ID_SLOT_L);
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text),
                               widget_title(s_cfg.slot[INK_HOME_SLOT_LEFT], agent));
        }
    }
    /* 「继续阅读」与「阅读记录」是首页的固定承载项，不随组件配置变（ADR-17）。 */
    r = ink_rect_make(32, (int16_t)(HOME_SLOT_Y + HOME_SLOT_H + HOME_GAP),
                      (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 96);
    w = ink_widget_add(ui, INK_W_LIST_ITEM, &r, HOME_ID_CONTINUE);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), "继续阅读");
    }
    r = ink_rect_make(32, (int16_t)(HOME_SLOT_Y + HOME_SLOT_H + HOME_GAP + 112),
                      (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 96);
    w = ink_widget_add(ui, INK_W_LIST_ITEM, &r, HOME_ID_STATS);
    if (w != NULL) {
        (void)ink_str_copy(w->text, sizeof(w->text), "阅读记录");
    }
}

static ink_err_t home_on_create(struct ink_scene *self, struct ink_app_ctx *ctx)
{
    INK_UNUSED(self);
    INK_UNUSED(ctx);
    if (ink_home_load(&s_cfg) == INK_ERR_EMPTY) {
        ink_home_default(&s_cfg);
    }
    s_inited = true;
    return INK_OK;
}

static void home_on_render(struct ink_scene *self, ink_canvas_t *canvas)
{
    ink_widget_list_t ui;
    ink_rect_t page = ink_rect_make(0, 0, INK_HW_PANEL_VISIBLE_W, INK_HW_PANEL_VISIBLE_H);

    if (!s_inited) {
        ink_home_default(&s_cfg);
    }
    /* 底色是首页配置的一部分：白 / 浅灰（ADR-11 的 --paper / --surface）。 */
    ink_canvas_fill_rect(canvas, &page, ink_home_bg_gray(s_cfg.bg));
    home_build_ui(&ui, self->ctx);
    ink_widget_draw(canvas, &ui, theme_of(self->ctx));
}

static void home_on_input(struct ink_scene *self, const ink_input_t *ev)
{
    ink_widget_list_t ui;
    int32_t id;

    INK_UNUSED(self);
    if ((ev == NULL) || (ev->type != INK_EV_TAP)) {
        return;
    }
    home_build_ui(&ui, self->ctx);
    id = ink_widget_hit(&ui, ev->x, ev->y);
    if ((id == (int32_t)HOME_ID_SLOT_L) || (id == (int32_t)HOME_ID_SLOT_R)) {
        /* 长按才换样式（ADR-17），单击只把游标停在这里；骨架阶段先落成
         * 「点一下切样式」，让这条路径可被测试覆盖。 */
        (void)ink_home_cycle_style(&s_cfg, (id == (int32_t)HOME_ID_SLOT_L)
                                             ? INK_HOME_SLOT_LEFT
                                             : INK_HOME_SLOT_RIGHT);
        (void)ink_home_save(&s_cfg);
    }
}

ink_scene_t *ink_app_home_create(ink_app_ctx_t *ctx)
{
    if (!s_inited) {
        ink_home_default(&s_cfg);
    }
    s_home_scene.name = "home";
    s_home_scene.priv = &s_cfg;
    s_home_scene.ctx = ctx;
    s_home_scene.on_create = home_on_create;
    s_home_scene.on_render = home_on_render;
    s_home_scene.on_input = home_on_input;
    /* 首页是根场景：进首页必须整屏全刷，否则上一个场景的版式残影会留在组件位上。 */
    s_home_scene.full_refresh_on_enter = true;
    return &s_home_scene;
}
