#pragma once

#include <rtthread.h>
#include "Renderer/Renderer.h"
#include "ui_event.h"
#include "kk_ui.h"   /* 几何常量单一来源：UiTheme 的屏幕/边距别名到 Kk */

class Battery;

namespace UiTheme
{
  /* 仅保留页面仍在用的几何常量。样式令牌（圆角/灰阶）统一由 Kk 设计系统提供，
   * 这里不再重复定义，避免两套数值漂移。旧 UiTheme 样式令牌与 ui_card/ui_frame/
   * ui_selected_fill/ui_layer_fill 等无调用组件已清退。 */
  const int SCREEN_W = Kk::W;       // 别名到 Kk，单一来源
  const int SCREEN_H = Kk::H;
  const int STATUS_H = 44;          // 顶部状态栏
  const int MARGIN = Kk::MARGIN;    // 页面左右留白，别名到 Kk
  const int TAB_COUNT = 3;          // 书架 / 文件 / 设置（实验：三段胶囊底栏）
  const uint8_t BLACK = 0;
  const uint8_t GRAY_TEXT = 0;      // ui_text_gray 默认前景（纯黑）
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
void ui_round_smooth(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color,
                     const int *inner);
/* 把已画好的方图裁进圆角：范围外改成 bg，边缘按覆盖比例过渡 */
void ui_round_clip(Renderer *r, int x, int y, int w, int h, int radius, uint8_t bg);
/* 只画圆角描边环，不刷白内部（用于已经画好内容的卡片补外框） */
void ui_round_stroke_ring(Renderer *r, int x, int y, int w, int h, int radius, int thickness,
                          uint8_t color);
void ui_pill_fill(Renderer *r, int x, int y, int w, int h);
void ui_pill_stroke(Renderer *r, int x, int y, int w, int h);
// 右向 chevron（列表 ›）
void ui_chevron(Renderer *r, int x, int y, int size);
// 圆环按钮：外圈描边 + 中心文字
void ui_ring_button(Renderer *r, int cx, int cy, int radius, const char *label, bool filled = false);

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
  /* 页面栈里每一层都会往同一张表里登记控件：改名页的键盘 40 个键 + 5 个按钮就 46 个，
   * 叠上底下的书架和长按菜单会超过 64，超出的部分被静默丢掉——表现就是“点取消没反应”。 */
  static const int MAX_CONTROLS = 128;

