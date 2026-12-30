#pragma once
/*
 * kk_ui — 界面设计系统 v4（极简减法：只用线条和字重，不用面）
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
const int MARGIN = 40;                 // 页面左右留白
const int CONTENT_W = W - MARGIN * 2;  // 678

// ---- 列表 / 设置行统一规格：与全局页面边距一致（40..718），行高和箭头统一 ----
const int LIST_MARGIN = MARGIN;             // 左右留白 40（与页面边距一致）
const int LIST_W = W - LIST_MARGIN * 2;     // 678
const int LIST_RIGHT = W - LIST_MARGIN;     // 718
const int LIST_ROW_H = 80;                  // 设置/列表行统一高度（v4 规格 80；密集场景见 ROW_H_DENSE）
const int CHEVRON_SIZE = 28;                // 行尾箭头统一大小

// ---- 状态栏 / 标签栏 / 导航栏 ----
const int STATUS_H = 36;
const int TAB_H = 72;
const int TAB_Y = 924;                      // 底部导航面板（560 × 72 的圆角矩形）
const int CONTENT_TOP = STATUS_H;           // 36
const int CONTENT_BOTTOM = TAB_Y - SP_3;    // 920
const int NAV_H = 104;                      // 子页面导航栏（返回按钮 + 标题）
const int LARGETITLE_Y = STATUS_H + SP_3;   // 大标题文字顶部：48
const int LARGETITLE_BLOCK = 96;            // 大标题区高度（标题 + 下间距）

// ---- 字号阶梯（v4 规格，758x1024 真机像素；全站只用这一套令牌，不再写死字号）----
// 页面标题 46 / 在读·sheet 标题 36 / 行标签 31（密集列表 28）/ 次要·说明 25 /
// 状态栏 24 / 统计大数字 56。阅读正文字号是用户设置，不在此列。
const int T_PAGE_TITLE = 46;   // 页面标题（粗）
const int T_SHEET_TITLE = 36;  // sheet 标题（粗；整页对话框用 T_PAGE_TITLE 46）
const int T_READING = 36;      // 在读行书名（粗）
const int T_ROW = 31;          // 设置行 / 列表行标签
const int T_ROW_DENSE = 28;    // 密集列表行标签（双行行、封面网格书名、文件行）
const int T_VALUE = 28;        // 行右侧数值
const int T_TAB = 31;          // 标签行（四 tab / 筛选 / 底栏）
const int T_SECONDARY = 25;    // 次要信息（进度、页码、副行）
const int T_NOTE = 25;         // 说明文字 / 分组标题
const int T_STATUS = 24;       // 状态栏
const int T_STAT = 56;         // 统计大数字
// 旧名保留为别名，数值对齐新阶梯，调用方逐步迁移到语义名
const int T_LARGETITLE = T_PAGE_TITLE;
const int T_TITLE1 = T_SHEET_TITLE;
const int T_TITLE2 = T_ROW;
const int T_TITLE3 = T_ROW_DENSE;
const int T_HEADLINE = T_ROW;      // 按钮 / 步进器数值
const int T_BODY = T_ROW;          // 正文 / 行标签（默认字号）
const int T_CALLOUT = T_VALUE;     // 行右侧数值
const int T_SUBHEAD = T_SECONDARY;
const int T_FOOTNOTE = T_NOTE;     // 说明 / 分组标题
const int T_CAPTION = T_SECONDARY; // 标签栏次要文字
const int T_CAPTION2 = T_STATUS;

// ---- 圆角 ----
const int R_GLOBAL = 0;    // 全局统一圆角（与“继续阅读”卡片一致）
const int R_CARD = 0;            // 分组卡片 / 大容器
const int R_NAV = 0;             // 底部导航
const int R_CONTROL = R_GLOBAL;    // 按钮 / 分段控件
const int R_SMALL = R_GLOBAL;      // 小控件沿用统一圆角
const int R_SHEET = R_GLOBAL;      // 底部浮层面板
// ---- 线宽 ----
const int HAIR = 2;         // 轮廓、行分隔线
const int STROKE = 3;
const int RULE_MAIN = 4;    // v4 主分隔线（区块顶部）：4px 纯黑
const int RULE_ROW = HAIR;  // v4 行分隔线：2px 纯黑（灰阶主题已删，snap 一律压黑；
                            // 不再用 G_RULE/G_RULE_LT/G_TRACK_LT 画分隔线，避免同页两种浓淡）
const int SEL_BAR = 7;      // v4 当前项左竖线宽
const int SEL_UNDER = 5;    // v4 选中下划线厚       // 强调轮廓
// ---- 列表 ----
const int ROW_H = 80;             // 设置行（带图标）
const int ROW_H_PLAIN = 80;       // 设置行（无图标）
const int ROW_H_DENSE = 72;       // 密集行：仅键盘/日历网格等几何锁定处（对话框已整页化，不再用）
const int ROW_H_TOC = 82;         // 目录章节行（规格）
const int ROW_H_BOOKMARK = 116;   // 书签行（规格：标题 31 + 副行 25）
const int ICON_TILE = 40;         // 兼容旧调用（列表行已改为无底板图标）

// ---- 墨色 / 灰阶（可随界面主题切换）----
const uint8_t PAPER = 255;
const uint8_t INK = 0;
extern uint8_t G_CARD;      // 面板底色：两种主题均纸白 255（纯黑白主题绘制时自动加黑描边）
extern uint8_t G_ACCENT;    // 选中/主按钮：纯黑 0
extern uint8_t G_MUTE;      // 次级文字：纯黑，保证墨水屏清晰可读
extern uint8_t G_SUB;       // 弱化文字：纯黑，靠字号/字重区分层次
extern uint8_t G_RULE;      // 4px 圆头分隔线：灰阶 187；纯黑白 0
extern uint8_t G_TRACK;     // 进度轨道：灰阶 187；纯黑白 255

/* 灰阶主题专用浅灰令牌（纯黑白主题下由调用方改用 INK/PAPER）。原先散落在各页面的
 * 字面量收口到这里，数值保持不变。注意 G_TRACK_LT(204=G12) 与 G_RULE_LT(214=G13)
 * 是相邻两个完整灰阶，目前不同文件分别用于轨道/分隔/面板底，属历史差异；
 * 统一成同一级会可见地改变浓淡，需真机确认后再定，暂以命名令牌显式标记。 */
