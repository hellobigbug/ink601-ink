/* ink_ui_theme.h —— 16 灰阶设计 token（ADR-11）
 *
 * 唯一允许的颜色来源：无彩色、无渐变。所有 UI 颜色都必须经过这里取灰度值，
 * 这样「反白 / 夜间模式」只需要换一张 token 表，而不需要在每个组件里写分支。
 */
#ifndef INK601_UI_INK_UI_THEME_H
#define INK601_UI_INK_UI_THEME_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

/* 灰度 token：值域 0..15（4bpp），0 = 黑，15 = 白。
 *
 * **枚举值就是灰度值**（G_n = n），所以它可以直接当画布灰度用
 * （ink_canvas_clear(&c, INK_GRAY_PAPER) 这类写法成立）。
 * 代价是枚举值不连续，k_gray[] 必须按**灰度值**索引而不是按声明顺序 ——
 * 这一点在 ui_theme.c 里用注释钉住，早期版本就是踩了这个坑。
 *
 * 8 个 token 与 ADR-11 修订版逐项对应（--inverse 不是灰度，由 inverse 标志表达）：
 *   --ink G0 / --ink-2 G4 / --ink-3 G9 / --ink-4 G11 /
 *   --card G12 / --surface G13 / --paper G15
 * 注意 --card(12) 与历史 --ink-4(12) 同值但语义完全不同：旧代码里凡是把
 * INK_GRAY_INK_4 当「卡片底」用的地方，迁移时必须换成 INK_GRAY_CARD，
 * 不能因为数值一样就复用旧名字。 */
typedef enum {
    INK_GRAY_INK = 0,      /* --ink      G0  #000000 主文字、图标、强调 */
    INK_GRAY_INK_2 = 4,    /* --ink-2    G4  #444444 次要文字、辅助说明 */
    INK_GRAY_INK_3 = 9,    /* --ink-3    G9  #999999 三级文字、滑块轨道、禁用态 */
    INK_GRAY_INK_4 = 11,   /* --ink-4    G11 #BBBBBB 浅分隔、占位 */
    INK_GRAY_CARD = 12,    /* --card     G12 #CCCCCC 卡片/模块底、书架隔板 */
    INK_GRAY_SURFACE = 13, /* --surface  G13 #DDDDDD 页面底（不再是纯白） */
    INK_GRAY_PAPER = 15,   /* --paper    G15 #FFFFFF 卡片浮层、阅读正文底、票根 */
    /* 值域上限而不是「token 个数」：token 值 = 灰度值，所以查表要按值域开。 */
    INK_GRAY_TOKEN_COUNT = 16
} ink_gray_token_t;

/* 文字角色：层级靠字重 + 灰度，而不是靠堆字号（ADR-11）。 */
typedef enum {
    INK_TEXT_TITLE = 0,   /* 32 px / G0 */
    INK_TEXT_BODY = 1,    /* 24 px / G0 */
    INK_TEXT_CAPTION = 2, /* 20 px / G2 */
    INK_TEXT_NOTE = 3,    /* 16 px / G3（= --ink-3 = 9） */
    INK_TEXT_ROLE_COUNT
} ink_text_role_t;

typedef struct {
    uint16_t size_px;
    uint8_t gray;
    bool antialias; /* >= 20 px 用 A4 抗锯齿，< 20 px 用 1-bit 保锐度 */
} ink_text_style_t;

/* 主题 = 一套 token 取值。夜间主题是默认主题逐项反白（15 - g），
 * 所以这里只存灰度，反白语义由 inverse 标志表达。 */
typedef struct {
    uint8_t paper;   /* --paper   卡片浮层 / 阅读正文底 / 票根 */
    uint8_t surface; /* --surface 页面底 */
    uint8_t card;    /* --card    卡片 / 模块底 / 书架隔板 */
    uint8_t ink;     /* --ink     主文字、图标、强调 */
    uint8_t ink2;    /* --ink-2   次要文字 */
    uint8_t ink3;    /* --ink-3   三级文字、滑块轨道、禁用态 */
    uint8_t ink4;    /* --ink-4   浅分隔、占位 */
    bool inverse;    /* 反白（夜间）模式 */
} ink_theme_t;

uint8_t ink_theme_gray(ink_gray_token_t t);
/* 纯函数：这个灰度值是不是 ADR-11 允许的 token。
 * 画布上出现非 token 灰度意味着有组件绕过了主题表，
 * 单测用它把「颜色来源唯一」这条规则钉住。 */
bool ink_theme_gray_is_token(uint8_t g);
const ink_text_style_t *ink_theme_text(ink_text_role_t role);

/* 默认（白底黑字）与夜间（黑底白字）两套主题。 */
const ink_theme_t *ink_theme_default(void);
const ink_theme_t *ink_theme_night(void);

/* 反白：0..15 → 15..0。用于选中态与焦点。 */
uint8_t ink_theme_inverse_gray(uint8_t g);

/* 网格与触控尺寸 */
int16_t ink_theme_grid(void);      /* 8 px */
int16_t ink_theme_margin(void);    /* 32 px */
int16_t ink_theme_touch_min(void); /* 56 px */

/* 边距可配档位 24/32/40/48，越界吸附到最近档。 */
int16_t ink_theme_margin_snap(int16_t want);

#endif /* INK601_UI_INK_UI_THEME_H */
