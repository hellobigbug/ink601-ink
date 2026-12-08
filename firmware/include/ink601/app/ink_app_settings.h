/* ink_app_settings.h —— 设置（ADR-08/09/11 的用户可见项）
 *
 * 设置项全部落在 NVM KV 里，改完立即生效，不需要重启
 * （原厂切语言要写 NVM 后重启，10 s+，ADR-11 已改为热切换 + 一次全刷）。
 */
#ifndef INK601_APP_INK_APP_SETTINGS_H
#define INK601_APP_INK_APP_SETTINGS_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/app/ink_app.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/drv/ink_drv_frontlight.h"

typedef enum {
    INK_SET_FONT_SIZE = 0,
    INK_SET_LINE_HEIGHT,
    INK_SET_MARGIN,
    INK_SET_JUSTIFY,
    INK_SET_NIGHT_MODE,
    INK_SET_AUTO_PAGE,
    INK_SET_LANGUAGE,
    INK_SET_BL_BRIGHT,
    INK_SET_BL_CT,
    INK_SET_BL_GAMMA,
    INK_SET_TOUCH_WAKE,
    INK_SET_PM_TIMEOUT,
    INK_SET_MANUAL_FULL, /* 「研墨」：手动全刷入口之一（ADR-21） */
    INK_SET_ITEM_COUNT
} ink_settings_item_t;

typedef struct {
    uint16_t font_size;
    uint16_t line_height;
    uint16_t margin;
    uint8_t justify;
    uint8_t night_mode;
    uint32_t auto_page_ms;
    uint8_t language; /* 0=zh 1=en */
    ink_bl_state_t bl;
    uint8_t touch_wake;
    uint32_t pm_light_ms;
    uint32_t pm_deep_ms;
    uint32_t pm_standby_ms;
} ink_settings_t;

void ink_settings_default(ink_settings_t *s);
/* 载入/保存：走 NVM KV 容器（带 CRC）。 */
ink_err_t ink_settings_load(ink_settings_t *s);
ink_err_t ink_settings_save(const ink_settings_t *s);

/* 纯函数：把设置项索引映射成 KV key（测试用）。 */
uint16_t ink_settings_kv_key(ink_settings_item_t item);

/* 纯函数：设置项标题（UI 用）。 */
const char *ink_settings_title(ink_settings_item_t item);

/* 纯函数：中英双语标题 / 硬件限制说明（表在 app_settings_ext.c）。
 * 「触摸唤醒」「研墨」这类项的代价必须写在副标题里 —— 用户看到的是一个开关，
 * 但它背后的代价（深睡电流变高 / 一次黑闪）不写出来就等于隐瞒。 */
const char *ink_settings_item_title(ink_settings_item_t item, bool en);
const char *ink_settings_item_note(ink_settings_item_t item, bool en);

/* ADR-21 手动全刷的第三个入口（另两个是快捷面板与电源键长按）。
 * 只登记请求，真正的送显在主循环里做 —— 「省去重复绘制」要求它不触发重渲染。 */
void ink_settings_manual_full(void);
/* 电源键长按是否触发手动全刷（可配，存 NVM）。 */
bool ink_settings_power_long_full(void);
void ink_settings_set_power_long_full(bool on);

/* 切换语言：热切换 + 一次全刷，不重启。 */
void ink_settings_set_language(ink_settings_t *s, uint8_t lang);
bool ink_settings_language_changed(const ink_settings_t *s, uint8_t new_lang);

ink_scene_t *ink_app_settings_create(ink_app_ctx_t *ctx);

#endif /* INK601_APP_INK_APP_SETTINGS_H */
