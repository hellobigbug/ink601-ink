#pragma once

#include <rtthread.h>
#include "Renderer/Renderer.h"
#include "ui_event.h"

class Battery;

namespace UiTheme
{
  const int SCREEN_W = 758;
  const int SCREEN_H = 1024;
  const int STATUS_H = 48;          // 与原型一致：48 状态栏 + 题头 + 内容 + 底栏
  const int NAV_SAFE_BOTTOM = 12;   // 屏幕下边缘遮挡带，底栏不要贴边
  const int NAV_H = 72;
  const int NAV_Y = SCREEN_H - 84;  // 940：与原型 NAV_Y 完全对齐
  const int CONTENT_Y = STATUS_H;
  const int CONTENT_H = NAV_Y - STATUS_H;
  const int PAD = 12;
  const int MARGIN = 32;            // 页面左右留白（与原型 MARGIN 32 对齐）
  /* 圆角梯：只有三级，任何元素的转角都必须落在其中一级（ADR-11 修订 2）。
   *   R_LG  32  主容器（书架面板 / 设置容器 / 阅读菜单 / 首页分区框 / 票根）
   *   R_MD  20  内层卡片（列表行 / 按钮 / 目录行 / 底栏当前项）
   *   R_XS  10  封面 / 缩略图 / 小色块
   * 旧别名 RADIUS 已删除：留着它会让新代码继续写「差不多」的圆角，
   * 四级梯就白定了。 */
  const int R_LG = 32;
  const int R_MD = 20;
  const int R_XS = 10;
  const int TAB_COUNT = 4;          // 首页 / 书架 / 文件 / 设置
  const uint8_t BLACK = 0;
  const uint8_t WHITE = 255;
  const uint8_t GRAY = 120;

  // ---- 墨芯灰阶令牌（16 级，4bpp）----
  // 与原型 TOKEN 表对齐。**注意硬件约束**：快速局刷波形只驱动纯黑/白，
  // 灰阶像素不更新（见下方 GRAY_TEXT 说明），所以灰阶只能出现在
  // 「整屏 GL16 刷新」的场合；底栏/状态栏这类高频局刷区域必须保持纯黑白。
  const uint8_t G_BLACK   = 0;     // 纯黑：仅文字
  const uint8_t G_ACCENT  = 68;    // 深灰 G4：图标 / 描边 / 进度
  /* 三级灰从 G9(153) 提到 G6(102)：G9 在白纸上只有 2.85:1，
   * 16 px 注记在 212 PPI 的墨水屏上读不清。G6 白底 5.74:1、
   * 承托框 G12 上 4.2:1，仍明显轻于 G_ACCENT(68) 的正文灰。 */
  const uint8_t G_AUX     = 102;   // 三级灰 G6：注记
  const uint8_t G_HAIR    = 187;   // 发丝线 G11
  // 承托框：实测 221(G13) 在白纸旁边几乎看不见，真机对比度不足。
  // 取 204(G12)：与白纸差 20%，肉眼下能明确读成「一块浅灰底」。
  const uint8_t G_FRAME   = 204;   // 承托框 G12
  const uint8_t G_CARD    = 238;   // 容器 G14
  const uint8_t G_PAPER   = 255;   // 纸白 G15

  // 快速局刷波形只驱动纯黑/白，灰阶像素不更新；故 UI 文字统一纯黑，
  // 层次靠字号/字重/字距区分。阅读页走 GL16 仍可用灰阶。
  const uint8_t GRAY_TEXT = 0;
  const uint8_t GRAY_TEXT_LIGHT = 0;
}

// Renderer::draw_text 的 y 是"行顶 + 行高 + margin"（epd 基线），
// 该封装让 y 精确表示文字顶部的屏幕/内容坐标。
#include "font_ft.h"   /* epd_font_ft_get_ascent 等字形引擎接口 */

