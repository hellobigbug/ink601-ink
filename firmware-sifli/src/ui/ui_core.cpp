#include "ui_core.h"

#include <rtdevice.h>
#include <time.h>
#include <string.h>
#include <math.h>

#include "boards/battery/Battery.h"
#include "boards/controls/Actions.h"
#include "kk_ui.h"
#include "ui_settings.h"
#include "epub_mem.h"
#include "epd_driver.h"

UiControls g_ui_controls;

rt_mq_t ui_touch_queue = RT_NULL;
volatile int ui_new_input_enabled = 0;
volatile int ui_touch_sleeping = 0;   /* 1 = 睡眠态：触摸上报全部丢弃，不唤醒主循环 */
volatile int ui_request_sleep = 0;
volatile int ui_request_redraw = 0;
volatile int ui_skip_flush_once = 0;
volatile int ui_request_shutdown = 0;
volatile int ui_freeze = 0;   /* 1 = 暂停重绘（导出帧缓冲期间保证画面完整） */
volatile int ui_usb_mode_request = 0;
volatile int g_pwr_down = 0;
volatile rt_tick_t g_pwr_down_ms = 0;
volatile int g_pwr_dialog_open = 0;
volatile int g_pwr_dialog_done = 0;

// ---------------------------------------------------------------------------
// 控件表
// ---------------------------------------------------------------------------
bool UiControls::add(int x, int y, int w, int h, int id, unsigned gestures)
{
  if (m_count >= MAX_CONTROLS || w <= 0 || h <= 0)
  {
    return false;
  }
  Item &it = m_items[m_count++];
  it.x = x;
  it.y = y;
  it.w = w;
  it.h = h;
  it.id = id;
  it.gestures = gestures;
  return true;
}

int UiControls::hit(int x, int y, unsigned gesture_bits) const
{
  for (int i = m_count - 1; i >= 0; i--)
  {
    const Item &it = m_items[i];
    if ((it.gestures & gesture_bits) == 0)
    {
      continue;
    }
    if (x >= it.x && x < it.x + it.w && y >= it.y && y < it.y + it.h)
    {
      return it.id;
    }
  }
  return -1;
}

// ---------------------------------------------------------------------------
// 手势识别
// ---------------------------------------------------------------------------
bool UiGestureRecognizer::feed(const UiTouchEvent &evt, UiInput &out)
{
  rt_tick_t now = rt_tick_get();

  if (evt.evt == UI_TP_DOWN)
  {
    if (m_active)
    {
      /* GT967 在手指按住期间每个上报都发 DOWN；短间隔内一律视为同一次
       * 按压的移动，否则一次按压会被当成连续点击。 */
      if (now - m_last_tick <= rt_tick_from_millisecond(400))
      {
        m_last_x = evt.x;
        m_last_y = evt.y;
        m_last_tick = now;
        return false;
      }

      // 超过 400ms 没有事件，通常是 UP 丢了：为上一次按压补发 TAP
      int px = m_last_x;
      int py = m_last_y;
      int sx = m_start_x;
      int sy = m_start_y;
      m_active = true;
      m_start_x = evt.x;
      m_start_y = evt.y;
      m_last_x = evt.x;
      m_last_y = evt.y;
      m_start_tick = now;
      m_last_tick = now;
      out.gesture = UiGesture::TAP;
      out.x = px;
      out.y = py;
      out.start_x = sx;
      out.start_y = sy;
      return true;
    }
    m_active = true;
    m_start_x = evt.x;
    m_start_y = evt.y;
    m_last_x = evt.x;
    m_last_y = evt.y;
    m_start_tick = now;
    m_last_tick = now;
    return false;
  }

  if (evt.evt == UI_TP_MOVE)
  {
    m_last_x = evt.x;
    m_last_y = evt.y;
    m_last_tick = now;
    return false;
  }

  if (evt.evt != UI_TP_UP || !m_active)
  {
    return false;
  }
  m_active = false;
  m_last_tick = now;

  const int dx = evt.x - m_start_x;
  const int dy = evt.y - m_start_y;
  const int adx = dx < 0 ? -dx : dx;
  const int ady = dy < 0 ? -dy : dy;
  const rt_tick_t held = rt_tick_get() - m_start_tick;

  out.x = evt.x;
  out.y = evt.y;
  out.start_x = m_start_x;
  out.start_y = m_start_y;
  out.gesture = UiGesture::NONE;

  if (adx > 72 || ady > 72)
  {
    if (adx > ady)
    {
      out.gesture = dx > 0 ? UiGesture::SWIPE_RIGHT : UiGesture::SWIPE_LEFT;
    }
    else
    {
      out.gesture = dy > 0 ? UiGesture::SWIPE_DOWN : UiGesture::SWIPE_UP;
    }
    return true;
  }

  if (held >= rt_tick_from_millisecond(800))
  {
    out.gesture = UiGesture::LONG;
  }
  else
  {
    out.gesture = UiGesture::TAP;
  }
  return true;
}

