#include "ui_core.h"

#include <rtdevice.h>
#include <time.h>
#include <string.h>
#include <math.h>

#include "boards/battery/Battery.h"
#include "boards/controls/Actions.h"
#include "kk_ui.h"
#include "ui_board.h"
#include "ui_settings.h"
#include "epub_mem.h"
#include "epd_driver.h"
#include "mem_section.h"

UiControls g_ui_controls;

rt_mq_t ui_touch_queue = RT_NULL;
volatile int ui_new_input_enabled = 0;
volatile int ui_touch_sleeping = 0;   /* 1 = 睡眠态：触摸上报全部丢弃，不唤醒主循环 */
volatile int ui_request_sleep = 0;
volatile int ui_request_redraw = 0;
volatile int ui_request_white_first = 0;
volatile int ui_skip_flush_once = 0;
volatile int ui_request_shutdown = 0;
volatile int ui_freeze = 0;   /* 1 = 暂停重绘（导出帧缓冲期间保证画面完整） */
volatile int g_gray_level_floor = 0;   /* 默认 0：标定表已按官方 8 档重算，不需要再截断暗端 */
volatile rt_tick_t ui_freeze_deadline = 0;

/* 灰阶诊断图最长冻 15 分钟：拍完照忘了 uifreeze 0 也只是多等一会儿，
 * 不会把设备变成一块不响应任何操作的砖。 */
#define UI_FREEZE_AUTO_RELEASE_MS  (15 * 60 * 1000)

void ui_freeze_release(void)
{
  ui_freeze_deadline = 0;
  ui_freeze = 0;
}

static void ui_freeze_hold(void)
{
  ui_freeze_deadline = rt_tick_get() + rt_tick_from_millisecond(UI_FREEZE_AUTO_RELEASE_MS);
  ui_freeze = 1;
}
volatile int ui_usb_mode_request = 0;
volatile int ui_storage_pause_req = 0;

/* ---- 后台 worker 唤醒注册表（见 ui_core.h） ---- */
namespace
{
const int kMaxWorkerWakes = 8;
rt_sem_t s_worker_wakes[kMaxWorkerWakes];
int s_worker_wake_count = 0;
}  // namespace

extern "C" void ui_worker_wake_register(rt_sem_t sem)
{
  if (!sem) return;
  rt_enter_critical();
  for (int i = 0; i < s_worker_wake_count; i++)
    if (s_worker_wakes[i] == sem) { rt_exit_critical(); return; }
  if (s_worker_wake_count < kMaxWorkerWakes)
    s_worker_wakes[s_worker_wake_count++] = sem;
  rt_exit_critical();
}

extern "C" void ui_worker_wake_all(void)
{
  /* 先在临界区里抄一份指针表，release 可能触发调度，不能持锁做。 */
  rt_sem_t sems[kMaxWorkerWakes];
  rt_enter_critical();
  const int n = s_worker_wake_count;
  for (int i = 0; i < n; i++) sems[i] = s_worker_wakes[i];
  rt_exit_critical();
  for (int i = 0; i < n; i++) rt_sem_release(sems[i]);
}

extern "C" void ui_storage_pause_set(int on)
{
  ui_storage_pause_req = on ? 1 : 0;
  ui_worker_wake_all();
}
volatile int ui_ghost_test_cycles = 0;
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
    if (m_count >= MAX_CONTROLS)
    {
      static bool s_warned = false;
      if (!s_warned)
      {
        s_warned = true;
        rt_kprintf("[ui] controls table full (%d): id=%d dropped\n", (int)MAX_CONTROLS, id);
      }
    }
    return false;
  }
  Item &it = m_items[m_count++];
  it.x = x;
  it.y = y;
  it.w = w;
  it.h = h;
  it.id = id;
  it.gestures = gestures;
  it.rx = it.ry = it.rw = it.rh = 0;
  return true;
}

bool UiControls::add_region(int x, int y, int w, int h, int id, unsigned gestures,
                            int rx, int ry, int rw, int rh)
{
  if (!add(x, y, w, h, id, gestures)) return false;
  Item &it = m_items[m_count - 1];
  it.rx = rx;
  it.ry = ry;
  it.rw = rw;
  it.rh = rh;
  return true;
}

int UiControls::hit_region(int x, int y, unsigned gesture_bits,
                           int *rx, int *ry, int *rw, int *rh) const
{
  if (rx) *rx = 0;
  if (ry) *ry = 0;
  if (rw) *rw = 0;
  if (rh) *rh = 0;
  for (int i = m_count - 1; i >= 0; i--)
  {
    const Item &it = m_items[i];
    if ((it.gestures & gesture_bits) == 0) continue;
    if (x >= it.x && x < it.x + it.w && y >= it.y && y < it.y + it.h)
    {
      if (rx) *rx = it.rx;
      if (ry) *ry = it.ry;
      if (rw) *rw = it.rw;
      if (rh) *rh = it.rh;
      return it.id;
    }
  }
  return -1;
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
  r->fill_rect(x, y, w, Kk::RULE_MAIN, color);   /* 主分隔：4px 方角纯黑 */
}

void ui_hairline(Renderer *r, int x, int y, int w)
{
  if (!r || w <= 0) return;
  r->fill_rect(x, y, w, Kk::RULE_ROW, 0);        /* 行分隔：2px 纯黑 */
}

