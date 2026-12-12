#pragma once
/*
 * kk_ui — Kiikoread 焕新版视觉层（按 6 寸 758x1024 适配）
 *
 * 设计取自 kiikoread.com 的整机截图（参考尺寸 684x1216，300dpi）。
 * 本机 758x1024 / 6" ≈ 212dpi，视觉元素按约 0.73 物理比例缩放，
 * 并用多出的横向空间承载更多列/更宽卡片。
 *
 * 仅绘制，不推屏。除标题分段外不改变全局字号。
 */
#include <stdint.h>

class Renderer;

namespace Kk
{
// ---- 画布 ----
const int W = 758;
const int H = 1024;
const int MARGIN = 40;        // 内容左右留白
const int STATUS_H = 56;      // 顶部状态栏
const int NAV_Y = 924;        // 底部导航胶囊顶
const int NAV_H = 84;
const int NAV_MARGIN = 24;    // 胶囊左右留白
const int BOTTOM = 900;       // 内容区下边界

// ---- 灰度（16 级面板，值取 17 的倍数）----
const uint8_t PAPER = 255;    // 纸白 G15
const uint8_t CARD = 200;     // 模块浅灰 G12（加深，避免“太浅看不出来”）
const uint8_t TRACK = 176;    // 进度/滑条轨道 G10
const uint8_t GHOST = 160;    // 点阵未点亮 G9
const uint8_t SUBTLE = 64;    // 次级文字 G4（加深保证可读）
const uint8_t MID = 88;       // 图标灰 G5
const uint8_t INK = 0;        // 主文字/图标

// ---- 圆角（统一层级：小控件 / 行 / 卡片 / 大容器）----
const int R_XS = 10;          // 小徽标、封面占位
const int R_ROW = 20;         // 列表行、按钮
const int R_CARD = 28;        // 普通卡片
const int R_WIDGET = 36;      // 首页大组件、面板

// ---- 图标（统一栅格 24、统一线宽）----
const int IC_XS = 16;
const int IC_SM = 20;
const int IC_MD = 26;
const int IC_LG = 34;
const int STROKE = 2;
const int STROKE_BOLD = 3;

// ---- 字号（像素高）----
const int PX_TITLE = 44;      // 页面大标题（设置/书架/文件管理）
const int PX_H1 = 30;         // 分区标题
const int PX_BODY = 26;       // 行标签/正文
const int PX_SMALL = 22;      // 值/说明
const int PX_TINY = 18;       // 角注

enum Icon
{
  IC_HOME,
  IC_SHELF,
  IC_FILES,
  IC_SETTINGS,
  IC_SEARCH,
  IC_CHEVRON_R,
  IC_CHEVRON_L,
  IC_CHEVRON_U,
  IC_CHEVRON_D,
  IC_PLAY,
  IC_GRID,
  IC_LIST,
  IC_BOOK,
  IC_FONT,
  IC_IMAGE,
  IC_WIFI,
  IC_HOTSPOT,
  IC_USB,
  IC_IMPORT,
  IC_TOC,
  IC_BOOKMARK,
  IC_STATS,
  IC_READER,
  IC_CLOCK,
  IC_PLUS,
  IC_MINUS,
  IC_MORE,
  IC_CHECK,
  IC_BT,
};

// 线宽默认 3px；图标按 size 等比缩放并居中于 (cx,cy)
void icon(Renderer *r, Icon ic, int cx, int cy, int size, uint8_t color = INK);
// 粗线（任意方向）
void line(Renderer *r, int x0, int y0, int x1, int y1, int thick, uint8_t color);
// 圆环描边（span 法，无中点画圆抖动）
void ring(Renderer *r, int cx, int cy, int radius, int thick, uint8_t color);

// 文本：y 为文字顶部；自动切换字号（相同字号不重复设）。
void set_size(int px);
void text(Renderer *r, int x, int y_top, const char *s, int px = PX_BODY,
          bool bold = false, uint8_t color = INK);
void text_c(Renderer *r, int cx, int y_top, const char *s, int px = PX_BODY,
            bool bold = false, uint8_t color = INK);
void text_r(Renderer *r, int right_x, int y_top, const char *s, int px = PX_BODY,
            bool bold = false, uint8_t color = INK);
// 按像素宽度截断，尾部补 …（UTF-8 安全）
void text_fit(Renderer *r, int x, int y_top, int max_w, const char *s, int px = PX_BODY,
              bool bold = false, uint8_t color = INK);

// ---- 组件 ----
void card(Renderer *r, int x, int y, int w, int h, int radius = R_CARD);
// 图标圆钮：浅灰底(可选) + 居中图标
void icon_button(Renderer *r, int cx, int cy, int diameter, Icon ic, int icon_size,
                 bool filled, uint8_t color = INK);
// 开关：胶囊轨道 + 圆钮；on 时黑底白钮
void toggle(Renderer *r, int right_x, int cy, bool on);
// 进度条（胶囊）
void progress(Renderer *r, int x, int y, int w, int h, int pct, uint8_t fg = INK,
              uint8_t bg = TRACK);
// 列表行：图标 + 标签 + 右值 + chevron；返回行高
void row(Renderer *r, int x, int y, int w, int h, Icon ic, const char *label,
         const char *value, bool chevron, bool icon_ring);
// 页码圆点：显示 [first..first+shown-1]，current 实心黑
void page_dots(Renderer *r, int cx, int cy, int count, int current);
// 点阵时钟：2x2 四位数字，每位 5x7 点阵，未点亮灰点保留网格
void dot_clock(Renderer *r, int x, int y, int w, int h, int hh, int mm);
// 小号电池胶囊（状态栏右侧）
void battery_pill(Renderer *r, int right_x, int cy, int pct, bool charging);
}
