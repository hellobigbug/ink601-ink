/* ui_theme.c —— 16 灰阶设计 token（ADR-11）
 *
 * 为什么把灰度收进一张表：墨水屏没有彩色，层级只能靠「字重 + 灰度」表达；
 * 如果每个组件自己写 0/4/8/12/15，夜间模式就得在每个组件里加分支。
 * 收进表之后，夜间模式只需要换一张主题表。
 */
#include "ink601/ui/ink_ui_theme.h"

/* token → 灰度值（0..15），**按灰度值索引**（长度 = 值域 16）。
 *
 * 为什么不是按声明顺序：token 的枚举值就是灰度值，而灰度值不连续
 * （0/4/9/11/12/13/15）。早期版本按声明顺序填了 5 项 {0,4,8,12,15}，
 * 查表时却用枚举值当下标，于是 INK_GRAY_INK_3(8)、INK_GRAY_INK_4(12)、
 * INK_GRAY_PAPER(15) 三个 token 全部落到未初始化槽位，返回 0（纯黑）——
 * 三级文字会被画成正文色，而没有任何编译期或运行期报错。
 * 现在表按值域开，非 token 槽位显式写 0 并由 ink_theme_gray_is_token() 区分。 */
static const uint8_t k_gray[INK_GRAY_TOKEN_COUNT] = {
    0u,  /*  0 --ink      G0  #000000 */
    0u,  /*  1 （非 token） */
    0u,  /*  2 （非 token） */
    0u,  /*  3 （非 token） */
    4u,  /*  4 --ink-2    G4  #444444 */
    0u,  /*  5 （非 token） */
    0u,  /*  6 （非 token） */
    0u,  /*  7 （非 token） */
    0u,  /*  8 （非 token；旧 --ink-3 的值，已让位给 G9） */
    9u,  /*  9 --ink-3    G9  #999999 */
    0u,  /* 10 （非 token） */
    11u, /* 11 --ink-4    G11 #BBBBBB */
    12u, /* 12 --card     G12 #CCCCCC */
    13u, /* 13 --surface  G13 #DDDDDD */
    0u,  /* 14 （非 token） */
    15u  /* 15 --paper    G15 #FFFFFF */
};

/* 文字角色 → 字号/灰度/是否抗锯齿。
 * ≥ 20 px 用 A4 抗锯齿，< 20 px 用 1-bit 渲染保锐度（ADR-11）。 */
static const ink_text_style_t k_text[INK_TEXT_ROLE_COUNT] = {
    {32u, 0u, true},  /* 标题 32 px / --ink */
    {24u, 0u, true},  /* 正文 24 px / --ink */
    {20u, 4u, true},  /* 说明 20 px / --ink-2 */
    {16u, 9u, false}  /* 注释 16 px / --ink-3，1-bit */
};

/* 用指定初始化器：字段顺序以后再加 token 时不会静默错位
 * （按位置初始化时，多加一个字段而忘了改这里，编译照过、配色全错）。 */
static const ink_theme_t k_theme_default = {
    .paper = 15u, .surface = 13u, .card = 12u,
    .ink = 0u, .ink2 = 4u, .ink3 = 9u, .ink4 = 11u,
    .inverse = false};

/* 夜间 = 默认逐项反白（15 - g）。写成字面量而不是调用函数，
 * 是为了让这张表在只读数据段里是常量；单测会断言它确实等于逐项反白。 */
static const ink_theme_t k_theme_night = {
    .paper = 0u, .surface = 2u, .card = 3u,
    .ink = 15u, .ink2 = 11u, .ink3 = 6u, .ink4 = 4u,
    .inverse = true};

static const int16_t k_margin_opts[4] = {24, 32, 40, 48};

uint8_t ink_theme_gray(ink_gray_token_t t)
{
    if (((int)t < 0) || ((int)t >= (int)INK_GRAY_TOKEN_COUNT)) {
        return 0u;
    }
    return k_gray[(int)t];
}

bool ink_theme_gray_is_token(uint8_t g)
{
    if (g >= (uint8_t)INK_GRAY_TOKEN_COUNT) {
        return false;
    }
    /* 表里非 token 槽位是 0，而 0 本身是合法 token（--ink），
     * 所以不能靠「值非 0」判断；按 token 枚举逐个比对才是唯一可靠的判据。 */
    switch (g) {
    case INK_GRAY_INK:
    case INK_GRAY_INK_2:
    case INK_GRAY_INK_3:
    case INK_GRAY_INK_4:
    case INK_GRAY_CARD:
    case INK_GRAY_SURFACE:
    case INK_GRAY_PAPER:
        return true;
    default:
        return false;
    }
}

const ink_text_style_t *ink_theme_text(ink_text_role_t role)
{
    if (((int)role < 0) || ((int)role >= (int)INK_TEXT_ROLE_COUNT)) {
        return &k_text[INK_TEXT_BODY];
    }
    return &k_text[(int)role];
}

const ink_theme_t *ink_theme_default(void)
{
    return &k_theme_default;
}

const ink_theme_t *ink_theme_night(void)
{
    return &k_theme_night;
}

uint8_t ink_theme_inverse_gray(uint8_t g)
{
    if (g > 15u) {
        g = 15u;
    }
    return (uint8_t)(15u - g);
}

int16_t ink_theme_grid(void)
{
    return INK_UI_GRID_PX;
}

int16_t ink_theme_margin(void)
{
    return INK_UI_MARGIN_DEFAULT;
}

int16_t ink_theme_touch_min(void)
{
    return INK_UI_TOUCH_MIN_PX;
}

int16_t ink_theme_margin_snap(int16_t want)
{
    uint8_t i;
    int16_t best = k_margin_opts[0];
    int16_t best_d = 32767;

    for (i = 0; i < 4u; ++i) {
        int16_t d = (int16_t)((want > k_margin_opts[i]) ? (want - k_margin_opts[i])
                                                        : (k_margin_opts[i] - want));
        if (d < best_d) {
            best_d = d;
            best = k_margin_opts[i];
        }
    }
    return best;
}