/* ---- 圆角边缘的灰阶过渡 ----
 * 墨水屏上纯黑白的圆角是逐格阶梯：拐角处的黑白像素互相“拉扯”，阶梯看起来像溢出的毛边。
 * 这里在画完圆角矩形后，按每个像素被圆角覆盖的比例（4×4 采样，0..16）把边缘像素
 * 调成黑白的中间灰，让弧线在屏上读起来是连续的。快速黑白局刷下不用（灰阶会被压成黑白）。 */
namespace
{
inline bool ui_px_get(const uint8_t *fb, int x, int y, int &v)
{
  if (x < 0 || x >= EPD_HEIGHT || y < 0 || y >= EPD_WIDTH) return false;
  const uint8_t b = fb[(size_t)(EPD_HEIGHT - 1 - x) * (EPD_WIDTH / 2) + (y >> 1)];
  v = (y & 1) ? (b >> 4) : (b & 15);
  return true;
}
inline void ui_px_set(uint8_t *fb, int x, int y, int v)
{
  if (x < 0 || x >= EPD_HEIGHT || y < 0 || y >= EPD_WIDTH) return;
  uint8_t *p = fb + (size_t)(EPD_HEIGHT - 1 - x) * (EPD_WIDTH / 2) + (y >> 1);
  if (y & 1) *p = (uint8_t)((*p & 0x0F) | (v << 4));
  else *p = (uint8_t)((*p & 0xF0) | v);
}
/* 像素 (X,Y) 落在圆角矩形 (x,y,w,h,radius) 里的比例 */
int ui_rr_cov(int X, int Y, int x, int y, int w, int h, int r, int sx, int sy)
{
  const int cx = sx < 0 ? x + r : x + w - r;
  const int cy = sy < 0 ? y + r : y + h - r;
  int n = 0;
  for (int j = 0; j < 4; j++)
    for (int i = 0; i < 4; i++)
    {
      const int dx = 8 * X + 2 * i - 3 - 8 * cx;
      const int dy = 8 * Y + 2 * j - 3 - 8 * cy;
      if (dx * dx + dy * dy <= 64 * r * r) n++;
    }
  return n;
}
/* 沿对角线走出图形，取第一个不是 c 的像素颜色作为“外面”的颜色 */
int ui_px_walk(const uint8_t *fb, int X, int Y, int sx, int sy, int steps, int c, int def)
{
  for (int k = 1; k <= steps; k++)
  {
    int o;
    if (ui_px_get(fb, X + sx * k, Y + sy * k, o) && o != c) return o;
  }
  return def;
}
}

/* 把 (x,y,w,h,radius) 圆角范围之外的画面改成 bg，边缘像素按覆盖比例与 bg 过渡。
 * 用于贴着卡片一边画的图片（首页在读卡片的封面）：图片本身是方的，裁完就和卡片圆角连成一体。 */
void ui_round_clip(Renderer *r, int x, int y, int w, int h, int radius, uint8_t bg)
{
  if (!r || w <= 0 || h <= 0 || radius <= 0) return;
  uint8_t *fb = r->raw_framebuffer();
  if (!fb) return;
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (radius <= 0) return;
  const int ox = r->get_margin_left(), oy = r->get_margin_top();
  const int b = bg >> 4;
  /* 与 ui_round_fill 同一套圆方程：圆弧左侧（上角）/ 右侧（下角对应）之外的部分改成 bg */
  for (int i = 0; i < radius; i++)
  {
    const float dy = (float)(radius - i) - 0.5f;
    const float hw = sqrtf((float)radius * radius - dy * dy);
    int inset = (int)((float)radius - hw + 0.5f);
    if (inset < 0) inset = 0;
    if (inset > radius) inset = radius;
    for (int k = 0; k < inset; k++)
    {
      const int lx = x + k + ox, rx = x + w - 1 - k + ox;
      const int ty = y + i + oy, by = y + h - 1 - i + oy;
      ui_px_set(fb, lx, ty, b);
      ui_px_set(fb, rx, ty, b);
      ui_px_set(fb, lx, by, b);
      ui_px_set(fb, rx, by, b);
    }
  }
}

/* outer = 圆角矩形的轮廓颜色；inner 非 0 时表示中间挖掉一块（描边 / 环） */
void ui_round_smooth(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color,
                     const int *inner)
{
  /* 这块墨水屏上，圆角边缘的灰色过渡像素会显成一圈浅灰光晕，圆弧最上一行还会拖出小横线，
   * 所以默认不做过渡，圆角保持纯黑白。 */
  static const bool kRoundGrayEdge = false;
  if (!kRoundGrayEdge) return;
  if (!r || w <= 0 || h <= 0 || radius <= 0 || Kk::is_bw()) return;
  uint8_t *fb = r->raw_framebuffer();
  if (!fb) return;
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (radius <= 0) return;
  const int ox = r->get_margin_left(), oy = r->get_margin_top();
  const int c = color >> 4;
  for (int corner = 0; corner < 4; corner++)
  {
    const int sx = (corner & 1) ? 1 : -1;
    const int sy = (corner & 2) ? 1 : -1;
    for (int j = 0; j < radius; j++)
      for (int i = 0; i < radius; i++)
      {
        const int px = (sx < 0 ? x + i : x + w - 1 - i) + ox;
        const int py = (sy < 0 ? y + j : y + h - 1 - j) + oy;
        int v;
        if (!ui_px_get(fb, px, py, v)) continue;
        const int cov = ui_rr_cov(px - ox, py - oy, x, y, w, h, radius, sx, sy);
        if (cov >= 16)
        {
          if (v != c) ui_px_set(fb, px, py, c);
          continue;
        }
        int outside = v;
        if (v == c) outside = ui_px_walk(fb, px, py, sx, sy, radius + 2, c, v);
        if (cov <= 0)
        {
          if (v == c) ui_px_set(fb, px, py, outside);
          continue;
        }
        ui_px_set(fb, px, py, (c * cov + outside * (16 - cov)) / 16);
      }
    /* 内侧边缘（描边环的内缘）同样做过渡 */
    if (!inner) continue;
    const int hx = inner[0], hy = inner[1], hw = inner[2], hh = inner[3], hr = inner[4];
    for (int j = 0; j < hr; j++)
      for (int i = 0; i < hr; i++)
      {
        const int px = (sx < 0 ? hx + i : hx + hw - 1 - i) + ox;
        const int py = (sy < 0 ? hy + j : hy + hh - 1 - j) + oy;
        int v;
        if (!ui_px_get(fb, px, py, v) || v != c) continue;
        const int cov = ui_rr_cov(px - ox, py - oy, hx, hy, hw, hh, hr, sx, sy);
        if (cov <= 0 || cov >= 16) continue;
        ui_px_set(fb, px, py, (v * (16 - cov) + ui_px_walk(fb, px, py, -sx, -sy, hr + 2, c, v) * cov) / 16);
      }
  }
}