const uint8_t G_TRACK_LT   = 204;  // 细进度条/滑杆轨道、局部分隔（首页 thin_bar、阅读工具栏滑杆）
const uint8_t G_RULE_LT    = 214;  // 卡片内分隔线、阅读工具面板底（rule_full、reader_tools）
const uint8_t G_DOT        = 120;  // 书名点线引导点（首页最近在读）
const uint8_t G_TAB_RULE   = 102;  // 书架标签下划线
const uint8_t G_COVER_EDGE = 68;   // 灰阶主题封面描边

// 界面主题：0 = 灰阶面板（默认），1 = 纯黑白卡片（白底黑线、选中反白反黑）
uint8_t pageBg();                 // 页面底色：灰阶主题 187，纯黑白主题 255
void page_background(Renderer *r);  // 整屏铺页面底色（所有非阅读页统一用）
void setTheme(int theme);
int theme();
bool themeBw();

enum Icon
{
  IC_HOME,
  IC_SHELF,
  IC_FILES,
  IC_SETTINGS,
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
  IC_BOOKMARK_ADD,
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
  IC_BATTERY,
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
// 按字形墨迹垂直居中：cy 是这一行文字的中心（Kk::text 的 y 是字形顶部，汉字墨迹在顶部下方约 3/4 字号处）
void text_mid(Renderer *r, int x, int cy, const char *s, int px = T_BODY, bool bold = false,
              uint8_t color = INK);
void text_mid_c(Renderer *r, int cx, int cy, const char *s, int px = T_BODY, bool bold = false,
                uint8_t color = INK);
void text_mid_r(Renderer *r, int right_x, int cy, const char *s, int px = T_BODY, bool bold = false,
                uint8_t color = INK);
void text_mid_crisp_c(Renderer *r, int cx, int cy, const char *s, int px, bool bold, uint8_t color);
// 按墨迹垂直居中 + 按宽度截断：行标签用，和同一行的图标 / 开关 / 数值共用一条中心线
void text_mid_fit(Renderer *r, int x, int cy, int max_w, const char *s, int px = T_BODY,
                  bool bold = false, uint8_t color = INK);
// 真实小字号（绕过 22 号最小字号），1 位黑白、按墨迹垂直居中：进度角标这类必须很小的数字
void text_raw_mid_c(Renderer *r, int cx, int cy, const char *s, int px, bool bold,
                    uint8_t color = INK);
int text_raw_width(Renderer *r, const char *s, int px, bool bold);
// 纯黑白无灰阶抗锯齿文字：白字压深底、导航/标签等需要更锐利的字
void text_crisp(Renderer *r, int x, int y_top, const char *s, int px, bool bold, uint8_t color);
void text_crisp_fit(Renderer *r, int x, int y_top, int max_w, const char *s, int px, bool bold,
                    uint8_t color);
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
// 整行主分隔线（4px）：左右各留页面边距，用于区块顶部
void rule(Renderer *r, int y);
// 分隔线统一入口：主分隔 4px / 行分隔 2px，均为纯黑（见 RULE_MAIN/RULE_ROW）
void rule_main(Renderer *r, int x, int y, int w);
void rule_row(Renderer *r, int x, int y, int w);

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
const int LEVEL_BTN = 32;   // 两端加减按钮边长
void level_bar(Renderer *r, int x, int cy, int w, int value, int minus_id, int plus_id,
               int bar_id, uint8_t track = G_CARD);
// 点在方框区域返回对应档位（2..100）；点在区域外返回 -1
int level_bar_value_at(int x, int w, int px);
// 步进器：[-] 数值 [+]，返回是否注册
void stepper(Renderer *r, int right_x, int cy, const char *value, int minus_id, int plus_id);
// 按钮：实心（黑底白字）或线框（白底黑字）
void button(Renderer *r, int x, int y, int w, int h, const char *label, bool filled);
// 阅读菜单直达入口：图标、文字与触摸热区共用同一矩形。
void action_item(Renderer *r, int x, int y, int w, int h, Icon ic, const char *label, int id);
// 页码圆点：最多显示 max_dots 个，当前实心；id_base < 0 时只做指示，不注册点击热区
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

// ---- 整页对话框（v4：无弹窗、无 backdrop，全部整页）----
// 页眉：返回钮 + 46 标题（+ 一行 25 副题，超宽截断）+ 4px 主分隔；
// 返回内容起始 y（主分隔线所在行，第一行从这里开始，行高 ROW_H=80）。
// 调用方先 page_background() 铺纸白，并把页面标为 opaque。
const int FULL_PAGE_TOP = 168;
int full_page_header(Renderer *r, const char *title, int back_id,
                     const char *subtitle = nullptr);
// 整行动作（80 高，40..718 整行可点）：filled=黑底白字（危险确认），
// chevron=行尾 ›；divider=false 时不画行底 2px 分隔线（末行/紧贴 filled 行时）。
void full_page_action(Renderer *r, int y, const char *label, int id,
                      bool chevron = true, bool filled = false, bool divider = true);
// 整行单选（80 高）：选中 = 7px 左竖线 + 加粗 + 行尾 ✓，不反黑整行；
// desc 可空，有则标签上移、说明 25 号在下。
void full_page_choice(Renderer *r, int y, const char *label, const char *desc,
                      bool selected, int id, bool divider = true);
// 整行信息字段（80 高，不可点）：左标签 25，右值 28 加粗、超宽截断。
void full_page_field(Renderer *r, int y, const char *label, const char *value,
                     bool divider = true);
// 书签删除撤销条（80 高，贴内容边距 40..718，顶部 4px 主分隔）：
// 左「已删除」，右「撤销」加粗带下划线、热区 200 宽；
// only_latest=true 时明示连续删除只能撤销最近一条。
void undo_bar(Renderer *r, int y, int undo_id, bool only_latest);

// ---- 新版视觉组件 ----
// 浅灰圆角面板
void panel(Renderer *r, int x, int y, int w, int h, int radius = R_CARD, uint8_t color = G_CARD);
// 行分隔线（2px，兼容旧调用；color 已忽略，一律纯黑）。新代码用 rule_row/rule_main。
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

// 旧名称 → 新规范（随主题动态更新）
extern uint8_t SUBTLE;
extern uint8_t MID;
extern uint8_t GHOST;
extern uint8_t TRACK;
extern uint8_t CARD;
const int PX_TITLE = T_TITLE1;
const int PX_H1 = T_TITLE3;
const int PX_BODY = T_BODY;
const int PX_SMALL = T_FOOTNOTE;
const int PX_TINY = T_CAPTION2;
}
