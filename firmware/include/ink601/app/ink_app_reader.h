/* ink_app_reader.h —— 阅读器（ADR-05 / docs/04）
 *
 * 交互：左右点击区翻页 + 滑动翻页；长按呼出菜单（目录 / 书签 / 设置）。
 * 状态：全部走 <book>.inkmeta（进度双锚点 + 书签 + 排版缓存指纹）。
 */
#ifndef INK601_APP_INK_APP_READER_H
#define INK601_APP_INK_APP_READER_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/app/ink_app.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_layout.h"
#include "ink601/svc/ink_svc_meta.h"

typedef enum {
    INK_READER_ACT_NONE = 0,
    INK_READER_ACT_NEXT_PAGE,
    INK_READER_ACT_PREV_PAGE,
    INK_READER_ACT_MENU,
    INK_READER_ACT_TOGGLE_BOOKMARK,
    INK_READER_ACT_OPEN_TOC
} ink_reader_action_t;

typedef struct {
    uint16_t font_size;   /* 8..128 任意整数，不吸附档位 */
    uint16_t line_height; /* 行盒高度 */
    /* 旧字段：单值边距。为 0 时由下面的四边独立边距接管（ADR-20），
     * 非 0 时作为「左右一致 / 上下一致」的兼容写法保留。 */
    uint16_t margin_x;
    uint16_t margin_y;
    uint8_t font_family; /* 字体族 id */
    bool justify;
    bool kinsoku;
    bool night_mode;
    uint32_t auto_page_ms; /* 0 = 关闭自动翻页 */

    /* ---- ADR-20 排版参数扩展 ---- */
    int16_t weight_adj_16;    /* 字重微调 1/16 px，−32..+32；0 = 字体原始笔画 */
    int8_t letter_spacing_px; /* 字间距 −15..+15 px */
    uint8_t para_spacing_pct; /* 段距 11 档 */
    uint16_t margin_top;      /* 四边独立边距，0 = 沿用 margin_y */
    uint16_t margin_bottom;
    uint16_t margin_left; /* 0 = 沿用 margin_x */
    uint16_t margin_right;
    uint8_t indent_chars;  /* 首行缩进 0..3 字 */
    int16_t indent_adj_px; /* 缩进微调 −100..+100 px */
    bool aa_body;          /* 正文抗锯齿；设置面板文字不受影响 */
} ink_reader_settings_t;

typedef struct {
    ink_reader_settings_t set;
    ink_meta_t meta;
    char book_path[INK_FS_PATH_MAX];
    uint16_t page; /* 当前页 */
    uint16_t page_count;
    bool bookmarked; /* 当前页是否有书签 */
    uint32_t last_tick_ms;
    uint32_t auto_accum_ms;
} ink_reader_t;

/* 纯函数：点击位置 → 动作。左 1/4 = 上一页，右 1/4 = 下一页，中间 = 菜单。 */
ink_reader_action_t ink_reader_tap_action(int16_t x, int16_t y, int16_t view_w, int16_t view_h);

/* 纯函数：字号钳位到 8..128。 */
uint16_t ink_reader_clamp_font_size(uint16_t want);
uint16_t ink_reader_clamp_line_height(uint16_t want, uint16_t font_size);

/* ADR-20 钳位纯函数：全部落在契约给的范围内，UI 可以放心把滑条原值丢进来。 */
int16_t ink_reader_clamp_weight_adj16(int16_t want);
int8_t ink_reader_clamp_letter_spacing(int8_t want);
uint8_t ink_reader_snap_para_spacing(uint8_t want);
int16_t ink_reader_clamp_indent_adj(int16_t want);
uint8_t ink_reader_clamp_indent_chars(uint8_t want);

/* 翻页：返回是否真的翻动（已在边界返回 false）。 */
bool ink_reader_next_page(ink_reader_t *r);
bool ink_reader_prev_page(ink_reader_t *r);

/* 书签：当前页有则删除，无则添加。返回操作是否改变了状态。 */
bool ink_reader_toggle_bookmark(ink_reader_t *r, uint32_t now_s);

/* 自动翻页累计：返回是否到了该翻页的时刻。 */
bool ink_reader_auto_page_due(ink_reader_t *r, uint32_t dt_ms);

/* 把设置映射成排版样式（字体族/字号变化会改变 style_hash → 自动重排）。 */
void ink_reader_build_style(const ink_reader_settings_t *set, int16_t view_w, int16_t view_h,
                            ink_layout_style_t *out_style);

/* 场景入口。 */
ink_scene_t *ink_app_reader_create(ink_app_ctx_t *ctx);

#endif /* INK601_APP_INK_APP_READER_H */