static int ui_isqrt(int v);
static void ui_round_span(int span_len, int scan_len, int radius, int i, int *lo, int *hi);

void ui_round_fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color)
{
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (w <= 0 || h <= 0) return;
  if (radius <= 0)
  {
    r->fill_rect(x, y, w, h, color);
    return;
  }
  /* 中间整段一行填满；上下各 radius 行用与描边同一套 ui_round_span 圆方程算左右
   * 边界。填充外缘与描边外缘逐像素重合，圆角处不再露出白色细边。 */
  r->fill_rect(x, y + radius, w, h - radius * 2, color);
  for (int i = 0; i < radius; i++)
  {
    int lo, hi;
    ui_round_span(w, h, radius, i, &lo, &hi);
    if (lo > hi) continue;
    r->fill_rect(x + lo, y + i, hi - lo + 1, 1, color);
    r->fill_rect(x + lo, y + h - 1 - i, hi - lo + 1, 1, color);
  }
  ui_round_smooth(r, x, y, w, h, radius, color, nullptr);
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
  /* 内孔必须按内圆角 r2 填白。旧实现用方形 fill_rect 铺满内框，会把外弧以外、
   * 内框方角以内的像素也涂白，圆角处露出一圈白色方角（弹出框/工具栏/按钮皆然）。 */
  ui_round_fill(r, x + thickness, y + thickness, w2, h2, r2, 255);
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
  const int hole[5] = {x + thickness, y + thickness, w2, h2, r2};
  ui_round_smooth(r, x, y, w, h, radius, color, hole);
}

