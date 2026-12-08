/* app_settings_ext.c —— 设置项文案表、KV 键映射、ADR-21 的两个手动全刷入口
 *
 * 单独成文件：文案表是纯数据，KV 键映射是纯函数，两者都与场景无关；
 * app_settings.c 里剩下的是「载入 / 保存 / 渲染 / 响应点击」。
 * 把表挪出去也让 app_settings.c 有余量容纳新增设置项（单文件 450 行上限）。
 */
#include "ink601/app/ink_app_settings.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_refresh.h"

static const char *const k_title_zh[INK_SET_ITEM_COUNT] = {
    "字号",     "行距",     "页边距",   "两端对齐", "夜间模式", "自动翻页",
    "语言",     "前光亮度", "前光色温", "前光曲线", "触摸唤醒", "休眠超时", "研墨"};
static const char *const k_title_en[INK_SET_ITEM_COUNT] = {
    "Font size", "Line height", "Margin",   "Justify",   "Night mode", "Auto page",
    "Language",  "Brightness",  "Color temp", "Gamma",   "Touch wake", "Sleep timeout", "Grind ink"};

/* 「触摸唤醒」的硬件限制、「研墨」的黑闪代价都必须写在副标题里：
 * 用户看到的是一个开关，但它背后的代价不写出来就等于隐瞒。 */
static const char *const k_note_zh[INK_SET_ITEM_COUNT] = {
    "8-128 px 任意整数", "行盒高度", "24/32/40/48", "段落末行不拉伸", "反白，切换需整屏全刷",
    "0 = 关闭", "切换立即生效", "0-100", "0 = 全暖 100 = 全冷", "gamma 0.2-1.5",
    "开启后停留在深睡（standby 下触摸无法唤醒）", "ACTIVE→LIGHT→DEEP→STANDBY",
    "手动全刷清残影，会黑闪一次"};
static const char *const k_note_en[INK_SET_ITEM_COUNT] = {
    "8-128 px, any integer", "line box height", "24/32/40/48", "last line not stretched",
    "inverse; needs a full refresh", "0 = off", "hot switch", "0-100",
    "0 = warm, 100 = cool", "gamma 0.2-1.5",
    "stops at DEEP (touch cannot wake STANDBY)", "ACTIVE->LIGHT->DEEP->STANDBY",
    "manual full refresh, flashes once"};

const char *ink_settings_item_title(ink_settings_item_t item, bool en)
{
    if (((int)item < 0) || ((int)item >= (int)INK_SET_ITEM_COUNT)) {
        return "?";
    }
    return en ? k_title_en[(int)item] : k_title_zh[(int)item];
}

const char *ink_settings_item_note(ink_settings_item_t item, bool en)
{
    if (((int)item < 0) || ((int)item >= (int)INK_SET_ITEM_COUNT)) {
        return "";
    }
    return en ? k_note_en[(int)item] : k_note_zh[(int)item];
}

const char *ink_settings_title(ink_settings_item_t item)
{
    return ink_settings_item_title(item, false);
}

uint16_t ink_settings_kv_key(ink_settings_item_t item)
{
    switch (item) {
    case INK_SET_FONT_SIZE:
        return INK_KV_FONT_SIZE;
    case INK_SET_LINE_HEIGHT:
        return INK_KV_LINE_HEIGHT;
    case INK_SET_MARGIN:
        return INK_KV_MARGIN;
    case INK_SET_JUSTIFY:
        return INK_KV_JUSTIFY;
    case INK_SET_NIGHT_MODE:
        return INK_KV_NIGHT_MODE;
    case INK_SET_AUTO_PAGE:
        return INK_KV_AUTO_PAGE_MS;
    case INK_SET_LANGUAGE:
        return INK_KV_LANGUAGE;
    case INK_SET_BL_BRIGHT:
        /* 亮度按 ADR-08 存成冷/暖两通道，这里返回主通道（冷白）作为代表键。 */
        return INK_KV_BL_COLD;
    case INK_SET_BL_CT:
        return INK_KV_BL_CT;
    case INK_SET_BL_GAMMA:
        return INK_KV_BL_GAMMA_TENTHS;
    case INK_SET_TOUCH_WAKE:
        return INK_KV_TOUCH_WAKE;
    case INK_SET_PM_TIMEOUT:
        /* 阶梯存三个键，这里返回第一级（ACTIVE→LIGHT）作为代表键。 */
        return INK_KV_PM_TIMEOUT_LIGHT;
    case INK_SET_MANUAL_FULL:
        /* 「研墨」是动作不是状态：它不占 KV 键，返回 0 表示「无持久化」。
         * 真正常驻的是电源键长按那一份开关。 */
        return INK_KV_POWER_LONG_FULL;
    case INK_SET_ITEM_COUNT:
    default:
        return 0u;
    }
}

/* ---- ADR-21 手动全刷的两个入口 ---- */

void ink_settings_manual_full(void)
{
    /* 只登记请求：真正的送显在主循环里做。
     * 「省去重复绘制」= 不触发场景重渲染，直接对当前帧缓冲全刷。 */
    ink_refresh_manual_full();
}

bool ink_settings_power_long_full(void)
{
    uint8_t v = 0u;

    if (ink_nvm_get(INK_KV_POWER_LONG_FULL, &v, 1u, NULL) != INK_OK) {
        return false; /* 默认关：长按电源键是「关机 / 锁屏」的高频操作，
                       * 绑上黑闪的全刷会让用户以为按错了。 */
    }
    return v != 0u;
}

void ink_settings_set_power_long_full(bool on)
{
    uint8_t v = on ? 1u : 0u;

    (void)ink_nvm_set(INK_KV_POWER_LONG_FULL, &v, 1u);
    (void)ink_nvm_flush();
}
