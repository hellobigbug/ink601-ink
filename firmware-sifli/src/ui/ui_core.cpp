#include "ui_core.h"

#include <rtdevice.h>
#include <time.h>
#include <string.h>
#include <math.h>

#include "boards/battery/Battery.h"
#include "boards/controls/Actions.h"

UiControls g_ui_controls;

rt_mq_t ui_touch_queue = RT_NULL;
volatile int ui_new_input_enabled = 0;
volatile int ui_request_sleep = 0;
volatile int ui_request_redraw = 0;
volatile int ui_request_shutdown = 0;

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

void ui_hairline(Renderer *r, int x, int y, int w)
{
  r->fill_rect(x, y, w, 2, 0);   /* 发丝分隔线 2px（层次最低档） */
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
  if (thickness < 2) thickness = 2;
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
  /* 按列扫描：外轮廓垂直跨度填黑、内轮廓填白，环厚径向均匀（旧嵌套填充法
   * 角部环厚 1-3px 抖动 → "歪歪扭扭"）。w=1 的 fill_rect 在帧缓冲是单行
   * 连续 memset，不触发 PSRAM 跨步写。 */
  for (int c = 0; c < w; c++)
  {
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

// ---------------------------------------------------------------------------
// 四级圆角梯 + 共用控件
//
// 为什么要有这一层：之前的圆角散落在 4/8/12/16/20/22/24 六种取值上，
// 同一屏里出现「一个方一个圆」，读起来像两套设计拼在一起。
// 现在所有转角都由 ui_ladder_radius() 吸附到 R_LG / R_MD / R_XS 三档之一。
// ---------------------------------------------------------------------------
int ui_ladder_radius(int radius)
{
  if (radius <= 0) return 0;
  /* 就近吸附，等距时取小的一档：宁可方一点，也不要「似圆非圆」。 */
  int d_lg = radius > UiTheme::R_LG ? radius - UiTheme::R_LG : UiTheme::R_LG - radius;
  int d_md = radius > UiTheme::R_MD ? radius - UiTheme::R_MD : UiTheme::R_MD - radius;
  int d_xs = radius > UiTheme::R_XS ? radius - UiTheme::R_XS : UiTheme::R_XS - radius;
  if (d_lg <= d_md && d_lg <= d_xs) return UiTheme::R_LG;
  if (d_md <= d_xs) return UiTheme::R_MD;
  return UiTheme::R_XS;
}

void ui_round_fill_ladder(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color)
{
  ui_round_fill(r, x, y, w, h, ui_ladder_radius(radius), color);
}

void ui_round_stroke_ladder(Renderer *r, int x, int y, int w, int h, int radius,
                            int thickness, uint8_t color)
{
  ui_round_stroke(r, x, y, w, h, ui_ladder_radius(radius), thickness, color);
}

// 圆形返回键：全站题头只用这一个，避免「<」「‹」「圆形+折角」三种写法并存。
void ui_back_key(Renderer *r, int x, int y, int size)
{
  int rad = size / 2;
  int cx = x + rad, cy = y + rad;
  r->fill_circle(cx, cy, rad, 255);
  ui_round_stroke(r, x, y, size, size, rad, 2);

  /* 左向 chevron：两笔 3px 斜线，笔长随 size 缩放 */
  int arm = size / 5;
  int step = size / 18;
  if (step < 1) step = 1;
  for (int i = 0; i < arm; i++)
  {
    r->fill_rect(cx - arm / 2 + i, cy - arm + i, 3, 3, 0);
    r->fill_rect(cx - arm / 2 + i, cy + arm - i - 3, 3, 3, 0);
  }
}

void ui_drag_handle(Renderer *r, int center_x, int y)
{
  r->needs_gray(UiTheme::G_HAIR);
  ui_round_fill(r, center_x - 32, y, 64, 6, UiTheme::R_XS, UiTheme::G_HAIR);
}

void ui_segment_bar(Renderer *r, int x, int y, int w, int h,
                    const char *const *labels, int count, int selected)
{
  if (count <= 0) return;
  r->needs_gray(UiTheme::G_CARD);
  ui_round_fill(r, x, y, w, h, UiTheme::R_MD, UiTheme::G_CARD);

  int seg_w = w / count;
  for (int i = 0; i < count; i++)
  {
    int sx = x + seg_w * i;
    int sw = (i == count - 1) ? (x + w - sx) : seg_w;
    bool sel = (i == selected);
    if (sel)
    {
      r->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(r, sx + 4, y + 4, sw - 8, h - 8, UiTheme::R_MD, UiTheme::G_ACCENT);
    }
    int tw = r->get_text_width(labels[i], sel);
    r->set_text_fg(sel ? 15 : 0);
    ui_text(r, sx + (sw - tw) / 2, y + (h - r->get_line_height()) / 2, labels[i], sel);
    r->set_text_fg(0);
  }
}

void ui_progress(Renderer *r, int x, int y, int w, int h, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  r->needs_gray(UiTheme::G_HAIR);
  ui_round_fill(r, x, y, w, h, h / 2, UiTheme::G_HAIR);
  int fw = w * pct / 100;
  if (fw < h) fw = (pct > 0) ? h : 0;
  if (fw > 0)
  {
    r->needs_gray(UiTheme::G_ACCENT);
    ui_round_fill(r, x, y, fw, h, h / 2, UiTheme::G_ACCENT);
  }
}

// 环形进度：轨道 + 弧。逐 3° 打点，纯灰度，无 alpha。
// 环形比条形多一个「方向」维度，用于「这一本读了多少」更像一页书。
void ui_ring(Renderer *r, int cx, int cy, int rad, int thick, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  const int dot = thick / 2;
  r->needs_gray(UiTheme::G_HAIR);
  for (int d = 0; d < 360; d += 3)
  {
    float a = (float)(d - 90) * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)(cosf(a) * rad), cy + (int)(sinf(a) * rad), dot,
                   UiTheme::G_HAIR);
  }
  if (pct <= 0) return;
  int span = 360 * pct / 100;
  r->needs_gray(UiTheme::G_ACCENT);
  for (int d = 0; d < span; d += 3)
  {
    float a = (float)(d - 90) * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)(cosf(a) * rad), cy + (int)(sinf(a) * rad), dot,
                   UiTheme::G_ACCENT);
  }
}