void ui_round_stroke_ring(Renderer *r, int x, int y, int w, int h, int radius, int thickness,
                          uint8_t color)
{
  if (!r) return;
  if (thickness < 1) thickness = 1;
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (w <= 0 || h <= 0) return;
  if (thickness * 2 >= w || thickness * 2 >= h)
  {
    ui_round_fill(r, x, y, w, h, radius, color);
    return;
  }
  if (radius <= 0)
  {
    r->fill_rect(x, y, w, thickness, color);
    r->fill_rect(x, y + h - thickness, w, thickness, color);
    r->fill_rect(x, y + thickness, thickness, h - 2 * thickness, color);
    r->fill_rect(x + w - thickness, y + thickness, thickness, h - 2 * thickness, color);
    return;
  }
  int r2 = radius - thickness;
  if (r2 < 0) r2 = 0;
  int w2 = w - 2 * thickness, h2 = h - 2 * thickness;
  /* 直边 */
  r->fill_rect(x + radius, y, w - 2 * radius, thickness, color);
  r->fill_rect(x + radius, y + h - thickness, w - 2 * radius, thickness, color);
  r->fill_rect(x, y + radius, thickness, h - 2 * radius, color);
  r->fill_rect(x + w - thickness, y + radius, thickness, h - 2 * radius, color);
  /* 四角：只填环带（外轮廓列跨度减去内轮廓列跨度），不擦除内部已有内容 */
  for (int c = 0; c < w; c++)
  {
    if (c >= radius && c < w - radius) continue;
    int t, b;
    ui_round_span(h, w, radius, c, &t, &b);
    if (t > b) continue;
    int j = c - thickness;
    if (j < 0 || j >= w2)
    {
      r->fill_rect(x + c, y + t, 1, b - t + 1, color);
      continue;
    }
    int t2, b2;
    ui_round_span(h2, w2, r2, j, &t2, &b2);
    if (t2 > b2)
    {
      r->fill_rect(x + c, y + t, 1, b - t + 1, color);
      continue;
    }
    const int it = y + thickness + t2;
    const int ib = y + thickness + b2;
    if (y + t <= it - 1) r->fill_rect(x + c, y + t, 1, it - (y + t), color);
    if (ib + 1 <= y + b) r->fill_rect(x + c, ib + 1, 1, y + b - ib, color);
  }
  const int hole[5] = {x + thickness, y + thickness, w2, h2, r2};
  ui_round_smooth(r, x, y, w, h, radius, color, hole);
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
    time_t local = ts + (time_t)ui_settings().tz_min * 60; // 按设置时区换算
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
  /* 瘦身版电池：32×14，圆角 3，2px 描边（原 36×18 偏厚） */
  const int w = 32;
  const int h = 14;
  const int nub_w = 3;
  /* 电池右缘（含正极凸起 x+w+2+nub_w）对齐内容右边界 SCREEN_W - MARGIN */
  const int x = UiTheme::SCREEN_W - UiTheme::MARGIN - w - nub_w - 2;
  const int y = (UiTheme::STATUS_H - h) / 2;
  const int pct = b ? b->get_percentage() : -1;

  // 百分比数字（点阵，与时钟同款），在图标左侧
  if (pct >= 0)
  {
    int p = pct > 100 ? 100 : pct;
    int dx = x - 20;   /* 与电池图标留 20px 间隙 */
    if (p >= 100) { draw_big_digit(r, dx - 24, y + 1, 1); draw_big_digit(r, dx - 12, y + 1, 0); draw_big_digit(r, dx, y + 1, 0); }
    else if (p >= 10) { draw_big_digit(r, dx - 12, y + 1, p / 10); draw_big_digit(r, dx, y + 1, p % 10); }
    else { draw_big_digit(r, dx, y + 1, p); }
  }

  // 外壳：2px 圆角描边；电量从左向右填充；正极居中
  ui_round_stroke(r, x, y, w, h, 3, 2);
  if (pct > 0)
  {
    int p = pct > 100 ? 100 : pct;
    int fill_w = (w - 6) * p / 100;
    if (fill_w > 0) r->fill_rect(x + 3, y + 3, fill_w, h - 6, 0);
  }
  r->fill_rect(x + w + 2, y + (h - 6) / 2, nub_w, 6, 0);

  if (b && b->is_charging())
  {
    int cx = x + w / 2;
    int cy = y + h / 2;
    r->fill_triangle(cx + 2, cy - 5, cx - 1, cy + 2, cx + 5, cy + 2, 255);
    r->fill_triangle(cx + 2, cy - 5, cx + 5, cy + 2, cx + 7, cy - 1, 255);
    r->fill_triangle(cx - 2, cy + 5, cx + 1, cy - 2, cx - 5, cy - 2, 255);
    r->fill_triangle(cx - 2, cy + 5, cx - 5, cy - 2, cx - 7, cy + 1, 255);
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

static void chrome_time(int *hh, int *mm);

/* 快捷面板的大时钟与日期：与状态栏同一个 RTC 来源（东八区）。 */
void ui_get_clock(int *hh, int *mm) { chrome_time(hh, mm); }
void ui_get_date(int *mon, int *day, int *wday)
{
  *mon = 0; *day = 0; *wday = 0;
  rt_device_t rtc = rt_device_find("rtc");
  if (!rtc) return;
  rt_uint32_t raw = 0;
  if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) != RT_EOK) return;
  /* 用设置里的时区偏移，不再写死东八区 */
  time_t local = (time_t)raw + (time_t)ui_settings().tz_min * 60;
  struct tm *tm = gmtime(&local);
  if (!tm) return;
  *mon = tm->tm_mon + 1; *day = tm->tm_mday; *wday = tm->tm_wday;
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
  time_t local = (time_t)raw + (time_t)ui_settings().tz_min * 60;   /* 时区跟着设置走 */
  *hh = (int)((local / 3600) % 24);
  *mm = (int)((local / 60) % 60);
}

/* iOS 式状态栏：左侧时间，右侧电池（可选百分比、蓝牙状态） */
/* 闪电：两段三角形拼成，充电时画在电量数字左边 */
static void draw_bolt(Renderer *r, int cx, int cy, int h, uint8_t color)
{
  const int w = h / 2;
  r->fill_triangle(cx + w / 3, cy - h / 2, cx - w / 2, cy + h / 8, cx + w / 2, cy + h / 8, color);
  r->fill_triangle(cx - w / 3, cy + h / 2, cx + w / 2, cy - h / 8, cx - w / 2, cy - h / 8, color);
}

