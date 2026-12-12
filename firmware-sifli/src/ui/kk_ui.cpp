#include "kk_ui.h"

#include <rtthread.h>
#include <math.h>
#include <string.h>
#include <stdio.h>

#include "Renderer/Renderer.h"
#include "font_ft.h"
#include "ui_core.h"

namespace Kk
{

void line(Renderer *r, int x0, int y0, int x1, int y1, int thick, uint8_t color)
{
  if (thick < 1) thick = 1;
  int dx = x1 - x0, dy = y1 - y0;
  int steps = (dx < 0 ? -dx : dx);
  if ((dy < 0 ? -dy : dy) > steps) steps = (dy < 0 ? -dy : dy);
  if (steps == 0)
  {
    r->fill_rect(x0 - thick / 2, y0 - thick / 2, thick, thick, color);
    return;
  }
  int half = thick / 2;
  for (int i = 0; i <= steps; i++)
  {
    int x = x0 + dx * i / steps;
    int y = y0 + dy * i / steps;
    r->fill_rect(x - half, y - half, thick, thick, color);
  }
}

void ring(Renderer *r, int cx, int cy, int radius, int thick, uint8_t color)
{
  ui_round_stroke(r, cx - radius, cy - radius, radius * 2, radius * 2, radius, thick, color);
}

static void arc(Renderer *r, int cx, int cy, int radius, int thick, int a0, int a1, uint8_t color)
{
  for (int a = a0; a <= a1; a += 4)
  {
    float rad = a * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)lroundf(cosf(rad) * radius),
                   cy + (int)lroundf(sinf(rad) * radius), (thick + 1) / 2, color);
  }
}