  void begin() { m_count = 0; }
  bool add(int x, int y, int w, int h, int id, unsigned gestures = UI_CTL_TAP);
  /* 小控件（开关/步进器/滑条）：命中后这一帧只局部刷新脏区
   * (rx,ry,rw,rh)（驱动层按 x 条带裁剪，y 仅作记录/日志）。
   * 脏区必须覆盖该控件引起的全部画面变化（含同行值、联动分段选中态等），
   * 拿不准就不要用这个接口——漏报的变化会被驱动记成已显示而丢失。 */
  bool add_region(int x, int y, int w, int h, int id, unsigned gestures,
                  int rx, int ry, int rw, int rh);
  // gesture_bits: UI_CTL_TAP / UI_CTL_LONG，返回控件 id，-1 表示未命中
  int hit(int x, int y, unsigned gesture_bits) const;
  /* 同 hit，并带回命中控件的脏区（rw<=0 = 无脏区/整页）。 */
  int hit_region(int x, int y, unsigned gesture_bits,
                 int *rx, int *ry, int *rw, int *rh) const;
  int count() const { return m_count; }

private:
  struct Item
  {
    int x, y, w, h;
    int id;
    unsigned gestures;
    int rx, ry, rw, rh;   /* 局部刷新脏区，rw<=0 = 无 */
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
  UI_TP_UP = 3,
  /* evt 高位标记：该采样发生在 EPD 扫描期间。扫描噪声可能误报，
   * 主循环对这类事件只做翻页预排队分类（完整 DOWN→UP + 时长/位移
   * 校验），不直接分发给页面，避免一次点击变两次翻页。 */
  UI_TP_SCAN_BUSY = 0x80
};

extern "C"
{
  extern rt_mq_t ui_touch_queue;
  extern volatile int ui_new_input_enabled;
  extern volatile int ui_touch_sleeping;   /* 1 = 睡眠态：触摸不上报、不唤醒 */
  extern volatile int ui_request_sleep;
  extern volatile int ui_request_redraw;
/* 工作线程把整幅照片解码完时置 1：主循环据此给这一帧补一次“先刷白再全刷”，
 * 否则照片是跟着“正在打开…”的占位走局刷出来的，灰阶不准还留残影。 */
extern volatile int ui_request_white_first;
  extern volatile int ui_skip_flush_once;   /* 本帧内容尚未就绪：跳过本次 EPD 刷新，等排版完成后的重绘 */
  extern volatile int ui_request_shutdown;
  extern volatile int ui_freeze;   /* 电源键长按：退出主循环→关机页→休眠 */
  /* 抖动允许输出的最低灰阶级别（msh: grayfloor <0..15>）。
   *
   * 本机面板的全刷响应在第 5 级有个回跳：0~4 是一条从黑到白的斜坡，5~15 是另一条。
   * 两条各自单调，但合起来不单调——第 5 级比第 3、4 级还黑。标定表假设单调，
   * 表达不了这个回跳。实际做法是只用 5~15 这 11 级，范围一样是黑到白，
   * 级别少 5 个但保证单调。 */
  extern volatile int g_gray_level_floor;
  /* 灰阶诊断图把界面冻住供拍照：到点自动解冻，避免屏幕永远不更新。0 = 不过期。 */
  extern volatile rt_tick_t ui_freeze_deadline;
  void ui_freeze_release(void);   /* 立刻解冻并清掉自动解冻期限 */
  extern volatile int ui_usb_mode_request;  /* 手动请求进入 USB 存储模式（文件页「U 盘模式」） */
  /* 存储卸载/下电前置 1：封面、书架扫描、相册缩略图工作线程在任务边界停住，
   * 避免卸载文件系统时线程仍在读 sdcard（elm UAF）。完成后清 0 恢复。 */
  extern volatile int ui_storage_pause_req;
  /* 存储暂停的统一开关（替代直接写 ui_storage_pause_req）：置位/清零时
   * 广播唤醒所有已注册的后台 worker——置位让空闲 worker 立刻醒来停到
   * 任务边界（parked 尽快为真，缩短卸载/休眠前等待），清零让停住的
   * worker 立刻恢复，不再靠 50~100ms 轮询发现。 */
  void ui_storage_pause_set(int on);
  /* 后台 worker 唤醒注册表：worker 持有自己的信号量，入队方 release 它，
   * 空闲/暂停等待都阻塞在信号量上（带超时兜底防漏唤醒）。注册一次，
   * 信号量由 worker 静态持有、永不销毁。 */
  void ui_worker_wake_register(rt_sem_t sem);
  void ui_worker_wake_all(void);
  /* 长任务（建索引、大图解码）周期性调用，刷新 UI 心跳，避免看门狗误复位。 */
  void ui_heartbeat_feed(void);
  /* 残影压力测试：msh ghosttest 置周期数，主循环执行测试图案序列。 */
  extern volatile int ui_ghost_test_cycles;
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
  // 屏刷新期间丢弃触摸后清掉按压状态，避免下一次按下被当成补发双击
  void reset() { m_active = false; m_last_tick = 0; }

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

// 当前时间（东八区）；没有 RTC 时返回 -1 / 0
void ui_get_clock(int *hh, int *mm);
// 当前日期：月 / 日 / 星期（0 = 周日）；没有 RTC 时返回 0
void ui_get_date(int *mon, int *day, int *wday);

// 顶部状态栏（绝对坐标）。左右图标，中间暂不画文字（全局字体尺寸可变）。
void ui_draw_status_bar(Renderer *renderer);

// 底栏（实验：三段胶囊 + 细竖线 + 上下翻页胶囊）绘制（绝对坐标）
void ui_draw_bottom_nav(Renderer *renderer, int selected, bool up = false, bool down = false);
void ui_get_bottom_nav_rect(int index, int &x, int &y, int &w, int &h);
// 翻页胶囊左右两半的热区（id 由调用方给：上一页 / 下一页）
void ui_get_pager_rect(int half, int &x, int &y, int &w, int &h);
// 状态栏 + 底栏；内容不变时复用上次的像素
void ui_draw_chrome(Renderer *renderer, int selected, bool up = false, bool down = false);