void ui_draw_status_bar(Renderer *renderer)
{
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  /* 状态栏不铺白：页面底色一直延伸到屏幕最上面 */
  int hh = -1, mm = 0;
  chrome_time(&hh, &mm);
  char clock[12];
  if (hh >= 0) rt_snprintf(clock, sizeof(clock), "%d:%02d", hh, mm);
  else rt_snprintf(clock, sizeof(clock), "--:--");
  /* 状态栏各元素共用同一光学中心 cy，时钟/电量/百分比/蓝牙对齐（原电池/蓝牙取
   * STATUS_H/2=22，比时钟低 3px，这里统一到时钟的 25）。 */
  const int cy = 25;
  Kk::text_mid(renderer, Kk::MARGIN, cy, clock, Kk::T_STATUS, true, UiTheme::BLACK);

  Battery *b = UiServices::battery();
  const int pct = b ? b->get_percentage() : -1;
  const bool chg = b && b->is_charging();
  const int right = UiTheme::SCREEN_W - UiTheme::MARGIN;
  /* 电池：粗线圆角外壳 + 外壳里面的数字（不写百分号）。
   * 外壳按三位数字定死宽度，数值变化时轮廓不会跟着抖；
   * 充电时外壳里多一个闪电（外壳相应加宽）；低于 20% 外壳填黑、数字反白。 */
  char pb[8];
  const int p = pct > 100 ? 100 : pct;
  if (pct >= 0) rt_snprintf(pb, sizeof(pb), "%d", p);
  else rt_snprintf(pb, sizeof(pb), "--");
  /* 数字用真实 19 号：界面文字有 22 号下限，走 text_raw_* 才真的按这个字号画。
   * 数字墨迹只有 0.7 字号高，外壳留 3 像素上下、7 像素左右就够，整体偏瘦。 */
  const int tw = Kk::text_raw_width(renderer, pb, 19, true);
  const int tw_max = Kk::text_raw_width(renderer, "100", 19, true);
  const int bolt_w = chg ? 13 : 0;
  const int h = 26, sw = 3, rad = 6;
  const int w = tw_max + 14 + bolt_w;
  const int x = right - w - 6;   /* 右边留给正极凸起 */
  const int y = cy - h / 2;
  const bool low = (pct >= 0 && p < 20);
  ui_round_stroke(renderer, x, y, w, h, rad, sw);
  if (low) ui_round_fill(renderer, x + sw, y + sw, w - 2 * sw, h - 2 * sw, rad - sw, UiTheme::BLACK);
  Kk::fill(renderer, x + w + 1, cy - 4, 4, 9, 2, UiTheme::BLACK);   /* 正极 */
  int tx = x + (w - (bolt_w + tw)) / 2;
  if (chg)
  {
    draw_bolt(renderer, tx + 6, cy, 16, low ? Kk::PAPER : UiTheme::BLACK);
    tx += bolt_w;
  }
  if (low) Kk::text_raw_mid_c(renderer, tx + tw / 2, cy, pb, 19, true, Kk::PAPER);
  else Kk::text_raw_mid_c(renderer, tx + tw / 2, cy, pb, 19, true, UiTheme::BLACK);
  int cursor = x - 14;
  if (bluetooth_ui_enabled)
  {
    Kk::icon(renderer, Kk::IC_BT, cursor - 12, cy, 18, UiTheme::BLACK);
    if (g_bluetooth_connected)
      renderer->fill_circle(cursor - 3, cy + 8, 3, UiTheme::BLACK);
  }
}

/* 全局底栏：左侧三项文字导航（书架 / 文件 / 设置，选中加粗 + 下划线），
 * 右侧上下翻页箭头（右缘 718）。 */
static const int NAV_X = 40, NAV_Y = 948, NAV_W = 452, NAV_H = 64, NAV_SEG = 150;
static const int PAGER_CX = 620, PAGER_W = 196, PAGER_H = 60;   /* 右缘 718 = 内容右边界 */

static void ui_bottom_nav_cell(int index, int &x, int &w, int &cx)
{
  const int i = index < 0 ? 0 : (index >= UiTheme::TAB_COUNT ? UiTheme::TAB_COUNT - 1 : index);
  const int x0 = NAV_X + i * NAV_SEG;
  const int x1 = (i == UiTheme::TAB_COUNT - 1) ? (NAV_X + NAV_W) : (x0 + NAV_SEG);
  x = x0;
  w = x1 - x0;
  cx = (x0 + x1) / 2;
}

void ui_get_bottom_nav_rect(int index, int &x, int &y, int &w, int &h)
{
  int cx = 0;
  ui_bottom_nav_cell(index, x, w, cx);
  y = NAV_Y - 10;
  h = NAV_H + 20;
}

void ui_get_pager_rect(int half, int &x, int &y, int &w, int &h)
{
  w = PAGER_W / 2;
  h = PAGER_H + 20;
  x = PAGER_CX - PAGER_W / 2 + (half == 0 ? 0 : w);
  y = NAV_Y + NAV_H / 2 - h / 2;
}