// ---------------------------------------------------------------------------
// 服务
// ---------------------------------------------------------------------------
namespace
{
  Renderer *s_renderer = nullptr;
  Battery *s_battery = nullptr;
}

namespace UiServices
{
  void setRenderer(Renderer *renderer) { s_renderer = renderer; }
  Renderer *renderer() { return s_renderer; }
  void setBattery(Battery *battery) { s_battery = battery; }
  Battery *battery() { return s_battery; }

  int batteryPercent()
  {
    return s_battery ? s_battery->get_percentage() : -1;
  }

  bool batteryCharging()
  {
    return s_battery ? s_battery->is_charging() : false;
  }
}

// ---------------------------------------------------------------------------
// 顶栏/底栏
// ---------------------------------------------------------------------------
extern "C"
{
  extern const uint32_t bluetooth_icon_width;
  extern const uint32_t bluetooth_icon_height;
  extern const uint8_t bluetooth_connected_map[];
  extern const uint8_t bluetooth_disconnected_map[];
}

extern bool bluetooth_ui_enabled;
extern volatile int g_bluetooth_connected;

// ---------------------------------------------------------------------------
// 绘图助手（Apple 式：发丝线、胶囊、圆角卡、宽字距眉题）
// ---------------------------------------------------------------------------
void ui_text_tracked(Renderer *r, int x, int y_top, const char *text,
                     int tracking, bool bold, uint8_t level)
{
  r->set_text_fg(level);
  int cx = x;
  const char *p = text;
  char buf[8];
  while (*p)
  {
    unsigned char c = (unsigned char)*p;
    int len = 1;
    if ((c & 0xE0) == 0xC0) len = 2;
    else if ((c & 0xF0) == 0xE0) len = 3;
    else if ((c & 0xF8) == 0xF0) len = 4;
    if (len >= (int)sizeof(buf))
    {
      break;
    }
    memcpy(buf, p, len);
    buf[len] = '\0';
    ui_text(r, cx, y_top, buf, bold);
    cx += r->get_text_width(buf, bold) + tracking;
    p += len;
  }
  r->set_text_fg(0);
}

void ui_rule_bar(Renderer *r, int x, int y, int w, uint8_t color)
{
  if (!r || w <= 0) return;
  ui_round_fill(r, x, y - 1, w, 4, 2, color);
}

void ui_hairline(Renderer *r, int x, int y, int w)
{
  ui_rule_bar(r, x, y, w, 0);
}

void ui_round_fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color)
{
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (radius <= 0)
  {
    r->fill_rect(x, y, w, h, color);
    return;
  }
  r->fill_rect(x + radius, y, w - radius * 2, h, color);
  r->fill_rect(x, y + radius, w, h - radius * 2, color);
  r->fill_circle(x + radius, y + radius, radius, color);
  r->fill_circle(x + w - radius - 1, y + radius, radius, color);
  r->fill_circle(x + radius, y + h - radius - 1, radius, color);
  r->fill_circle(x + w - radius - 1, y + h - radius - 1, radius, color);
}

static int ui_isqrt(int v)
{
  int s = (int)sqrtf((float)v);
  while (s * s > v) s--;
  while ((s + 1) * (s + 1) <= v) s++;
  return s;
}

// 圆角矩形在扫描轴位置 i 处的跨度 [lo,hi]（精确圆方程，无中点画圆误差）
static void ui_round_span(int span_len, int scan_len, int radius, int i, int *lo, int *hi)
{
  int d = 0;
  if (i < radius) d = radius - i;
  else if (i > scan_len - 1 - radius) d = i - (scan_len - 1 - radius);
  if (d <= 0) { *lo = 0; *hi = span_len - 1; return; }
  int ext = ui_isqrt(radius * radius - d * d);
  int inset = radius - ext;
  *lo = inset;
  *hi = span_len - 1 - inset;
}