void icon(Renderer *r, Icon ic, int cx, int cy, int size, uint8_t color)
{
  const float s = size / 24.0f;
  /* 统一线宽：小图标 2px、中/大 3px、超大 4px。
   * 旧公式 2.4*s 在 20–26px 时会落到 2px 以下或与圆点粘连。 */
  const int t = (size >= 42) ? 4 : (size >= 28 ? 3 : 2);
  auto X = [&](float v) { return cx + (int)lroundf((v - 12.0f) * s); };
  auto Y = [&](float v) { return cy + (int)lroundf((v - 12.0f) * s); };
  auto L = [&](float x0, float y0, float x1, float y1) { line(r, X(x0), Y(y0), X(x1), Y(y1), t, color); };

  switch (ic)
  {
  case IC_HOME:
    L(3, 11, 12, 3); L(12, 3, 21, 11);
    L(5, 10, 5, 20); L(19, 10, 19, 20);
    L(5, 20, 19, 20);
    L(10, 20, 10, 14); L(10, 14, 14, 14); L(14, 14, 14, 20);
    break;
  case IC_SHELF: // 实心书
    ui_round_fill(r, X(6), Y(3), (int)lroundf(12 * s), (int)lroundf(18 * s),
                  (int)lroundf(2 * s), color);
    r->fill_rect(X(9), Y(3), (int)lroundf(2 * s), (int)lroundf(4 * s), 255);
    break;
  case IC_FILES:
    L(3, 7, 3, 20); L(3, 20, 21, 20); L(21, 20, 21, 9); L(21, 9, 11, 9);
    L(11, 9, 9, 7); L(9, 7, 3, 7);
    L(12, 17, 12, 11); L(9, 14, 12, 11); L(15, 14, 12, 11);
    break;
  case IC_SETTINGS:
    /* 两行滑杆（上下错位），避免小尺寸下三个圆点把三根线糊在一起 */
    L(4, 8, 20, 8); L(4, 16, 20, 16);
    r->fill_circle(X(9), Y(8), (int)lroundf(3.0f * s), color);
    r->fill_circle(X(15), Y(16), (int)lroundf(3.0f * s), color);
    break;
  case IC_SEARCH:
    ring(r, X(10.5f), Y(10.5f), (int)lroundf(6.5f * s), t, color);
    L(15.5f, 15.5f, 21, 21);
    break;
  case IC_CHEVRON_R:
    L(9, 5, 16, 12); L(16, 12, 9, 19);
    break;
  case IC_CHEVRON_L:
    L(15, 5, 8, 12); L(8, 12, 15, 19);
    break;
  case IC_CHEVRON_U:
    L(5, 15, 12, 8); L(12, 8, 19, 15);
    break;
  case IC_CHEVRON_D:
    L(5, 9, 12, 16); L(12, 16, 19, 9);
    break;
  case IC_PLAY:
    r->fill_triangle(X(9), Y(5), X(9), Y(19), X(19), Y(12), color);
    break;
  case IC_GRID:
    ui_round_fill(r, X(4), Y(4), (int)lroundf(7 * s), (int)lroundf(7 * s), (int)lroundf(2 * s), color);
    ui_round_fill(r, X(13), Y(4), (int)lroundf(7 * s), (int)lroundf(7 * s), (int)lroundf(2 * s), color);
    ui_round_fill(r, X(4), Y(13), (int)lroundf(7 * s), (int)lroundf(7 * s), (int)lroundf(2 * s), color);
    ui_round_fill(r, X(13), Y(13), (int)lroundf(7 * s), (int)lroundf(7 * s), (int)lroundf(2 * s), color);
    break;
  case IC_LIST:
    for (int i = 0; i < 3; i++)
    {
      r->fill_rect(X(4), Y(5 + i * 6), (int)lroundf(3 * s), (int)lroundf(3 * s), color);
      L(9, 6.5f + i * 6, 20, 6.5f + i * 6);
    }
    break;
  case IC_BOOK:
  case IC_READER:
    L(3, 6, 12, 8); L(12, 8, 21, 6); L(21, 6, 21, 18); L(21, 18, 12, 20);
    L(12, 20, 3, 18); L(3, 18, 3, 6); L(12, 8, 12, 20);
    break;
  case IC_FONT:
    L(5, 5, 19, 5); L(12, 5, 12, 19); L(9, 19, 15, 19);
    break;
  case IC_IMAGE:
    ui_round_stroke(r, X(3), Y(4), (int)lroundf(18 * s), (int)lroundf(16 * s),
                    (int)lroundf(3 * s), t, color);
    L(6, 17, 11, 11); L(11, 11, 16, 17); L(14, 14, 17, 11); L(17, 11, 19, 13);
    r->fill_circle(X(16), Y(8), (int)lroundf(1.8f * s), color);
    break;
  case IC_WIFI:
    arc(r, X(12), Y(18), (int)lroundf(11 * s), t, 205, 335, color);
    arc(r, X(12), Y(18), (int)lroundf(7 * s), t, 210, 330, color);
    r->fill_circle(X(12), Y(18), (int)lroundf(2.0f * s), color);
    break;
  case IC_HOTSPOT:
    arc(r, X(12), Y(13), (int)lroundf(8 * s), t, 120, 240, color);
    arc(r, X(12), Y(13), (int)lroundf(4.5f * s), t, 125, 235, color);
    r->fill_circle(X(12), Y(13), (int)lroundf(2.0f * s), color);
    L(12, 16, 12, 21);
    break;
  case IC_USB:
    L(12, 3, 12, 20); L(12, 8, 7, 12); L(7, 12, 7, 15); L(12, 11, 17, 15);
    r->fill_circle(X(7), Y(16), (int)lroundf(1.8f * s), color);
    L(17, 15, 17, 18);
    r->fill_rect(X(15), Y(18), (int)lroundf(4 * s), (int)lroundf(3 * s), color);
    r->fill_triangle(X(9), Y(3), X(15), Y(3), X(12), Y(6), color);
    break;
  case IC_IMPORT:
    L(4, 14, 4, 20); L(4, 20, 20, 20); L(20, 20, 20, 14);
    L(12, 4, 12, 14); L(8, 10, 12, 14); L(16, 10, 12, 14);
    break;
  case IC_TOC:
    for (int i = 0; i < 3; i++)
    {
      r->fill_circle(X(5), Y(6 + i * 6), (int)lroundf(1.4f * s), color);
      L(9, 6 + i * 6, 20, 6 + i * 6);
    }
    break;
  case IC_BOOKMARK:
    L(7, 4, 7, 20); L(17, 4, 17, 20); L(7, 4, 17, 4);
    L(7, 20, 12, 16); L(12, 16, 17, 20);
    break;
  case IC_STATS:
    L(4, 20, 20, 20);
    r->fill_rect(X(6), Y(12), (int)lroundf(3 * s), (int)lroundf(8 * s), color);
    r->fill_rect(X(11), Y(7), (int)lroundf(3 * s), (int)lroundf(13 * s), color);
    r->fill_rect(X(16), Y(14), (int)lroundf(3 * s), (int)lroundf(6 * s), color);
    break;
  case IC_CLOCK:
    ring(r, X(12), Y(12), (int)lroundf(9 * s), t, color);
    L(12, 12, 12, 7); L(12, 12, 16, 14);
    break;
  case IC_PLUS:
    L(12, 5, 12, 19); L(5, 12, 19, 12);
    break;
  case IC_MINUS:
    L(5, 12, 19, 12);
    break;
  case IC_MORE:
    r->fill_circle(X(5), Y(12), (int)lroundf(2 * s), color);
    r->fill_circle(X(12), Y(12), (int)lroundf(2 * s), color);
    r->fill_circle(X(19), Y(12), (int)lroundf(2 * s), color);
    break;
  case IC_CHECK:
    L(4, 12, 9, 18); L(9, 18, 20, 5);
    break;
  case IC_BT:
    L(7, 7, 17, 17); L(17, 17, 12, 21); L(12, 3, 12, 21);
    L(12, 3, 17, 7); L(17, 7, 7, 17);
    break;
  }
}