void ui_slider(Renderer *r, int x, int cy, int w, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  const int th = 8;
  r->needs_gray(UiTheme::G_HAIR);
  ui_round_fill(r, x, cy - th / 2, w, th, th / 2, UiTheme::G_HAIR);

  int kx = x + w * pct / 100;
  if (kx > x)
  {
    int fw = kx - x;
    if (fw < th) fw = th;
    r->needs_gray(UiTheme::G_ACCENT);
    ui_round_fill(r, x, cy - th / 2, fw, th, th / 2, UiTheme::G_ACCENT);
  }
  r->needs_gray(UiTheme::G_ACCENT);
  r->fill_circle(kx, cy, 14, UiTheme::G_ACCENT);
  r->fill_circle(kx, cy, 5, 255);
}

void ui_chevron(Renderer *r, int x, int y, int size)
{
  for (int i = 0; i < size; i++)
  {
    r->fill_rect(x + i, y + i, 3, 3, 0);
    r->fill_rect(x + i, y + size * 2 - i, 3, 3, 0);
  }
}

/* 左向箭头：上一页用。与 ui_chevron 同一套线条语言（3px 点阵、8px 高），
 * 不再拿 "<" 字符当图标——字形与其它线条图标的粗细对不上。 */
void ui_chevron_left(Renderer *r, int x, int y, int size)
{
  for (int i = 0; i < size; i++)
  {
    r->fill_rect(x + i, y + size - i, 3, 3, 0);
    r->fill_rect(x + i, y + size + i, 3, 3, 0);
  }
}