void ui_round_stroke(Renderer *r, int x, int y, int w, int h, int radius, int thickness, uint8_t color)
{
  /* 尊重调用方厚度，仅保留 2px 墨水屏可辨识下限。
   * 层次由调用点决定：发丝/小控件 2px、结构卡 3px、强调 4px。 */
  if (thickness < 1) thickness = 1;
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (w <= 0 || h <= 0) return;
  if (radius <= 0)
  {
    r->fill_rect(x, y, w, thickness, 0);
    r->fill_rect(x, y + h - thickness, w, thickness, 0);
    r->fill_rect(x, y + thickness, thickness, h - 2 * thickness, 0);
    r->fill_rect(x + w - thickness, y + thickness, thickness, h - 2 * thickness, 0);
    return;
  }
  if (thickness * 2 >= w || thickness * 2 >= h)
  {
    ui_round_fill(r, x, y, w, h, radius, 0);
    return;
  }
  int r2 = radius - thickness;
  if (r2 < 0) r2 = 0;
  int w2 = w - 2 * thickness, h2 = h - 2 * thickness;
  /* 直边段用整条 fill_rect；只有两端各 radius 列的转角需要逐列扫描
   * （旧实现整条边逐列画，710px 宽的底栏一帧多出上万次 PSRAM 单字节写）。 */
  r->fill_rect(x + radius, y, w - 2 * radius, thickness, color);
  r->fill_rect(x + radius, y + h - thickness, w - 2 * radius, thickness, color);
  r->fill_rect(x, y + radius, thickness, h - 2 * radius, color);
  r->fill_rect(x + w - thickness, y + radius, thickness, h - 2 * radius, color);
  r->fill_rect(x + thickness, y + thickness, w2, h2, 255);
  /* 按列扫描：外轮廓垂直跨度填黑、内轮廓填白，环厚径向均匀（旧嵌套填充法
   * 角部环厚 1-3px 抖动 → "歪歪扭扭"）。w=1 的 fill_rect 在帧缓冲是单行
   * 连续 memset，不触发 PSRAM 跨步写。 */
  for (int c = 0; c < w; c++)
  {
    if (c >= radius && c < w - radius) continue;
    int t, b;
    ui_round_span(h, w, radius, c, &t, &b);
    if (t > b) continue;
    r->fill_rect(x + c, y + t, 1, b - t + 1, color);
    int j = c - thickness;
    if (j >= 0 && j < w2)
    {
      int t2, b2;
      ui_round_span(h2, w2, r2, j, &t2, &b2);
      if (t2 <= b2)
        r->fill_rect(x + c, y + thickness + t2, 1, b2 - t2 + 1, 255);
    }
  }
}

void ui_pill_fill(Renderer *r, int x, int y, int w, int h)
{
  ui_round_fill(r, x, y, w, h, h / 2, 0);
}

void ui_pill_stroke(Renderer *r, int x, int y, int w, int h)
{
  ui_round_stroke(r, x, y, w, h, h / 2, 2);
}

void ui_chevron(Renderer *r, int x, int y, int size)
{
  for (int i = 0; i < size; i++)
  {
    r->fill_rect(x + i, y + i, 3, 3, 0);
    r->fill_rect(x + i, y + size * 2 - i, 3, 3, 0);
  }
}

// 细密黑点遮罩：3px 网格上 1px 黑点（约 11% 覆盖），压暗背景但保留可读性。
// 纯黑白网点，快速局刷可正常驱动。
void ui_dither_mask(Renderer *r, int x, int y, int w, int h)
{
  /* 快速路径：竖屏帧缓冲里每个 UI 点直接改一个 4bpp nibble（清为 0）。
   * 快捷面板/电源菜单每帧要铺约 4.5 万个网点，逐点 draw_pixel 的旋转、
   * 边界检查与函数调用是拖动卡顿的主要来源；这里按帧缓冲行序直接写入。 */
  uint8_t *fb = r->raw_framebuffer();
  if (fb && epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT)
  {
    const int stride = EPD_WIDTH / 2;
    const int ox = x + r->get_margin_left();
    const int oy = y + r->get_margin_top();
    for (int yy = y; yy < y + h; yy += 3)
    {
      const int row = (yy - y) / 3;
      const int xoff = (row & 1) ? 1 : 0;
      const int sy = oy + yy;
      if (sy < 0 || sy >= EPD_WIDTH) continue;
      const size_t byte_col = (size_t)(sy >> 1);
      const uint8_t keep = (sy & 1) ? 0x0Fu : 0xF0u;
      int xx = x + xoff;
      int ux = ox + xx;
      if (ux < 0)
      {
        const int skip = (-ux + 2) / 3;
        xx += skip * 3;
        ux += skip * 3;
      }
      if (ux >= EPD_HEIGHT) continue;
      int stop = x + w;
      if (ox + stop > EPD_HEIGHT) stop = EPD_HEIGHT - ox;
      uint8_t *p = fb + (size_t)(EPD_HEIGHT - 1 - ux) * stride + byte_col;
      const int step = stride * 3;
      for (; xx < stop; xx += 3, p -= step)
      {
        *p &= keep;
      }
    }
    return;
  }
  for (int yy = y; yy < y + h; yy += 3)
  {
    int row = (yy - y) / 3;
    int xoff = (row & 1) ? 1 : 0;   // 交错排布，网点更均匀
    for (int xx = x + xoff; xx < x + w; xx += 3)
    {
      r->draw_pixel(xx, yy, 0);
    }
  }
}

