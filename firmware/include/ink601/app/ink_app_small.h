/* ink_app_small.h —— 小应用：日历 / 计算器 / 待机壁纸 / 阅读统计 / 看图
 *
 * 计算器的表达式求值是**真实实现**（纯函数、可单测），不是桩：
 * 一个连算术都算错的阅读器比没有计算器更糟。
 */
#ifndef INK601_APP_INK_APP_SMALL_H
#define INK601_APP_INK_APP_SMALL_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/app/ink_app.h"

/* ---- 日历（纯函数） ---- */
bool ink_cal_is_leap(uint16_t year);
uint8_t ink_cal_days_in_month(uint16_t year, uint8_t month);
/* 星期：0 = 周日 .. 6 = 周六（Zeller 公式）。 */
uint8_t ink_cal_weekday(uint16_t year, uint8_t month, uint8_t day);

/* ---- 计算器（纯函数） ----
 * 定点 6 位小数（micro）。支持 + - * / ( ) 与小数点。
 * 错误：语法错误 INK_ERR_FORMAT、除零 INK_ERR_RANGE、括号不匹配 INK_ERR_FORMAT。 */
ink_err_t ink_calc_eval(const char *expr, int64_t *out_micro);
ink_err_t ink_calc_format(int64_t micro, char *out, size_t cap);

/* ---- 阅读统计 ---- */
typedef struct {
    uint32_t day_key; /* 距 1970 的天数 */
    uint32_t read_seconds;
    uint32_t pages;
    uint32_t total_seconds;
    uint32_t total_pages;
} ink_stats_t;

void ink_stats_init(ink_stats_t *s);
void ink_stats_add(ink_stats_t *s, uint32_t day_key, uint32_t seconds, uint32_t pages);
uint32_t ink_stats_avg_seconds_per_page(const ink_stats_t *s);

/* ---- 待机壁纸 ---- */
typedef struct {
    uint16_t w;
    uint16_t h;
    const uint8_t *bmp4; /* 4bpp 灰度 */
    bool show_clock;
} ink_wallpaper_t;

ink_err_t ink_standby_set_wallpaper(ink_wallpaper_t *wp);
const ink_wallpaper_t *ink_standby_wallpaper(void);

/* ---- 看图 ---- */
typedef struct {
    uint16_t w;
    uint16_t h;
    uint8_t *bmp4;
    uint8_t zoom; /* 100 = 1:1 */
    int16_t off_x;
    int16_t off_y;
} ink_viewer_t;

ink_err_t ink_viewer_open(ink_viewer_t *v, uint8_t *bmp4, uint16_t w, uint16_t h);
void ink_viewer_zoom(ink_viewer_t *v, int8_t delta);
void ink_viewer_pan(ink_viewer_t *v, int16_t dx, int16_t dy);

ink_scene_t *ink_app_calendar_create(ink_app_ctx_t *ctx);
ink_scene_t *ink_app_calculator_create(ink_app_ctx_t *ctx);
ink_scene_t *ink_app_standby_create(ink_app_ctx_t *ctx);
ink_scene_t *ink_app_stats_create(ink_app_ctx_t *ctx);
ink_scene_t *ink_app_viewer_create(ink_app_ctx_t *ctx);

#endif /* INK601_APP_INK_APP_SMALL_H */