void ui_draw_bottom_nav(Renderer *renderer, int selected, bool up, bool down)
{
  static const char *kLabels[UiTheme::TAB_COUNT] = {"书架", "文件", "设置"};
  Renderer *renderer_ = renderer;
  renderer_->set_margin_top(0);
  renderer_->set_margin_left(0);
  renderer_->set_margin_right(0);
  renderer_->set_margin_bottom(0);

  /* v4 底栏：一行文字导航 + 页码箭头。顶部 2px 分隔线贯通内容宽，
   * 选中 = 加粗 + 5px 下划线；不用胶囊、不用黑块。 */
  const int cy = NAV_Y + NAV_H / 2;
  Kk::rule_row(renderer_, Kk::MARGIN, NAV_Y - 12, Kk::CONTENT_W);
  for (int i = 0; i < UiTheme::TAB_COUNT; i++)
  {
    int cell_x = 0, cell_w = 0, cx = 0;
    ui_bottom_nav_cell(i, cell_x, cell_w, cx);
    const bool sel = (i == selected);
    Kk::text_mid_c(renderer_, cx, cy - 4, kLabels[i], Kk::T_TITLE2, sel, Kk::INK);
    if (sel)
    {
      const int tw = Kk::text_width(renderer_, kLabels[i], Kk::T_TITLE2, true);
      renderer_->fill_rect(cx - tw / 2, NAV_Y + NAV_H - 8, tw, Kk::SEL_UNDER, Kk::INK);
    }
  }
  /* 翻页：只留 ∧ ∨ 两个箭头，可用侧粗、禁用侧细 */
  const int ux = PAGER_CX - PAGER_W / 4, dx = PAGER_CX + PAGER_W / 4;
  Kk::icon(renderer_, Kk::IC_CHEVRON_U, ux, cy, up ? 32 : 24, Kk::INK);
  Kk::icon(renderer_, Kk::IC_CHEVRON_D, dx, cy, down ? 32 : 24, Kk::INK);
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

void ui_draw_chrome(Renderer *renderer, int selected, bool up, bool down)
{
  /* 电池图标的底边会略微超出状态栏高度，缓存区多留几行，否则底边会随机消失 */
  /* 底栏胶囊下缘 y=1012（948+64），描边会压到 1013 附近；缓存必须包到 H，否则底部描边被截掉。 */
  const int status_h = Kk::STATUS_H + 4;
  const int cache_bottom = Kk::H;
  if (!s_chrome_status)
  {
    s_chrome_status = (uint8_t *)epub_mem_malloc(EPD_HEIGHT * (status_h / 2));
    s_chrome_tabs = (uint8_t *)epub_mem_malloc(EPD_HEIGHT * ((cache_bottom - CHROME_TAB_Y0) / 2 + 1));
  }
  int hh = -1, mm = 0;
  chrome_time(&hh, &mm);
  Battery *b = UiServices::battery();
  const int pct = b ? b->get_percentage() : -1;
  uint8_t *fb = renderer->raw_framebuffer();
  uint32_t key = ((uint32_t)(selected + 1) << 27) ^ ((uint32_t)(hh + 1) << 22) ^ ((uint32_t)mm << 16) ^
                 ((uint32_t)(pct + 1) << 8) ^ ((b && b->is_charging()) ? 0x80u : 0u) ^
                 ((bluetooth_ui_enabled ? 1u : 0u) << 6) ^ ((g_bluetooth_connected ? 1u : 0u) << 5) ^
                 ((ui_settings().batt_pct ? 1u : 0u) << 4) ^ (Kk::is_bw() ? 1u : 0u) ^
                 (Kk::themeBw() ? (1u << 3) : 0u) ^ ((up ? 1u : 0u) << 12) ^ ((down ? 1u : 0u) << 13);
  if (fb && s_chrome_status && s_chrome_tabs && key == s_chrome_key)
  {
    fb_region_load(fb, s_chrome_status, 0, status_h);
    fb_region_load(fb, s_chrome_tabs, CHROME_TAB_Y0, cache_bottom);
    return;
  }
  ui_draw_status_bar(renderer);
  ui_draw_bottom_nav(renderer, selected, up, down);
  if (fb && s_chrome_status && s_chrome_tabs)
  {
    fb_region_save(s_chrome_status, fb, 0, status_h);
    fb_region_save(s_chrome_tabs, fb, CHROME_TAB_Y0, cache_bottom);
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

/* 长按注入：按下后先唤醒主循环把按下吃进去（否则起止时间挨在一起，识别不出长按），
 * 停够时长再发抬起。默认 1000ms，识别器的长按门槛是 800ms。 */
static int uilong(int argc, char **argv)
{
  if (argc < 3)
  {
    rt_kprintf("usage: uilong <x> <y> [ms]\n");
    return 0;
  }
  const int x = ui_atoi(argv[1]);
  const int y = ui_atoi(argv[2]);
  const int ms = argc >= 4 ? ui_atoi(argv[3]) : 1000;
  ui_send_touch(x, y, UI_TP_DOWN);
  ui_wake_main();
  rt_thread_mdelay(ms);
  ui_send_touch(x, y, UI_TP_UP);
  ui_wake_main();
  rt_kprintf("uilong %d,%d %dms\n", x, y, ms);
  return 0;
}
MSH_CMD_EXPORT(uilong, inject a long press);

// ---------------------------------------------------------------------------
// 灰阶开关：页面在 draw 开头显式声明「本页要用灰阶」，由 UiApp 每帧重置。
// 灰阶是否真正驱动由绘制时的 needs_gray 申报决定；此开关保留作页面级声明与开机标识。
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
  /* msh 诊断命令（非交互路径）：等主线程把正在画的一帧画完再导出，
   * 阻塞的是 msh 线程本身，保留。 */
  rt_thread_mdelay(80);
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

/* 诊断图两步刷新之间的等待（J③ 逐处确认结论：保留阻塞）。
 * grayramp/graydiag/graydiagd 跑在独立诊断线程、界面已冻结供拍照，
 * 不在交互路径上；两步之间必须等白场真正刷完再落测试图，否则量到的
 * 灰阶不是目标路径的。改状态机只会把诊断流程复杂化，无用户收益。
 * 超时 600×5ms=3s 兜底，扫描卡死也不会挂住诊断线程。 */
static void graytest_wait_scan(Renderer *r, bool wait_scan)
{
  for (int i = 0; i < 600 && r->flush_pending(); ++i)
  {
    r->poll_rescan();
    if (r->flush_pending()) rt_thread_mdelay(5);
  }
  if (!wait_scan) return;
  for (int i = 0; i < 600 && ui_board_epd_scan_busy(); ++i)
  {
    r->poll_rescan();
    if (ui_board_epd_scan_busy()) rt_thread_mdelay(5);
  }
}

/* 灰阶测试图：整屏从左到右 16 条，依次是第 0 级（黑）到第 15 级（白）。
 * 先把屏幕刷白，再从白色刷出测试图，用来肉眼检查屏幕能不能分辨出全部 16 级灰度。 */
static int grayramp_impl(void)
{
    Renderer *r = UiServices::renderer();
    uint8_t *fb = r ? r->raw_framebuffer() : nullptr;
    if (!fb) { rt_kprintf("grayramp: no framebuffer\n"); return 0; }
    const int W = 758, H = 1024, stride = 512;
    ui_freeze_hold();
    memset(fb, 0xFF, (size_t)W * stride);
    r->needs_gray(255);
    ui_board_epd_request_full();
    r->flush_display();
    graytest_wait_scan(r, true);
    for (int x = 0; x < W; x++)
    {
        const int level = x * 16 / W;
        uint8_t *row = fb + (size_t)(W - 1 - x) * stride;
        for (int yb = 0; yb < stride; yb++) row[yb] = (uint8_t)(level * 17);
    }
    r->needs_gray(255);
    ui_board_epd_request_full();
    r->flush_display();
    rt_kprintf("grayramp: 16 bands, black (left) to white (right)\n");
    return 0;
}

/* 灰阶诊断图（msh graydiag）：到手标定面板灰阶响应用。
 * 上半屏 16 条精确 nibble 色块（0=黑 在顶 → 15=白 在底），右侧白底黑字标 00..15，
 * 便于拍照后逐级量出实际亮度，喂给 tools/gen_gray_cal.py 生成标定 LUT。
 * 底部一条 Bayer 有序抖动的连续渐变，用来肉眼检查过渡是否柔和、有无硬色带。
 * 色块用 fill_rect(color=n*17) 直写 nibble（epd_fill_rect 不做伽马），保证级值精确。 */
static int graydiag_impl(void)
{
    Renderer *r = UiServices::renderer();
    uint8_t *fb = r ? r->raw_framebuffer() : nullptr;
    if (!fb) { rt_kprintf("graydiag: no framebuffer\n"); return 0; }
    const int W = 758, H = 1024, stride = 512;
    static const uint8_t bayer8[8][8] = {
        {0, 32, 8, 40, 2, 34, 10, 42},
        {48, 16, 56, 24, 50, 18, 58, 26},
        {12, 44, 4, 36, 14, 46, 6, 38},
        {60, 28, 52, 20, 62, 30, 54, 22},
        {3, 35, 11, 43, 1, 33, 9, 41},
        {51, 19, 59, 27, 49, 17, 57, 25},
        {15, 47, 7, 39, 13, 45, 5, 37},
        {63, 31, 55, 23, 61, 29, 53, 21}};
    ui_freeze_hold();
    r->clear_screen();
    /* 先刷白，再落诊断图，灰阶才准确（与相册看照片同一套做法） */
    r->needs_gray(255);
    ui_board_epd_request_full();
    r->flush_display();
    graytest_wait_scan(r, true);

    const int bandH = 56, swatchW = 560;
    r->set_text_fg(0);
    for (int n = 0; n < 16; n++)
    {
        r->fill_rect(0, n * bandH, swatchW, bandH, (uint8_t)(n * 17));
        char lab[8];
        rt_snprintf(lab, sizeof(lab), "%02d", n);
        r->draw_text(swatchW + 18, n * bandH + 10, lab);
    }
    /* 底部连续渐变：Bayer 有序抖动，输入亮度沿 x 线性，伽马与屏幕一致(1/0.8) */
    const int gy0 = 900;
    for (int x = 0; x < W; x++)
    {
        const double f = (double)x / (double)(W - 1);
        int corrected = (int)(255.0 * pow(f, 1.0 / 0.8) + 0.5);
        if (corrected < 0) corrected = 0;
        if (corrected > 255) corrected = 255;
        const int base = corrected >> 4, frac = corrected & 15;
        uint8_t *row = fb + (size_t)(W - 1 - x) * stride;
        for (int yb = gy0 / 2; yb < stride; yb++)
        {
            const int y0 = yb * 2, y1 = y0 + 1;
            int n0 = base + ((frac * 4 > bayer8[y0 & 7][x & 7]) ? 1 : 0);
            int n1 = base + ((frac * 4 > bayer8[y1 & 7][x & 7]) ? 1 : 0);
            if (n0 > 15) n0 = 15;
            if (n1 > 15) n1 = 15;
            row[yb] = (uint8_t)((n1 << 4) | n0);
        }
    }
    r->needs_gray(128);
    ui_board_epd_request_full();
    r->flush_display();
    /* 保持 ui_freeze=1，诊断图留在屏上供拍照（与 grayramp 一致）。拍完运行 uifreeze 0 恢复界面。 */
    rt_kprintf("graydiag: 16 labeled nibble swatches (top=0 black .. bottom=15 white) + dithered gradient\n");
    rt_kprintf("graydiag: photograph each swatch, measure brightness, feed tools/gen_gray_cal.py\n");
    rt_kprintf("graydiag: screen held (ui_freeze=1). run  uifreeze 0  to resume UI\n");
    return 0;
}

/* 差分路径的灰阶诊断图（msh graydiagd）。
 *
 * graydiag 两次都走全刷（GC16），量的是全刷路径的 16 级响应。可插图和照片走的
 * 是 GL16 差分路径，同一个级别在两条路径上落到的亮度并不一样——这就是插图发浅
 * 的根因：标定表是按全刷量的，拿去给差分路径选级就偏了。
 *
 * 这里先把屏刷成纸白，再只用一次 GL16 差分把 16 级色块推上去，量出来的才是插图
 * 实际会呈现的亮度。色块布局和 graydiag 完全一样，同一套量法、同一份脚本。 */
static int graydiagd_impl(void)
{
    Renderer *r = UiServices::renderer();
    uint8_t *fb = r ? r->raw_framebuffer() : nullptr;
    if (!fb) { rt_kprintf("graydiagd: no framebuffer\n"); return 0; }
    ui_freeze_hold();

    /* 第一步：整屏刷成纸白，让面板记住的旧状态是纯白。
     * 插图在书里出现时，上一帧基本都是白底黑字，差分的起点和这里一致。 */
    r->clear_screen();
    ui_board_epd_request_full();
    r->flush_display();
    graytest_wait_scan(r, true);

    /* 第二步：画 16 级色块，布局与 graydiag 相同（顶=0 黑，底=15 白，右侧标数字）。 */
    const int bandH = 56, swatchW = 560;
    r->set_text_fg(0);
    for (int n = 0; n < 16; n++)
    {
        r->fill_rect(0, n * bandH, swatchW, bandH, (uint8_t)(n * 17));
        char lab[8];
        rt_snprintf(lab, sizeof(lab), "%02d", n);
        r->draw_text(swatchW + 18, n * bandH + 10, lab);
    }

    /* 第三步：只走一次 GL16 差分，绝不再全刷。 */
    r->needs_gray(128);
    ui_board_epd_request_gl16();
    r->flush_display();
    graytest_wait_scan(r, false);

    rt_kprintf("graydiagd: 16 swatches driven by ONE GL16 diff from paper white\n");
    rt_kprintf("graydiagd: photograph, measure each swatch, feed tools/gen_gray_cal.py\n");
    rt_kprintf("graydiagd: screen held (ui_freeze=1). run  uifreeze 0  to resume UI\n");
    return 0;
}

/* 灰阶测试图渲染放独立 PSRAM 栈线程：msh 线程栈仅 4KB，直接画测试图（含字体渲染
 * 与 EPD 刷屏）会栈溢出硬_fault_。命令只置请求标志，由工作线程执行。 */
static volatile int s_graytest_req = 0;   /* 1=ramp 2=diag 3=diag(差分路径) */
static struct rt_semaphore s_graytest_wake;
static volatile int s_graytest_wake_ready = 0;
static rt_thread_t s_graytest_thread = RT_NULL;
static struct rt_thread s_graytest_obj;
L2_NON_RET_BSS_SECT_BEGIN(graytest_stack)
L2_NON_RET_BSS_SECT(graytest_stack, ALIGN(8) static uint8_t s_graytest_stack[16384]);
L2_NON_RET_BSS_SECT_END
static void graytest_worker(void *param)
{
    (void)param;
    for (;;)
    {
        int req = s_graytest_req;
        if (req)
        {
            s_graytest_req = 0;
            if (req == 1) grayramp_impl();
            else if (req == 2) graydiag_impl();
            else if (req == 3) graydiagd_impl();
            continue;
        }
        /* 阻塞等 msh 请求唤醒（1s 超时兜底），不再 40ms 轮询。 */
        rt_sem_take(&s_graytest_wake, rt_tick_from_millisecond(1000));
    }
}
static void graytest_request(int req)
{
    if (!s_graytest_wake_ready)
    {
        rt_sem_init(&s_graytest_wake, "graywake", 0, RT_IPC_FLAG_FIFO);
        s_graytest_wake_ready = 1;
    }
    s_graytest_req = req;
    rt_sem_release(&s_graytest_wake);
    if (!s_graytest_thread)
    {
        if (rt_thread_init(&s_graytest_obj, "grayt", graytest_worker, RT_NULL,
                           s_graytest_stack, sizeof(s_graytest_stack), 25, 20) == RT_EOK)
        {
            s_graytest_thread = &s_graytest_obj;
            rt_thread_startup(&s_graytest_obj);
        }
    }
}
static int grayramp(int argc, char **argv) { (void)argc; (void)argv; graytest_request(1); return 0; }
static int graydiag(int argc, char **argv) { (void)argc; (void)argv; graytest_request(2); return 0; }
static int graydiagd(int argc, char **argv) { (void)argc; (void)argv; graytest_request(3); return 0; }
MSH_CMD_EXPORT(grayramp, show a 16-step gray ramp test pattern);
MSH_CMD_EXPORT(graydiag, graydiag - 16 labeled gray swatches + dithered gradient for panel calibration);
MSH_CMD_EXPORT(graydiagd, graydiagd - same swatches driven by ONE GL16 diff from white (what illustrations use));

/* msh: uifreeze <0|1> — 暂停/恢复界面重绘。graydiag/grayramp 会置 1 把测试图留在屏上，
 * 拍照完成后运行 uifreeze 0 恢复正常界面，无需重启。 */
static int uifreeze_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        if (argv[1][0] == '1') ui_freeze_hold();
        else ui_freeze_release();
    }
    rt_kprintf("ui_freeze = %d (%s)\n", ui_freeze,
               ui_freeze ? "UI redraw paused" : "UI redraw resumed");
    return 0;
}
MSH_CMD_EXPORT(uifreeze_cmd, uifreeze 0|1 - pause/resume UI redraw (release graydiag/grayramp hold));
MSH_CMD_EXPORT_ALIAS(uifreeze_cmd, uifreeze, pause/resume UI redraw);

/* msh: grayfloor <0..15> — 抖动允许输出的最低灰阶级别。
 * 本机面板全刷响应在第 5 级有回跳，默认只用 5~15 这 11 级。 */
static int grayfloor_cmd(int argc, char **argv)
{
  if (argc < 2)
  {
    rt_kprintf("grayfloor=%d (0..15)\n", (int)g_gray_level_floor);

    return 0;
  }
  int v = atoi(argv[1]);
  if (v < 0) v = 0;
  if (v > 15) v = 15;
  g_gray_level_floor = v;
  rt_kprintf("grayfloor=%d\n", v);
  return 0;
}
MSH_CMD_EXPORT(grayfloor_cmd, grayfloor 0..15 - lowest gray level the dither may emit);
MSH_CMD_EXPORT_ALIAS(grayfloor_cmd, grayfloor, lowest gray level the dither may emit);