// 圆环按钮：以 (cx,cy) 为圆心。filled=true 时黑底白字，否则白底黑字黑环。
void ui_ring_button(Renderer *r, int cx, int cy, int radius, const char *label, bool filled)
{
  int d = radius * 2;
  int x = cx - radius;
  int y = cy - radius;
  if (filled)
  {
    r->fill_circle(cx, cy, radius, 0);
    r->set_text_fg(15);
  }
  else
  {
    /* 精确圆环（跨度法），避免中点画圆环厚抖动 */
    ui_round_stroke(r, cx - radius, cy - radius, radius * 2, radius * 2, radius, 2);
    r->set_text_fg(0);
  }
  int lh = r->get_line_height();
  int tw = r->get_text_width(label);
  ui_text(r, cx - tw / 2, cy - lh / 2, label);
  r->set_text_fg(0);
  (void)d;
}

// 5x7 点阵数字：状态栏时钟不随阅读字号变化
static const uint8_t kDigitBits[10][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, // 0
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, // 2
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}, // 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, // 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, // 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, // 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, // 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, // 8
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, // 9
};

static void draw_big_digit(Renderer *r, int x, int y, int d)
{
  if (d < 0 || d > 9) return;
  for (int row = 0; row < 7; row++)
  {
    uint8_t bits = kDigitBits[d][row];
    for (int col = 0; col < 5; col++)
    {
      if (bits & (1 << (4 - col)))
      {
        r->fill_rect(x + col * 2, y + row * 2, 2, 2, 0);
      }
    }
  }
}

// 返回绘制宽度
static int draw_clock(Renderer *r, int x, int y)
{
  static rt_device_t rtc = RT_NULL;
  static int rtc_looked = 0;
  time_t ts = 0;
  if (!rtc_looked)
  {
    rtc = rt_device_find("rtc");
    rtc_looked = 1;
  }
  if (rtc)
  {
    rt_uint32_t raw = 0;
    if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) == RT_EOK)
    {
      ts = (time_t)raw;
    }
  }

  int hour = -1, minute = -1;
  if (ts > 0)
  {
    time_t local = ts + 8 * 3600; // 东八区
    hour = (int)((local / 3600) % 24);
    minute = (int)((local / 60) % 60);
  }

  const int dw = 10;   // 数字宽（5 列 × 2px）
  const int gap = 4;
  const int cw = 2;    // 冒号宽
  int cx = x;
  for (int i = 0; i < 5; i++)
  {
    if (i == 2)
    {
      r->fill_rect(cx, y + 4, cw, 2, 0);
      r->fill_rect(cx, y + 10, cw, 2, 0);
      cx += cw + gap;
      continue;
    }
    if (hour < 0)
    {
      // 未校时显示 --:--
      r->fill_rect(cx + 1, y + 10, dw - 2, 2, 0);
    }
    else
    {
      int idx = (i == 0) ? hour / 10 : (i == 1) ? hour % 10 : (i == 3) ? minute / 10 : minute % 10;
      draw_big_digit(r, cx, y, idx);
    }
    cx += dw + gap;
  }
  return cx - x;
}