inline void ui_text(Renderer *r, int x, int y_top, const char *text,
                    bool bold = false, bool italic = false)
{
  // draw_text 内部会加 line_height；再减掉 ascent 使字形顶部落在 y_top
  r->draw_text(x, y_top - r->get_line_height() + epd_font_ft_get_ascent(),
               text, bold, italic);
}

// 灰度文字（EPD 4-bit 前景色）。文字灰阶不触发 GC16，可安全用于次级信息。
inline void ui_text_gray(Renderer *r, int x, int y_top, const char *text,
                         bool bold = false, uint8_t level = UiTheme::GRAY_TEXT)
{
  r->set_text_fg(level);
  ui_text(r, x, y_top, text, bold);
  r->set_text_fg(0);
}

// 带字距的文字（逐字符绘制），用于小号宽字距眉题
void ui_text_tracked(Renderer *r, int x, int y_top, const char *text,
                     int tracking, bool bold = false, uint8_t level = UiTheme::GRAY_TEXT);

// 2px 发丝线
void ui_hairline(Renderer *r, int x, int y, int w);
// 圆角矩形：填充 / 描边（描边靠外层填黑、内层填白实现）
void ui_round_fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color);
void ui_round_stroke(Renderer *r, int x, int y, int w, int h, int radius, int thickness = 2,
                     uint8_t color = 0);
// 同上，但圆角按四级梯钳到最近一级（R_LG/R_MD/R_XS）。
// 页面上任何元素的转角都应走这两个封装，避免出现第四种圆角。
void ui_round_fill_ladder(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color);
void ui_round_stroke_ladder(Renderer *r, int x, int y, int w, int h, int radius,
                            int thickness = 2, uint8_t color = 0);
int  ui_ladder_radius(int radius);
// 胶囊：只用于「高度即圆角」的情形（开关、百分比徽标），
// 结构容器一律走四级梯，不要再出现 96×44 和 166×52 两种选中块并存的旧问题。
void ui_pill_fill(Renderer *r, int x, int y, int w, int h);
void ui_pill_stroke(Renderer *r, int x, int y, int w, int h);
// 圆形返回键：56×56 圆 + 左向 chevron（全站题头统一用这一个）
void ui_back_key(Renderer *r, int x, int y, int size = 56);
// 底部抽屉的拖手柄：64×6 G11 胶囊（快捷面板 / 阅读菜单共用）
void ui_drag_handle(Renderer *r, int center_x, int y);
// 分段控件：G14 容器 + G4 实心当前项，返回各段宽度（调用方自行注册控件）
void ui_segment_bar(Renderer *r, int x, int y, int w, int h,
                    const char *const *labels, int count, int selected);
// 细进度条：G11 轨道 + G4 已读
void ui_progress(Renderer *r, int x, int y, int w, int h, int pct);
// 滑条：G11 轨道 + G4 已选 + 实心旋钮 + 白心
void ui_slider(Renderer *r, int x, int cy, int w, int pct);
// 环形进度：G11 轨道环 + G4 已读弧
void ui_ring(Renderer *r, int cx, int cy, int rad, int thick, int pct);
// 右向 chevron（列表 ›）
void ui_chevron(Renderer *r, int x, int y, int size);
void ui_chevron_left(Renderer *r, int x, int y, int size);
// 细密黑点抖动遮罩：在指定矩形铺黑白网点，用于压暗背景（纯黑白，快速局刷安全）
void ui_dither_mask(Renderer *r, int x, int y, int w, int h);
// 圆环按钮：外圈描边 + 中心文字
void ui_ring_button(Renderer *r, int cx, int cy, int radius, const char *label, bool filled = false);

