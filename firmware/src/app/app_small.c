/* app_small.c —— 小应用纯函数：日历 / 阅读统计 / 待机壁纸 / 看图
 *
 * 计算器在 app_calc.c（表达式求值器有 ~300 行，自成一格）。
 * 场景实现（5 个 create）在 app_small_ui.c。这里只放能脱离硬件单测的部分。
 */
#include "ink601/app/ink_app_small.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/ink_log.h"

/* ---------------- 日历 ---------------- */

bool ink_cal_is_leap(uint16_t year)
{
    uint32_t y = (uint32_t)year;
    return (((y % 4u) == 0u) && ((y % 100u) != 0u)) || ((y % 400u) == 0u);
}

uint8_t ink_cal_days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t k_days[12] = {31u, 28u, 31u, 30u, 31u, 30u,
                                       31u, 31u, 30u, 31u, 30u, 31u};

    if ((month < 1u) || (month > 12u)) {
        return 0u;
    }
    if ((month == 2u) && ink_cal_is_leap(year)) {
        return 29u;
    }
    return k_days[month - 1u];
}

uint8_t ink_cal_weekday(uint16_t year, uint8_t month, uint8_t day)
{
    int32_t y = (int32_t)year;
    int32_t m = (int32_t)month;
    int32_t q = (int32_t)day;
    int32_t h;

    if ((year < 1u) || (m < 1) || (m > 12) || (q < 1) || (q > 31)) {
        return 0xFFu; /* 非法日期：返回哨兵值而不是「猜一个」 */
    }
    if (m < 3) {
        m += 12;
        y -= 1;
    }
    /* Zeller：h = 0 是周六、1 是周日 …… 6 是周五；平移成 0 = 周日。 */
    h = (q + ((13 * (m + 1)) / 5) + y + (y / 4) - (y / 100) + (y / 400)) % 7;
    return (uint8_t)((h + 6) % 7);
}

/* ---------------- 阅读统计 ---------------- */

void ink_stats_init(ink_stats_t *s)
{
    if (s != NULL) {
        ink_mem_set(s, 0, sizeof(*s));
    }
}

void ink_stats_add(ink_stats_t *s, uint32_t day_key, uint32_t seconds, uint32_t pages)
{
    if (s == NULL) {
        return;
    }
    if (day_key != s->day_key) {
        /* 跨天只清日桶：历史总量要留着，否则「本周读了多久」永远是 0。 */
        s->day_key = day_key;
        s->read_seconds = 0u;
        s->pages = 0u;
    }
    s->read_seconds += seconds;
    s->pages += pages;
    s->total_seconds += seconds;
    s->total_pages += pages;
}

uint32_t ink_stats_avg_seconds_per_page(const ink_stats_t *s)
{
    if ((s == NULL) || (s->total_pages == 0u)) {
        return 0u; /* 0 页时不做除法：界面上显示「—」比显示 0 更诚实 */
    }
    return s->total_seconds / s->total_pages;
}

/* ---------------- 待机壁纸 ---------------- */

static ink_wallpaper_t s_wallpaper;

ink_err_t ink_standby_set_wallpaper(ink_wallpaper_t *wp)
{
    if ((wp == NULL) || (wp->bmp4 == NULL)) {
        return INK_ERR_ARG;
    }
    if ((wp->w == 0u) || (wp->h == 0u)) {
        return INK_ERR_RANGE;
    }
    /* bmp4 是借用指针：调用方必须保证它在 standby 场景存活期间有效。
     * 不做拷贝是因为壁纸最大 391 KB，拷一份等于白占一块 PSRAM。 */
    s_wallpaper = *wp;
    return INK_OK;
}

const ink_wallpaper_t *ink_standby_wallpaper(void)
{
    return &s_wallpaper;
}

/* ---------------- 看图 ---------------- */

ink_err_t ink_viewer_open(ink_viewer_t *v, uint8_t *bmp4, uint16_t w, uint16_t h)
{
    if ((v == NULL) || (bmp4 == NULL)) {
        return INK_ERR_ARG;
    }
    if ((w == 0u) || (h == 0u)) {
        return INK_ERR_RANGE;
    }
    v->w = w;
    v->h = h;
    v->bmp4 = bmp4;
    v->zoom = 100u;
    v->off_x = 0;
    v->off_y = 0;
    return INK_OK;
}

void ink_viewer_zoom(ink_viewer_t *v, int8_t delta)
{
    int32_t z;

    if (v == NULL) {
        return;
    }
    z = (int32_t)v->zoom + (int32_t)delta;
    /* zoom 是 uint8_t，上限只能到 250（2.5 倍）；下限 25（0.25 倍），
     * 再小图片就只剩几个像素，用户只会以为图坏了。 */
    z = INK_CLAMP(z, 25, 250);
    v->zoom = (uint8_t)z;
}

void ink_viewer_pan(ink_viewer_t *v, int16_t dx, int16_t dy)
{
    int32_t sw;
    int32_t sh;
    int32_t lim_x;
    int32_t lim_y;
    int32_t ox;
    int32_t oy;

    if (v == NULL) {
        return;
    }
    sw = ((int32_t)v->w * (int32_t)v->zoom) / 100;
    sh = ((int32_t)v->h * (int32_t)v->zoom) / 100;
    if (sw > 32767) {
        sw = 32767;
    }
    if (sh > 32767) {
        sh = 32767;
    }
    lim_x = (sw > 0) ? (sw - 1) : 0;
    lim_y = (sh > 0) ? (sh - 1) : 0;
    ox = (int32_t)v->off_x + (int32_t)dx;
    oy = (int32_t)v->off_y + (int32_t)dy;
    /* 偏移只能是「图片左上角在屏幕左上或更左」：既不允许把图片整个推出屏幕
     * 右侧（那样用户再也拖不回来），也不允许留出空白边。 */
    ox = INK_CLAMP(ox, -lim_x, 0);
    oy = INK_CLAMP(oy, -lim_y, 0);
    v->off_x = (int16_t)ox;
    v->off_y = (int16_t)oy;
}