static void draw_battery(Renderer *r)
{
  Battery *b = UiServices::battery();
  const int w = 36;
  const int h = 18;
  const int nub_w = 3;
  /* 电池右缘（含正极凸起 x+w+2+nub_w）对齐内容右边界 SCREEN_W - MARGIN */
  const int x = UiTheme::SCREEN_W - UiTheme::MARGIN - w - nub_w - 2;
  const int y = (UiTheme::STATUS_H - h) / 2;
  const int pct = b ? b->get_percentage() : -1;

  // 百分比数字（点阵，与时钟同款），在图标左侧
  if (pct >= 0)
  {
    int p = pct > 100 ? 100 : pct;
    int dx = x - 20;   /* 与电池图标留 20px 间隙，原 12px 会压到图标 */
    if (p >= 100) { draw_big_digit(r, dx - 24, y + 2, 1); draw_big_digit(r, dx - 12, y + 2, 0); draw_big_digit(r, dx, y + 2, 0); }
    else if (p >= 10) { draw_big_digit(r, dx - 12, y + 2, p / 10); draw_big_digit(r, dx, y + 2, p % 10); }
    else { draw_big_digit(r, dx, y + 2, p); }
  }

  // 外壳：2px 圆角描边；电量从左向右填充；正极居中
  ui_round_stroke(r, x, y, w, h, 4, 2);
  if (pct > 0)
  {
    int p = pct > 100 ? 100 : pct;
    int fill_w = (w - 6) * p / 100;
    if (fill_w > 0) r->fill_rect(x + 3, y + 3, fill_w, h - 6, 0);
  }
  r->fill_rect(x + w + 2, y + (h - 8) / 2, nub_w, 8, 0);

  if (b && b->is_charging())
  {
    int cx = x + w / 2;
    int cy = y + h / 2;
    r->fill_triangle(cx + 3, cy - 7, cx - 1, cy + 2, cx + 5, cy + 2, 255);
    r->fill_triangle(cx + 3, cy - 7, cx + 5, cy + 2, cx + 8, cy - 2, 255);
    r->fill_triangle(cx - 3, cy + 7, cx + 1, cy - 2, cx - 5, cy - 2, 255);
    r->fill_triangle(cx - 3, cy + 7, cx - 5, cy - 2, cx - 8, cy + 2, 255);
  }
  if (pct >= 0 && pct < 20)
  {
    r->fill_rect(x + w / 2 - 1, y + 3, 2, h - 6, 0);
  }
}

static void draw_bluetooth(Renderer *r)
{
  int battery_w = 40;
  // 与电池紧凑：间隔 12px
  int x = UiTheme::SCREEN_W - UiTheme::MARGIN - 2 - battery_w - 12 - (int)bluetooth_icon_width;
  int y = (UiTheme::STATUS_H - (int)bluetooth_icon_height) / 2;

  if (!bluetooth_ui_enabled)
  {
    r->fill_rect(x, y, (int)bluetooth_icon_width, (int)bluetooth_icon_height, 255);
    return;
  }
  const uint8_t *icon = g_bluetooth_connected ? bluetooth_connected_map : bluetooth_disconnected_map;
  r->show_img(x, y, (int)bluetooth_icon_width, (int)bluetooth_icon_height, icon);
}

static void chrome_time(int *hh, int *mm)
{
  static rt_device_t rtc = RT_NULL;
  static int looked = 0;
  if (!looked) { rtc = rt_device_find("rtc"); looked = 1; }
  *hh = -1; *mm = 0;
  if (!rtc) return;
  rt_uint32_t raw = 0;
  if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) != RT_EOK) return;
  time_t local = (time_t)raw + 8 * 3600;   // 东八区
  *hh = (int)((local / 3600) % 24);
  *mm = (int)((local / 60) % 60);
}

/* iOS 式状态栏：左侧时间，右侧电池（可选百分比、蓝牙状态） */
void ui_draw_status_bar(Renderer *renderer)
{
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  renderer->fill_rect(0, 0, UiTheme::SCREEN_W, UiTheme::STATUS_H, UiTheme::WHITE);

  int hh = -1, mm = 0;
  chrome_time(&hh, &mm);
  char clock[12];
  if (hh >= 0) rt_snprintf(clock, sizeof(clock), "%d:%02d", hh, mm);
  else rt_snprintf(clock, sizeof(clock), "--:--");
  Kk::text(renderer, UiTheme::MARGIN, (UiTheme::STATUS_H - 22) / 2, clock, 22, true, UiTheme::BLACK);

  Battery *b = UiServices::battery();
  const int pct = b ? b->get_percentage() : -1;
  const bool chg = b && b->is_charging();
  const int cy = UiTheme::STATUS_H / 2;
  const int right = UiTheme::SCREEN_W - UiTheme::MARGIN;
  Kk::battery_pill(renderer, right, cy, pct, chg);
  int cursor = right - 62;
  if (ui_settings().batt_pct && pct >= 0)
  {
    char pb[8];
    rt_snprintf(pb, sizeof(pb), "%d%%", pct > 100 ? 100 : pct);
    Kk::text_r(renderer, cursor, (UiTheme::STATUS_H - 20) / 2, pb, 20, true, UiTheme::BLACK);
    cursor -= 52;
  }
  if (bluetooth_ui_enabled)
  {
    Kk::icon(renderer, Kk::IC_BT, cursor - 10, cy, 18, UiTheme::BLACK);
    if (g_bluetooth_connected)
      renderer->fill_circle(cursor - 1, cy + 8, 3, UiTheme::BLACK);
  }
}

