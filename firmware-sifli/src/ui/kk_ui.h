#pragma once
/*
 * kk_ui — 界面设计系统（Apple Human Interface Guidelines 的墨水屏版本）
 *
 * 规格：6 寸 758x1024（300ppi）。按 1pt = 2px 换算 iOS 的字号/间距/控件尺寸
 * （屏幕宽 379pt，与 iPhone 同级；物理尺寸比 iPhone 略大，适合阅读距离）。
 *
 * 墨水屏约束：
 *  - 快速局刷只驱动纯黑白，所有“浅灰”用抖动网点表达，不依赖真灰；
 *  - 层次靠字重、字号、留白和线框，不靠颜色。
 */
#include <stdint.h>

class Renderer;

namespace Kk
{
// ---- 画布 ----
const int W = 758;
const int H = 1024;
const int SAFE_BOTTOM = H - 16; // 内容下边界（底部安全边 16px）

// ---- 间距（6 寸 758x1024 精细刻度）----
const int SP_2 = 4, SP_1 = 6, SP_2x = 10, SP_3 = 12, SP_4 = 20, SP_5 = 28, SP_6 = 40;
const int MARGIN = 32;                 // 页面左右留白
const int CONTENT_W = W - MARGIN * 2;  // 694

// ---- 状态栏 / 标签栏 / 导航栏 ----
const int STATUS_H = 36;
const int TAB_H = 70;
const int TAB_Y = 932;                      // 底部导航面板
const int CONTENT_TOP = STATUS_H;           // 36
const int CONTENT_BOTTOM = TAB_Y - SP_3;    // 920
const int NAV_H = 104;                      // 子页面导航栏（返回按钮 + 标题）
const int LARGETITLE_Y = STATUS_H + SP_3;   // 大标题文字顶部：48
const int LARGETITLE_BLOCK = 96;            // 大标题区高度（标题 + 下间距）

// ---- 字号（6 寸屏精细字阶）----
const int T_LARGETITLE = 44;   // 大标题（粗）
const int T_TITLE1 = 34;       // 页面标题（粗）
const int T_TITLE2 = 28;       // 卡片标题（粗）
const int T_TITLE3 = 24;
const int T_HEADLINE = 22;     // 标题行（粗）
const int T_BODY = 22;         // 正文 / 行标签
const int T_CALLOUT = 20;      // 行右侧数值
const int T_SUBHEAD = 20;
const int T_FOOTNOTE = 20;     // 说明 / 分组标题
const int T_CAPTION = 20;      // 标签栏文字
const int T_CAPTION2 = 20;

// ---- 圆角 ----
const int R_CARD = 8;       // 分组卡片 / 大容器
const int R_CONTROL = 10;   // 按钮 / 分段控件
const int R_SMALL = 4;      // 图标底板 / 小徽标
const int R_SHEET = 20;     // 底部浮层面板
// ---- 线宽 ----
const int HAIR = 2;         // 轮廓、分隔线
const int STROKE = 2;       // 强调轮廓
// ---- 列表 ----
const int ROW_H = 68;             // 设置行（带图标）
const int ROW_H_PLAIN = 64;       // 设置行（无图标）
const int ICON_TILE = 40;         // 兼容旧调用（列表行已改为无底板图标）

// ---- 墨色 / 灰阶 ----
const uint8_t PAPER = 255;
const uint8_t INK = 0;
const uint8_t G_CARD = 170;    // 面板深灰（实机灰7，白底上清晰可辨）
const uint8_t G_ACCENT = 17;   // 选中深灰（加强）
const uint8_t G_MUTE = 0;      // 次级文字：纯黑，保证墨水屏清晰可读
const uint8_t G_SUB = 0;       // 弱化文字：纯黑，靠字号/字重区分层次
const uint8_t G_RULE = 102;    // 4px 圆头灰线
const uint8_t G_TRACK = 187;   // 进度轨道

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
  IC_USB,
  IC_IMPORT,
  IC_WIFI,
  IC_HOTSPOT,
  IC_SUN,
  IC_MOON,
  IC_LOCK,
  IC_REFRESH,
  IC_INFO,
  IC_TRASH,
};

// 快速局刷页：面板只驱动纯黑白。开启后所有非白色压成纯黑。
void set_bw(bool on);
bool is_bw();

// ---- 基础绘制 ----
// 图标：24 栅格，按 size 等比缩放并居中于 (cx,cy)
void icon(Renderer *r, Icon ic, int cx, int cy, int size, uint8_t color = INK);
// 文字：y 为文字顶部。字重按 bold 参数真正切换（标题粗、正文常规），画完恢复原状态。
void text(Renderer *r, int x, int y_top, const char *s, int px = T_BODY,
          bool bold = false, uint8_t color = INK);
void text_c(Renderer *r, int cx, int y_top, const char *s, int px = T_BODY,
            bool bold = false, uint8_t color = INK);
void text_r(Renderer *r, int right_x, int y_top, const char *s, int px = T_BODY,
            bool bold = false, uint8_t color = INK);
// 按像素宽度截断，尾部补 …（UTF-8 安全）
void text_fit(Renderer *r, int x, int y_top, int max_w, const char *s, int px = T_BODY,
              bool bold = false, uint8_t color = INK);
int text_width(Renderer *r, const char *s, int px = T_BODY, bool bold = false);
// 纯黑白无灰阶抗锯齿文字：白字压深底、导航/标签等需要更锐利的字
void text_crisp(Renderer *r, int x, int y_top, const char *s, int px, bool bold, uint8_t color);
void text_crisp_c(Renderer *r, int cx, int y_top, const char *s, int px, bool bold, uint8_t color);
// 在宽度 max_w 内折行，最多 max_lines 行，每行起点写入 starts[]；返回行数（末行必要时截断加 …）
int wrap_lines(Renderer *r, const char *s, int max_w, int px, int bold, int *starts,
               int max_lines, int *lens);

