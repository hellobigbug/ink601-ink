#pragma once

#include <rtthread.h>
#include "Renderer/Renderer.h"
#include "ui_event.h"

class Battery;

namespace UiTheme
{
  const int SCREEN_W = 758;
  const int SCREEN_H = 1024;
  const int STATUS_H = 44;          // 顶部状态栏
  const int NAV_H = 88;             // 底部浮动标签栏
  const int NAV_Y = 920;            // 底部安全边 16px（1024-88-16）
  const int CONTENT_Y = STATUS_H;
  const int CONTENT_H = NAV_Y - STATUS_H;
  const int PAD = 12;
  const int MARGIN = 32;            // 页面左右留白
  const int R_LG = 40;
  const int R_MD = 24;
  const int R_XS = 14;
  const int RADIUS = R_MD;
  const int TAB_COUNT = 3;          // 书库 / 文件 / 设置
  const uint8_t BLACK = 0;
  const uint8_t WHITE = 255;
  const uint8_t GRAY = 120;
  const uint8_t G_BLACK   = 0;
  const uint8_t G_ACCENT  = 68;
  const uint8_t G_AUX     = 153;
  const uint8_t G_HAIR    = 187;
  const uint8_t G_FRAME   = 204;
  const uint8_t G_CARD    = 170;
  const uint8_t G_PAPER   = 255;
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

// 2px 发丝线（旧接口，内部改为 4px 圆角分隔条）
void ui_hairline(Renderer *r, int x, int y, int w);
// 圆角分隔条：4px 厚、两端半圆；y 与旧 2px 发丝线对齐（条覆盖 y-1..y+2）。
void ui_rule_bar(Renderer *r, int x, int y, int w, uint8_t color = 0);
// 圆角矩形：填充 / 描边（描边靠外层填黑、内层填白实现）
void ui_round_fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color);
void ui_round_stroke(Renderer *r, int x, int y, int w, int h, int radius, int thickness = 2,
                     uint8_t color = 0);
void ui_pill_fill(Renderer *r, int x, int y, int w, int h);
void ui_pill_stroke(Renderer *r, int x, int y, int w, int h);
// 右向 chevron（列表 ›）
void ui_chevron(Renderer *r, int x, int y, int size);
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
  uint32_t ms; // 上报时刻（毫秒），用于统计“点击→处理”的输入延迟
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
  extern volatile int ui_touch_sleeping;   /* 1 = 睡眠态：触摸不上报、不唤醒 */
  extern volatile int ui_request_sleep;
  extern volatile int ui_request_redraw;
  extern volatile int ui_skip_flush_once;   /* 本帧内容尚未就绪：跳过本次 EPD 刷新，等排版完成后的重绘 */
  extern volatile int ui_request_shutdown;
  extern volatile int ui_freeze;   /* 电源键长按：退出主循环→关机页→休眠 */
  extern volatile int ui_usb_mode_request;  /* 手动请求进入 USB 存储模式（文件页「U 盘模式」） */
  /* 电源键长按状态（按键线程写、主循环读） */
  extern volatile int g_pwr_down;
  extern volatile rt_tick_t g_pwr_down_ms;
  extern volatile int g_pwr_dialog_open;
  extern volatile int g_pwr_dialog_done;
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
// 状态栏 + 标签栏；内容不变时复用上次的像素
void ui_draw_chrome(Renderer *renderer, int selected);