void ui_get_bottom_nav_rect(int index, int &x, int &y, int &w, int &h)
{
  static const int centers[UiTheme::TAB_COUNT] = {182, 379, 576};
  const int cx = centers[index < 0 ? 0 : (index >= UiTheme::TAB_COUNT ? UiTheme::TAB_COUNT - 1 : index)];
  w = 200;
  x = cx - w / 2;
  y = Kk::TAB_Y - 16;
  h = Kk::TAB_H + 26;
}

void ui_draw_bottom_nav(Renderer *renderer, int selected)
{
  static const char *kLabels[UiTheme::TAB_COUNT] = {"书库", "文件", "设置"};
  static const int centers[UiTheme::TAB_COUNT] = {182, 379, 576};
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  /* 浅色面板整体上移 6px；选中梯形上探 6px、下探 8px，上下四角均圆角；
   * 文字垂直居中（按字形视觉中心对齐面板中线）。 */
  const int bx = 32, by = Kk::TAB_Y - 6, bw = Kk::W - bx * 2, bh = Kk::TAB_H;
  Kk::panel(renderer, bx, by, bw, bh, 8, Kk::G_CARD);
  if (selected >= 0 && selected < UiTheme::TAB_COUNT)
    Kk::trapezoid_rounded(renderer, centers[selected], by - 6, by + bh + 8, 83, 98, 8, 8,
                          Kk::G_ACCENT);
  for (int i = 0; i < UiTheme::TAB_COUNT; i++)
  {
    const bool sel = (i == selected);
    Kk::text_c(renderer, centers[i], 943, kLabels[i], 24, sel,
                     sel ? Kk::PAPER : Kk::INK);
  }
}

// ---- 状态栏 / 标签栏像素缓存：内容没变时直接整块拷回，省掉每帧约 28ms 的重绘 ----
static uint8_t *s_chrome_status = nullptr;
static uint8_t *s_chrome_tabs = nullptr;
static uint32_t s_chrome_key = 0xFFFFFFFFu;
static const int CHROME_TAB_Y0 = Kk::TAB_Y - 20;

/* 竖屏帧缓冲：屏幕的一列 x 对应一段连续字节；按列整段拷贝。
 * save：帧缓冲 → 紧凑缓存；load：紧凑缓存 → 帧缓冲 */
static void fb_region_save(uint8_t *dst, const uint8_t *fb, int y0, int y1)
{
  const int stride = EPD_WIDTH / 2;
  const size_t len = (size_t)((y1 - y0) / 2);
  for (int x = 0; x < EPD_HEIGHT; x++)
  {
    memcpy(dst + (size_t)x * len, fb + (size_t)(EPD_HEIGHT - 1 - x) * stride + y0 / 2, len);
  }
}

static void fb_region_load(uint8_t *fb, const uint8_t *src, int y0, int y1)
{
  const int stride = EPD_WIDTH / 2;
  const size_t len = (size_t)((y1 - y0) / 2);
  for (int x = 0; x < EPD_HEIGHT; x++)
  {
    memcpy(fb + (size_t)(EPD_HEIGHT - 1 - x) * stride + y0 / 2, src + (size_t)x * len, len);
  }
}

void ui_draw_chrome(Renderer *renderer, int selected)
{
  if (!s_chrome_status)
  {
    s_chrome_status = (uint8_t *)epub_mem_malloc(EPD_HEIGHT * (Kk::STATUS_H / 2));
    s_chrome_tabs = (uint8_t *)epub_mem_malloc(EPD_HEIGHT * ((Kk::SAFE_BOTTOM - CHROME_TAB_Y0) / 2 + 1));
  }
  int hh = -1, mm = 0;
  chrome_time(&hh, &mm);
  Battery *b = UiServices::battery();
  const int pct = b ? b->get_percentage() : -1;
  uint8_t *fb = renderer->raw_framebuffer();
  uint32_t key = ((uint32_t)(selected + 1) << 27) ^ ((uint32_t)(hh + 1) << 22) ^ ((uint32_t)mm << 16) ^
                 ((uint32_t)(pct + 1) << 8) ^ ((b && b->is_charging()) ? 0x80u : 0u) ^
                 ((bluetooth_ui_enabled ? 1u : 0u) << 6) ^ ((g_bluetooth_connected ? 1u : 0u) << 5) ^
                 ((ui_settings().batt_pct ? 1u : 0u) << 4) ^ (Kk::is_bw() ? 1u : 0u);
  if (fb && s_chrome_status && s_chrome_tabs && key == s_chrome_key)
  {
    fb_region_load(fb, s_chrome_status, 0, Kk::STATUS_H);
    fb_region_load(fb, s_chrome_tabs, CHROME_TAB_Y0, Kk::SAFE_BOTTOM);
    return;
  }
  ui_draw_status_bar(renderer);
  ui_draw_bottom_nav(renderer, selected);
  if (fb && s_chrome_status && s_chrome_tabs)
  {
    fb_region_save(s_chrome_status, fb, 0, Kk::STATUS_H);
    fb_region_save(s_chrome_tabs, fb, CHROME_TAB_Y0, Kk::SAFE_BOTTOM);
    s_chrome_key = key;
  }
}