// 圆角矩形：实心 / 轮廓
void fill(Renderer *r, int x, int y, int w, int h, int radius = R_CONTROL, uint8_t color = INK);
void outline(Renderer *r, int x, int y, int w, int h, int radius = R_CARD, int thick = HAIR);
// 灰色底（网点抖动，纯黑白）：level 1 = 浅灰（11%），2 = 中灰（25%）
void fill_gray(Renderer *r, int x, int y, int w, int h, int radius, int level);
// 行首图标底板：圆角方块，网点底 + 白色图标
void icon_tile(Renderer *r, int x, int y, Icon ic, int size = ICON_TILE);
// 圆形图标按钮（导航栏右上角）；framed=false 时只画图标（无圆圈）
void icon_button(Renderer *r, int cx, int cy, int diameter, Icon ic, int icon_size,
                 bool framed = true);
// 分隔线（左右各留 inset）
void separator(Renderer *r, int x, int y, int w, int inset_left = 0, int inset_right = SP_5);
// 整行发丝线：左右各留页面边距，用于代替卡片外框
void rule(Renderer *r, int y);

// ---- 控件 ----
// 开关（51x31pt）
void toggle(Renderer *r, int right_x, int cy, bool on);
// 分段控件：labels 共 n 段，sel 为选中项
void segmented(Renderer *r, int x, int y, int w, int h, const char **labels, int n, int sel,
               int id_base);
// 滑条：已选段实心，其余网点；圆钮
void slider(Renderer *r, int x, int cy, int w, int value, int id);
// 档位条：[-] 50 个细密小方框 [+]，每格 2%。
// minus_id / plus_id 每次 ±1（最细一档）；bar_id 点哪个方框就跳到对应档位。
const int LEVEL_STEPS = 50;
const int LEVEL_BTN = 40;   // 两端加减按钮边长
void level_bar(Renderer *r, int x, int cy, int w, int value, int minus_id, int plus_id,
               int bar_id);
// 点在方框区域返回对应档位（2..100）；点在区域外返回 -1
int level_bar_value_at(int x, int w, int px);
// 步进器：[-] 数值 [+]，返回是否注册
void stepper(Renderer *r, int right_x, int cy, const char *value, int minus_id, int plus_id);
// 按钮：实心（黑底白字）或线框（白底黑字）
void button(Renderer *r, int x, int y, int w, int h, const char *label, bool filled);
// 底部面板：顶部拖手柄
void grabber(Renderer *r, int y);
// 页码圆点：最多显示 max_dots 个，当前实心
void page_dots(Renderer *r, int cy, int count, int current, int id_base);

// ---- 导航 ----
// 大标题页页眉：左侧大标题；右侧可放若干圆钮（由调用方自行绘制）
void large_title(Renderer *r, const char *title);
// 子页面导航栏：返回钮 + 居中标题
void nav_bar(Renderer *r, const char *title, int back_id);
// 分组标题（分组列表上方的小字）
void group_header(Renderer *r, int y, const char *title);
// 分组说明（分组列表下方的小字）
void group_footer(Renderer *r, int y, const char *text);

// ---- 新版视觉组件 ----
// 浅灰圆角面板
void panel(Renderer *r, int x, int y, int w, int h, int radius = R_CARD, uint8_t color = G_CARD);
// 4px 圆头分隔线，横跨面板容器宽度（x..x+w）
void rule_full(Renderer *r, int x, int y, int w, uint8_t color = G_RULE);
// 连续圆角进度条：浅灰轨道 + 墨黑圆头填充
void progress_bar(Renderer *r, int x, int y, int w, int pct, int h = 16,
                  uint8_t track = G_TRACK, uint8_t fillc = INK);
// 上窄下宽的圆角梯形标签：仅顶部两角圆角，底边平直
void trapezoid(Renderer *r, int cx, int top, int bottom, int half_top, int half_bottom,
               int radius, uint8_t color);
// 同上，但底部两角也按 radius_bottom 做圆角（导航选中标签）
void trapezoid_rounded(Renderer *r, int cx, int top, int bottom, int half_top, int half_bottom,
                       int radius_top, int radius_bottom, uint8_t color);
// 卡片点阵纹理（浅灰网格 + 交错圆点）
void dot_texture(Renderer *r, int x, int y, int w, int h, int step = 24);

// ---- 兼容旧调用 ----
void card(Renderer *r, int x, int y, int w, int h, int radius = R_CARD);
void progress(Renderer *r, int x, int y, int w, int h, int pct);
void progress(Renderer *r, int x, int y, int w, int h, int pct, uint8_t fg, uint8_t bg);
// 分段矩形框进度：与亮度档位条同款，实心=已达成，空心=未达成。
void progress_blocks(Renderer *r, int x, int y, int w, int h, int pct, int segments = 20);
void battery_pill(Renderer *r, int right_x, int cy, int pct, bool charging);

// 旧名称 → 新规范（休眠页 / USB 页等尚未重绘的页面仍在用）
const uint8_t SUBTLE = G_SUB;
const uint8_t MID = G_MUTE;
const uint8_t GHOST = G_SUB;
const uint8_t TRACK = G_TRACK;
const uint8_t CARD = G_CARD;
const int PX_TITLE = T_TITLE1;
const int PX_H1 = T_TITLE3;
const int PX_BODY = T_BODY;
const int PX_SMALL = T_FOOTNOTE;
const int PX_TINY = T_CAPTION2;
}
