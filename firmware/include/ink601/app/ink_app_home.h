/* ink_app_home.h —— 首页 = 可配置组件桌面（ADR-17）
 *
 * 首页不是固定布局，而是**组件网格**；开机 / 返回根场景先到首页，而不是直接进书架。
 * 组件选择、左右顺序、底色、状态栏签名全部存 NVM（KV 键 0x07xx 段）。
 *
 * 天气组件必须区分「有数据 / 数据过期 / 无 BLE 代理」三态：
 * 无代理时显示「未连接」而不是空白 —— 空白会被读成「天气是空的」，
 * 而实际上是「手机没连上」，这两种情况用户该做的事完全不同。
 */
#ifndef INK601_APP_INK_APP_HOME_H
#define INK601_APP_INK_APP_HOME_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/app/ink_app.h"

typedef enum {
    INK_HOME_W_CLOCK_WIDE = 0, /* 时钟 · 宽版 */
    INK_HOME_W_CLOCK_DIAL,     /* 时钟 · 圆盘 */
    INK_HOME_W_CLOCK_DOTS,     /* 时钟 · 点阵 */
    INK_HOME_W_CLOCK_LACE,     /* 时钟 · 花边 */
    INK_HOME_W_WEATHER_STD,    /* 天气 · 标准 */
    INK_HOME_W_WEATHER_DOTS,   /* 天气 · 点阵 */
    INK_HOME_W_WEATHER_WIDE,   /* 天气 · 宽版 */
    INK_HOME_W_COVER,          /* 书籍封面：最近阅读的书封 + 书名 + 进度 */
    INK_HOME_W_TYPE_COUNT
} ink_home_widget_type_t;

typedef enum {
    INK_HOME_SLOT_LEFT = 0,
    INK_HOME_SLOT_RIGHT = 1,
    INK_HOME_SLOT_COUNT = 2
} ink_home_slot_t;

typedef enum {
    INK_HOME_BG_WHITE = 0,     /* --paper  G15 */
    INK_HOME_BG_LIGHT_GRAY = 1 /* --surface G13（ADR-11 页面底） */
} ink_home_bg_t;

/* 天气组件的三种明确状态。返回枚举而不是 bool：UI 要画的东西不一样
 * （有数据画温度，过期画灰字 + 刷新提示，无代理画「未连接」）。 */
typedef enum {
    INK_HOME_WEATHER_OK = 0,      /* 有 BLE 代理且数据新鲜 */
    INK_HOME_WEATHER_STALE = 1,   /* 有缓存但已过期 */
    INK_HOME_WEATHER_NO_AGENT = 2  /* 无 BLE 代理 → 显示「未连接」 */
} ink_home_weather_state_t;

typedef struct {
    bool dual;                                  /* false = 单组件（占满） */
    ink_home_widget_type_t slot[INK_HOME_SLOT_COUNT];
    bool swapped;                               /* 左右是否交换 */
    ink_home_bg_t bg;
    char signature[INK_HOME_SIGNATURE_MAX];     /* 状态栏签名，空串 = 不显示 */
} ink_home_config_t;

/* 纯函数：默认配置（单组件 · 时钟宽版 · 白底 · 无签名）。 */
void ink_home_default(ink_home_config_t *c);

/* 组件族判定（纯函数）：时钟 / 天气 / 封面。切换样式时只在同族内循环。 */
bool ink_home_is_clock(ink_home_widget_type_t t);
bool ink_home_is_weather(ink_home_widget_type_t t);

/* 纯函数：把 slot 设为指定类型。越界返回 INK_ERR_RANGE。 */
ink_err_t ink_home_set_slot(ink_home_config_t *c, ink_home_slot_t slot,
                            ink_home_widget_type_t type);

/* 纯函数：左右交换。单组件状态下无意义但仍可调用（幂等翻转 swapped）。 */
void ink_home_swap(ink_home_config_t *c);

/* 纯函数：在**同族**内切到下一个样式。返回切换后的类型。
 * 为什么不同族互串：用户长按一个时钟组件，期望看到的是「换个时钟的样子」，
 * 而不是「时钟突然变成天气」—— 后者等于把组件换掉了，那是另一个入口。 */
ink_home_widget_type_t ink_home_cycle_style(ink_home_config_t *c, ink_home_slot_t slot);

/* 纯函数：底色 → 16 级灰度值（白 = 15，浅灰 = 13）。 */
uint8_t ink_home_bg_gray(ink_home_bg_t bg);

/* 纯函数：天气态判定。ble_agent = BLE 手机代理是否在线；
 * has_data = 本地是否有缓存；data_age_s = 缓存年龄（秒）。 */
ink_home_weather_state_t ink_home_weather_state(bool ble_agent, bool has_data, uint32_t data_age_s);
/* 纯函数：天气态文案。NO_AGENT 必须是「未连接」而不是空串。 */
const char *ink_home_weather_text(ink_home_weather_state_t st);

/* 状态栏签名：空串 / NULL 表示不显示（ADR-11：留空不显示）。 */
void ink_home_signature_set(ink_home_config_t *c, const char *sig);
bool ink_home_signature_visible(const ink_home_config_t *c);

/* NVM 读写。读不到返回 INK_ERR_EMPTY 且 c 保持默认值。 */
ink_err_t ink_home_load(ink_home_config_t *c);
ink_err_t ink_home_save(const ink_home_config_t *c);

/* 场景入口。 */
ink_scene_t *ink_app_home_create(ink_app_ctx_t *ctx);

#endif /* INK601_APP_INK_APP_HOME_H */