// ---------------------------------------------------------------------------
// 墨芯分层原语（灰阶安全）
// ---------------------------------------------------------------------------
// 先申报 needs_gray 再填充；非 16 灰模式下自动降级为纯白，避免「画了看不见」。
void ui_layer_fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t level);
// 承托框：浅灰 G13 底、无描边（书架面板 / 首页分区）
void ui_frame(Renderer *r, int x, int y, int w, int h);
// 卡片：纸白底 + 1px 发丝（放在灰框上形成「嵌进去」的层级）
void ui_card(Renderer *r, int x, int y, int w, int h);
// 选中态实心深灰；仅用于整屏刷新区域，底栏/状态栏仍须用描边
void ui_selected_fill(Renderer *r, int x, int y, int w, int h, int radius);

// 灰阶开关：页面 draw 开头 ui_gray_begin() 表示本页要吃灰阶（会触发 GC16 全刷）；
// 不开则所有灰阶自动降级为纯白，界面仍可用（边界靠描边）。
void ui_gray_begin(void);
void ui_gray_end(void);
bool ui_gray_enabled(void);

// ---------------------------------------------------------------------------
// 控件表：页面绘制时重建，触摸时逆序命中，保证后绘制的（浮层/底栏）优先
// ---------------------------------------------------------------------------
class UiControls
{
public:
  static const int MAX_CONTROLS = 64;

  void begin() { m_count = 0; }
  bool add(int x, int y, int w, int h, int id, unsigned gestures = UI_CTL_TAP);
  // gesture_bits: UI_CTL_TAP / UI_CTL_LONG，返回控件 id，-1 表示未命中
  int hit(int x, int y, unsigned gesture_bits) const;
  int count() const { return m_count; }

private:
  struct Item
  {
    int x, y, w, h;
    int id;
    unsigned gestures;
  };
  Item m_items[MAX_CONTROLS];
  int m_count = 0;
};

extern UiControls g_ui_controls;

// ---------------------------------------------------------------------------
// 触摸桥：驱动回调只入队原始坐标，主循环统一做手势识别
// ---------------------------------------------------------------------------
typedef struct
{
  uint16_t x;
  uint16_t y;
  uint8_t evt; // 1=DOWN 2=MOVE 3=UP
} UiTouchEvent;

enum
{
  UI_TP_DOWN = 1,
  UI_TP_MOVE = 2,
  UI_TP_UP = 3
};

extern "C"
{
  extern rt_mq_t ui_touch_queue;
  extern volatile int ui_new_input_enabled;
  extern volatile int ui_request_sleep;
  extern volatile int ui_request_redraw;
  extern volatile int ui_request_shutdown;   /* 电源键长按：退出主循环→关机页→休眠 */
  // EPD 刷新会经电源时序复位 LM3630A，刷新完成后需重申用户前光亮度
  extern void ui_backlight_reassert(void);
}

class UiGestureRecognizer
{
public:
  // 喂入一个触摸采样；完成一次手势时填充 out 并返回 true
  bool feed(const UiTouchEvent &evt, UiInput &out);

private:
  bool m_active = false;
  int m_start_x = 0;
  int m_start_y = 0;
  int m_last_x = 0;
  int m_last_y = 0;
  rt_tick_t m_start_tick = 0;
  rt_tick_t m_last_tick = 0;
};

// ---------------------------------------------------------------------------
// 跨模块服务：主循环注入 renderer/battery，页面只读
// ---------------------------------------------------------------------------
namespace UiServices
{
  void setRenderer(Renderer *renderer);
  Renderer *renderer();
  void setBattery(Battery *battery);
  Battery *battery();
  int batteryPercent();
  bool batteryCharging();
}

// 顶部状态栏（绝对坐标）。左右图标，中间暂不画文字（全局字体尺寸可变）。
void ui_draw_status_bar(Renderer *renderer);

// 底栏 4 Tab 绘制（绝对坐标）；返回各 Tab 的矩形便于注册控件
void ui_draw_bottom_nav(Renderer *renderer, int selected);
void ui_get_bottom_nav_rect(int index, int &x, int &y, int &w, int &h);