// ---------------------------------------------------------------------------
// msh 诊断：uitap x y / uiswipe x1 y1 x2 y2 —— 注入触摸用于远程验证
// ---------------------------------------------------------------------------
extern rt_mq_t ui_queue;

static int ui_atoi(const char *s)
{
  int v = 0;
  while (*s >= '0' && *s <= '9')
  {
    v = v * 10 + (*s - '0');
    s++;
  }
  return v;
}

static void ui_send_touch(int x, int y, int evt)
{
  if (!ui_touch_queue)
  {
    return;
  }
  UiTouchEvent e;
  e.x = (uint16_t)x;
  e.y = (uint16_t)y;
  e.evt = (uint8_t)evt;
  e.ms = (uint32_t)rt_tick_get_millisecond();
  rt_mq_send(ui_touch_queue, &e, sizeof(e));
}

static void ui_wake_main(void)
{
  if (ui_queue)
  {
    UIAction a = UI_TOUCH_EVENT;
    rt_mq_send(ui_queue, &a, sizeof(a));
  }
}

static int uitap(int argc, char **argv)
{
  if (argc < 3)
  {
    rt_kprintf("usage: uitap <x> <y>\n");
    return 0;
  }
  int x = ui_atoi(argv[1]);
  int y = ui_atoi(argv[2]);
  ui_send_touch(x, y, UI_TP_DOWN);
  ui_send_touch(x, y, UI_TP_UP);
  ui_wake_main();
  rt_kprintf("uitap %d,%d\n", x, y);
  return 0;
}
MSH_CMD_EXPORT(uitap, inject a tap);

static int uiswipe(int argc, char **argv)
{
  if (argc < 5)
  {
    rt_kprintf("usage: uiswipe <x1> <y1> <x2> <y2>\n");
    return 0;
  }
  int x1 = ui_atoi(argv[1]);
  int y1 = ui_atoi(argv[2]);
  int x2 = ui_atoi(argv[3]);
  int y2 = ui_atoi(argv[4]);
  ui_send_touch(x1, y1, UI_TP_DOWN);
  for (int i = 1; i <= 4; i++)
  {
    ui_send_touch(x1 + (x2 - x1) * i / 5, y1 + (y2 - y1) * i / 5, UI_TP_MOVE);
  }
  ui_send_touch(x2, y2, UI_TP_UP);
  ui_wake_main();
  rt_kprintf("uiswipe %d,%d -> %d,%d\n", x1, y1, x2, y2);
  return 0;
}
MSH_CMD_EXPORT(uiswipe, inject a swipe);

// ---------------------------------------------------------------------------
// 墨芯分层原语：灰阶安全版
// ---------------------------------------------------------------------------
// 灰阶填充必须先向渲染器申报（needs_gray），否则局刷波形不会驱动这些像素，
// 表现为「画上去但屏幕上没变」。非 16 灰模式下降级为纯白，保证可见。
void ui_layer_fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t level)
{
  if (level == 0 || level == 255)
  {
    ui_round_fill(r, x, y, w, h, radius, level);
    return;
  }
  /* needs_gray() 是「声明本轮含灰阶」，一旦调用本帧就会走 GC16 全刷。
   * 所以不能用它来判断能力——那样会陷入「不调 has_gray 永远是 false」的死循环。
   * 规则改为：**只在页面已经决定要吃灰阶时才铺灰**，由调用方用 ui_gray_begin()
   * 显式开启；否则降级为纯白，保证内容可见（边界靠 ui_round_stroke 表达）。 */
  if (!ui_gray_enabled())
  {
    ui_round_fill(r, x, y, w, h, radius, 255);
    return;
  }
  r->needs_gray(level);
  ui_round_fill(r, x, y, w, h, radius, level);
}