// 细密黑点遮罩：3px 网格上 1px 黑点（约 11% 覆盖），压暗背景但保留可读性。
// 纯黑白网点，快速局刷可正常驱动。
void ui_dither_mask(Renderer *r, int x, int y, int w, int h)
{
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

void ui_draw_status_bar(Renderer *renderer)
{
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  renderer->fill_rect(0, 0, UiTheme::SCREEN_W, UiTheme::STATUS_H, 255);
  /* 不再画分割线：状态栏与内容之间靠 16px 空白区分即可，
   * 一条横贯全屏的黑线会把页面切成上下两截，反而显旧。 */

  // 左：时间（点阵，固定大小，不随阅读字号变化）。x 对齐内容页左边距 MARGIN。
  draw_clock(renderer, UiTheme::MARGIN, (UiTheme::STATUS_H - 14) / 2);

  // 右：蓝牙 + 电池紧凑
  draw_bluetooth(renderer);
  draw_battery(renderer);
}

void ui_get_bottom_nav_rect(int index, int &x, int &y, int &w, int &h)
{
  const int base = UiTheme::SCREEN_W / UiTheme::TAB_COUNT;
  w = base;
  if (index == UiTheme::TAB_COUNT - 1)
  {
    w = UiTheme::SCREEN_W - (UiTheme::TAB_COUNT - 1) * base;   /* 末格吃掉余数 */
  }
  x = index * base;
  y = UiTheme::NAV_Y;
  h = UiTheme::NAV_H;   /* 仅底栏主体；底部 NAV_SAFE_BOTTOM 物理遮挡带不参与排布 */
}

void ui_draw_bottom_nav(Renderer *renderer, int selected)
{
  static const char *kLabels[UiTheme::TAB_COUNT] = {"首页", "书架", "文件", "设置"};
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  /* 先铺满页面白（含底部遮挡带），再把导航区画成一块浅灰圆角区。
   * 「浅灰=导航区，深灰=当前项」两级灰就够表达层级，不需要分割线。 */
  renderer->fill_rect(0, UiTheme::NAV_Y - 24, UiTheme::SCREEN_W,
                      UiTheme::SCREEN_H - UiTheme::NAV_Y + 24, 255);

  const int bx = UiTheme::MARGIN;
  const int by = UiTheme::NAV_Y;
  const int bw = UiTheme::SCREEN_W - UiTheme::MARGIN * 2;
  const int bh = UiTheme::NAV_H;

  /* 浅灰底必须声明灰阶，否则 4bpp 面板上会被量化成白（画了看不见）。 */
  renderer->needs_gray(UiTheme::G_CARD);
  ui_round_fill(renderer, bx, by, bw, bh, UiTheme::R_MD, UiTheme::G_CARD);

  const int lh = renderer->get_line_height();
  const int slot = bw / UiTheme::TAB_COUNT;
  const int pill_h = 60;
  const int pill_w = slot - 8;

  for (int i = 0; i < UiTheme::TAB_COUNT; i++)
  {
    int sx = bx + slot * i;
    int sw = (i == UiTheme::TAB_COUNT - 1) ? (bx + bw - sx) : slot;
    int cx = sx + sw / 2;
    const char *label = kLabels[i];

    if (i == selected)
    {
      /* 当前项：深灰实心块 + 反白文字。尺寸语言与主按钮一致（60 高 / 20 圆角）。 */
      int px = cx - pill_w / 2;
      int py = by + (bh - pill_h) / 2;
      renderer->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(renderer, px, py, pill_w, pill_h, UiTheme::R_MD, UiTheme::G_ACCENT);
      int tw = renderer->get_text_width(label, true);
      renderer->set_text_fg(15);
      ui_text(renderer, cx - tw / 2, py + (pill_h - lh) / 2, label, true);
      renderer->set_text_fg(0);
    }
    else
    {
      int tw = renderer->get_text_width(label, false);
      renderer->set_text_fg(UiTheme::G_ACCENT);
      ui_text(renderer, cx - tw / 2, by + (bh - lh) / 2, label, false);
      renderer->set_text_fg(0);
    }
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
  ui_layer_fill(r, x, y, w, h, UiTheme::R_MD, UiTheme::G_PAPER);
  /* 描边取 G11 发丝（原型 ink4），不是纯黑：纯黑 2px 会把白卡框成「一个盒子」，
   * 压在浅灰承托框上显得又硬又旧。 */
  r->needs_gray(UiTheme::G_HAIR);
  ui_round_stroke(r, x, y, w, h, UiTheme::R_MD, 2, UiTheme::G_HAIR);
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
    rt_kprintf("[INK601] ui apply v5: tokens+batch (ladder/segment/slider/ring)\n");
  }
}
void ui_gray_end(void)   { s_gray_enabled = false; }
bool ui_gray_enabled(void) { return s_gray_enabled; }