void set_size(int px)
{
  if (epd_font_ft_get_size() != px) epd_font_ft_set_size(px);
}

void text(Renderer *r, int x, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  set_size(px);
  r->set_text_fg(color >> 4);
  ui_text(r, x, y_top, s, bold);
  r->set_text_fg(0);
}

void text_c(Renderer *r, int cx, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  set_size(px);
  int w = r->get_text_width(s, bold);
  text(r, cx - w / 2, y_top, s, px, bold, color);
}

void text_r(Renderer *r, int right_x, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  set_size(px);
  int w = r->get_text_width(s, bold);
  text(r, right_x - w, y_top, s, px, bold, color);
}

void text_fit(Renderer *r, int x, int y_top, int max_w, const char *s, int px, bool bold, uint8_t color)
{
  set_size(px);
  if (r->get_text_width(s, bold) <= max_w)
  {
    text(r, x, y_top, s, px, bold, color);
    return;
  }
  char buf[192];
  int n = 0, last = 0;
  buf[0] = '\0';
  while (s[n] && n < (int)sizeof(buf) - 4)
  {
    unsigned char c = (unsigned char)s[n];
    int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    memcpy(buf + n, s + n, len);
    n += len;
    buf[n] = '\0';
    if (r->get_text_width(buf, bold) > max_w)
    {
      buf[last] = '\0';
      break;
    }
    last = n;
  }
  if (last)
  {
    strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
  }
  text(r, x, y_top, buf, px, bold, color);
}

void card(Renderer *r, int x, int y, int w, int h, int radius)
{
  /* 线框卡片：白底 + 黑色圆角实线（与电源菜单同款），不再用浅灰实底。 */
  ui_round_fill(r, x, y, w, h, radius, PAPER);
  ui_round_stroke(r, x, y, w, h, radius, 2, INK);
}

void icon_button(Renderer *r, int cx, int cy, int diameter, Icon ic, int icon_size,
                 bool filled, uint8_t color)
{
  if (filled)
  {
    r->fill_circle(cx, cy, diameter / 2, PAPER);
    ui_round_stroke(r, cx - diameter / 2, cy - diameter / 2, diameter, diameter,
                    diameter / 2, 2, INK);
  }
  icon(r, ic, cx, cy, icon_size, color);
}

void toggle(Renderer *r, int right_x, int cy, bool on)
{
  const int w = 56, h = 32, rad = h / 2;
  int x = right_x - w;
  int y = cy - h / 2;
  if (on)
  {
    ui_round_fill(r, x, y, w, h, rad, INK);
    r->fill_circle(x + w - rad, cy, rad - 4, PAPER);
  }
  else
  {
    ui_round_fill(r, x, y, w, h, rad, PAPER);
    ui_round_stroke(r, x, y, w, h, rad, 2, INK);
    r->fill_circle(x + rad, cy, rad - 4, INK);
  }
}

void progress(Renderer *r, int x, int y, int w, int h, int pct, uint8_t fg, uint8_t bg)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  (void)bg;
  /* 线框轨道：白底 + 黑描边，已读段实心。 */
  ui_round_fill(r, x, y, w, h, h / 2, PAPER);
  int fw = w * pct / 100;
  if (fw > 0)
  {
    if (fw < h) fw = h;
    ui_round_fill(r, x, y, fw, h, h / 2, fg);
  }
  ui_round_stroke(r, x, y, w, h, h / 2, 2, INK);
}

void row(Renderer *r, int x, int y, int w, int h, Icon ic, const char *label,
         const char *value, bool chevron, bool icon_ring)
{
  (void)icon_ring;
  int cy = y + h / 2;
  icon(r, ic, x + 26, cy, IC_MD, INK);
  set_size(PX_BODY);
  int right = x + w - (chevron ? 26 : 16);
  if (value && value[0])
  {
    text_r(r, right, y + (h - 24) / 2 - 2, value, 24, false, SUBTLE);
    right -= r->get_text_width(value, false) + 14;
  }
  int label_max = right - (x + 54);
  text_fit(r, x + 60, y + (h - 24) / 2 - 2, label_max > 40 ? label_max : 40,
           label, 24, false, INK);
  if (chevron)
  {
    icon(r, IC_CHEVRON_R, x + w - 16, cy, IC_SM, SUBTLE);
  }
}