// 承托框：浅灰底 + 无描边。用于书架面板 / 首页分区这类「大面积承托」。
// 圆角取 R_LG（32）：主容器一级，与原型书架面板 / 阅读菜单同一档。
void ui_frame(Renderer *r, int x, int y, int w, int h)
{
  ui_layer_fill(r, x, y, w, h, UiTheme::R_LG, UiTheme::G_FRAME);
}

// 卡片：纸白底 + 2px 描边。灰底上放白卡，是「嵌进去」的层级。
// 描边从 1px 加粗到 2px：1px 在 200PPI 墨水屏上会被量化掉一半，边界读不出来。
void ui_card(Renderer *r, int x, int y, int w, int h)
{
  ui_layer_fill(r, x, y, w, h, UiTheme::RADIUS, UiTheme::G_PAPER);
  /* 描边取 G11 发丝（原型 ink4），不是纯黑：纯黑 2px 会把白卡框成「一个盒子」，
   * 压在浅灰承托框上显得又硬又旧。 */
  r->needs_gray(UiTheme::G_HAIR);
  ui_round_stroke(r, x, y, w, h, UiTheme::RADIUS, 2, UiTheme::G_HAIR);
}

// 选中态：只允许在「整屏刷新」区域用实心深灰。
// 底栏 / 状态栏紧贴屏幕边缘，必须继续用描边（见 ui_draw_bottom_nav 注释）。
void ui_selected_fill(Renderer *r, int x, int y, int w, int h, int radius)
{
  if (!ui_gray_enabled())
  {
    /* 灰阶未开启：用描边表达选中，与底栏同一套做法 */
    ui_round_stroke(r, x, y, w, h, radius, 3);
    return;
  }
  ui_layer_fill(r, x, y, w, h, radius, UiTheme::G_ACCENT);
}

// ---------------------------------------------------------------------------
// 灰阶开关：页面在 draw 开头显式声明「本页要用灰阶」，由 UiApp 每帧重置。
// 只有开启后 ui_layer_fill 才会真正铺灰并触发 GC16 全刷。
// 高频局刷区域（底栏 / 状态栏）永远不开，避免整屏黑闪。
// ---------------------------------------------------------------------------
static bool s_gray_enabled = false;
static bool s_gray_announced = false;

void ui_gray_begin(void)
{
  s_gray_enabled = true;
  /* 每次开机打印一次，用于从串口确认「跑的是新固件」——比看屏幕可靠得多。
   * 若日志里没有这行，说明设备加载的仍是旧镜像。 */
  if (!s_gray_announced)
  {
    s_gray_announced = true;
    rt_kprintf("[INK601] ui apply v4: home3-band nav=barband radius=20/32\n");
  }
}
void ui_gray_end(void)   { s_gray_enabled = false; }
bool ui_gray_enabled(void) { return s_gray_enabled; }

// ---------------------------------------------------------------------------
// msh fbdump：把界面帧缓冲按十六进制导出（电脑端 project/shot.py 还原成图片）
// ---------------------------------------------------------------------------
static int uishot(int argc, char **argv)
{
  (void)argc; (void)argv;
  ui_freeze = 1;
  rt_thread_mdelay(80);   /* 等主线程把正在画的一帧画完 */
  Renderer *r = UiServices::renderer();
  uint8_t *fb = r ? r->raw_framebuffer() : nullptr;
  if (!fb) ui_freeze = 0;
  if (!fb)
  {
    rt_kprintf("fbdump: no framebuffer\n");
    return 0;
  }
  const int total = EPD_HEIGHT * EPD_WIDTH / 2;
  char line[80];
  rt_kprintf("FBDUMP %d\n", total);
  for (int i = 0; i < total; i += 32)
  {
    int n = rt_snprintf(line, sizeof(line), "FB%06X:", i);
    const int end = (i + 32 < total) ? i + 32 : total;
    for (int j = i; j < end; j++) n += rt_snprintf(line + n, sizeof(line) - n, "%02X", fb[j]);
    rt_kprintf("%s\n", line);
    rt_thread_mdelay(1);   /* 串口 1Mbps 每行约 0.7ms：避免发送快于链路而丢字符 */
  }
  rt_kprintf("FBDUMP END\n");
  ui_freeze = 0;
  return 0;
}
MSH_CMD_EXPORT(uishot, dump UI framebuffer as hex);