void page_dots(Renderer *r, int cx, int cy, int count, int current)
{
  if (count <= 0) return;
  const int d = 36, gap = 10;
  int total = count * d + (count - 1) * gap;
  int x0 = cx - total / 2;
  for (int i = 0; i < count; i++)
  {
    int x = x0 + i * (d + gap);
    if (i == current)
    {
      r->fill_circle(x + d / 2, cy, d / 2, INK);
      char b[8];
      rt_snprintf(b, sizeof(b), "%d", i + 1);
      set_size(20);
      int tw = r->get_text_width(b);
      r->set_text_fg(15);
      ui_text(r, x + d / 2 - tw / 2, cy - 20 + (20 - r->get_line_height()) / 2 + 2, b);
      r->set_text_fg(0);
    }
    else
    {
      r->fill_circle(x + d / 2, cy, d / 2, PAPER);
      ui_round_stroke(r, x, cy - d / 2, d, d, d / 2, 2, INK);
      char b[8];
      rt_snprintf(b, sizeof(b), "%d", i + 1);
      set_size(20);
      int tw = r->get_text_width(b);
      ui_text(r, x + d / 2 - tw / 2, cy - 20 + (20 - r->get_line_height()) / 2 + 2, b);
    }
  }
}

static const uint8_t kDigits[10][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
};

void dot_clock(Renderer *r, int x, int y, int w, int h, int hh, int mm)
{
  const int d[4] = {hh / 10, hh % 10, mm / 10, mm % 10};
  /* 2x2 布局：宽 11 拍、高 15.6 拍 */
  int p = (int)((w - 40) / 11.2f);
  int ph = (int)((h - 36) / 15.6f);
  if (ph < p) p = ph;
  if (p < 8) p = 8;
  int dot = (int)(p * 0.62f);
  if (dot < 4) dot = 4;
  int gw = 5 * p, gh = 7 * p, gap = 2 * p;
  int total_w = gw * 2 + gap, total_h = gh * 2 + gap;
  int x0 = x + (w - total_w) / 2;
  int y0 = y + (h - total_h) / 2;

  for (int n = 0; n < 4; n++)
  {
    int col = n & 1, row = n >> 1;
    int bx = x0 + col * (gw + gap);
    int by = y0 + row * (gh + gap);
    for (int ry = 0; ry < 7; ry++)
    {
      for (int rx = 0; rx < 5; rx++)
      {
        int cx = bx + rx * p + p / 2;
        int cy = by + ry * p + p / 2;
        bool lit = (kDigits[d[n]][ry] >> (4 - rx)) & 1;
        r->needs_gray(lit ? INK : GHOST);
        r->fill_circle(cx, cy, dot / 2, lit ? INK : GHOST);
      }
    }
  }
}

void battery_pill(Renderer *r, int right_x, int cy, int pct, bool charging)
{
  /* 线框电池：白底 + 2px 黑圆角描边 + 右侧触点，与全 UI 的线框卡片统一。
   * 内部电量块实心；充电时在电量块上用反色闪电。 */
  const int w = 58, h = 26, rad = 8;
  int x = right_x - w - 5;   /* 留出右侧触点 */
  int y = cy - h / 2;
  ui_round_fill(r, x, y, w, h, rad, PAPER);
  ui_round_stroke(r, x, y, w, h, rad, 2, INK);
  ui_round_fill(r, x + w + 1, cy - 5, 4, 10, 2, INK);

  int ix = x + 5, iy = y + 5, iw = w - 10, ih = h - 10;
  int p = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
  int fw = iw * p / 100;
  if (fw > 0)
  {
    if (fw < ih) fw = ih;
    ui_round_fill(r, ix, iy, fw, ih, ih / 2, INK);
  }
  if (charging)
  {
    int cx = x + w / 2;
    uint8_t bolt = (fw > w / 2) ? PAPER : INK;
    line(r, cx - 4, cy - 7, cx + 2, cy - 1, 3, bolt);
    line(r, cx + 2, cy - 1, cx - 2, cy + 1, 3, bolt);
    line(r, cx - 2, cy + 1, cx + 4, cy + 7, 3, bolt);
  }
}}
