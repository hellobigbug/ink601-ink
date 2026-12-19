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
static bool g_bw = false;
void set_bw(bool on) { g_bw = on; epd_font_ft_set_bw(on ? 1 : 0); }
bool is_bw() { return g_bw; }
static inline uint8_t snap(uint8_t c) { return (g_bw && c != PAPER) ? INK : c; }

/* 字重：标题用最粗档，正文/说明用常规档。以前全局字重固定在最粗，
 * 所有文字一样粗，没有层次。 */
enum { WEIGHT_REG = 1, WEIGHT_BOLD = 2 };

// ---------------------------------------------------------------------------
// 基础图元
// ---------------------------------------------------------------------------
static void stroke_line(Renderer *r, int x0, int y0, int x1, int y1, int thick, uint8_t color)
{
  int dx = x1 - x0, dy = y1 - y0;
  int steps = (dx < 0 ? -dx : dx);
  if ((dy < 0 ? -dy : dy) > steps) steps = (dy < 0 ? -dy : dy);
  const int half = thick / 2;
  for (int i = 0; i <= steps; i++)
  {
    r->fill_rect(x0 + dx * i / steps - half, y0 + dy * i / steps - half, thick, thick, color);
  }
}

static void arc(Renderer *r, int cx, int cy, int radius, int thick, int a0, int a1, uint8_t color)
{
  for (int a = a0; a <= a1; a += 3)
  {
    float rad = a * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)lroundf(cosf(rad) * radius),
                   cy + (int)lroundf(sinf(rad) * radius), (thick + 1) / 2, color);
  }
}

void icon(Renderer *r, Icon ic, int cx, int cy, int size, uint8_t color)
{
  color = snap(color);
  const float s = size / 24.0f;
  /* 线宽随图标尺寸分档：小 2px、中 3px、大 4px（6 寸精细刻度下整体收细） */
  const int t = (size >= 80) ? 4 : (size >= 48) ? 3 : 2;
  auto X = [&](float v) { return cx + (int)lroundf((v - 12.0f) * s); };
  auto Y = [&](float v) { return cy + (int)lroundf((v - 12.0f) * s); };
  auto L = [&](float x0, float y0, float x1, float y1) { stroke_line(r, X(x0), Y(y0), X(x1), Y(y1), t, color); };
  auto C = [&](float x, float y, float rad) { r->fill_circle(X(x), Y(y), (int)lroundf(rad * s), color); };
  auto R = [&](float x, float y, float w, float h, float rad) {
    ui_round_fill(r, X(x), Y(y), (int)lroundf(w * s), (int)lroundf(h * s), (int)lroundf(rad * s), color);
  };

  switch (ic)
  {
  case IC_SHELF:   // 三本并排的书
    R(4, 3, 4, 18, 1.2f);
    R(10, 3, 4, 18, 1.2f);
    R(16, 6.5f, 4, 14.5f, 1.2f);
    break;
  case IC_FILES:   // 文件夹
    L(3, 19, 3, 6); L(3, 6, 9, 6); L(9, 6, 11, 8); L(11, 8, 21, 8);
    L(21, 8, 21, 19); L(21, 19, 3, 19);
    break;
  case IC_SETTINGS:  // 两条滑杆
    L(3, 8, 21, 8); L(3, 16, 21, 16);
    r->fill_circle(X(9), Y(8), (int)lroundf(3.6f * s), PAPER);
    C(9, 8, 2.6f);
    r->fill_circle(X(15), Y(16), (int)lroundf(3.6f * s), PAPER);
    C(15, 16, 2.6f);
    break;
  case IC_SEARCH:
    ui_round_stroke(r, X(4), Y(4), (int)lroundf(13 * s), (int)lroundf(13 * s),
                    (int)lroundf(6.5f * s), t, color);
    L(16.2f, 16.2f, 21, 21);
    break;
  case IC_CHEVRON_R: L(9, 5, 16, 12); L(16, 12, 9, 19); break;
  case IC_CHEVRON_L: L(15, 5, 8, 12); L(8, 12, 15, 19); break;
  case IC_CHEVRON_U: L(5, 15, 12, 8); L(12, 8, 19, 15); break;
  case IC_CHEVRON_D: L(5, 9, 12, 16); L(12, 16, 19, 9); break;
  case IC_PLAY:
    r->fill_triangle(X(8), Y(5), X(8), Y(19), X(19), Y(12), color);
    break;
  case IC_GRID:
    R(3.5f, 3.5f, 7.5f, 7.5f, 2); R(13, 3.5f, 7.5f, 7.5f, 2);
    R(3.5f, 13, 7.5f, 7.5f, 2); R(13, 13, 7.5f, 7.5f, 2);
    break;
  case IC_LIST:
    for (int i = 0; i < 3; i++)
    {
      C(5, 6.5f + i * 5.5f, 1.3f);
      L(9.5f, 6.5f + i * 5.5f, 21, 6.5f + i * 5.5f);
    }
    break;
  case IC_BOOK:
  case IC_READER:
    L(3, 6.5f, 12, 8.5f); L(12, 8.5f, 21, 6.5f); L(21, 6.5f, 21, 18);
    L(21, 18, 12, 20); L(12, 20, 3, 18); L(3, 18, 3, 6.5f);
    L(12, 8.5f, 12, 20);
    break;
  case IC_FONT:   // 大 A 小 a
    L(3, 19, 8.5f, 5); L(8.5f, 5, 14, 19); L(5.3f, 13, 11.7f, 13);
    ui_round_stroke(r, X(14.5f), Y(10), (int)lroundf(6.5f * s), (int)lroundf(9 * s),
                    (int)lroundf(3.2f * s), t, color);
    L(21, 11, 21, 15.5f);
    break;
  case IC_IMAGE:
    ui_round_stroke(r, X(3), Y(4), (int)lroundf(18 * s), (int)lroundf(16 * s),
                    (int)lroundf(3 * s), t, color);
    L(6, 17, 11, 11); L(11, 11, 16, 17); L(14, 14, 17, 11); L(17, 11, 19, 13);
    C(16, 8, 1.6f);
    break;
  case IC_TOC:   // 目录：三条长短不一的线
    for (int i = 0; i < 3; i++)
    {
      C(4.5f, 6 + i * 6, 1.3f);
      L(9, 6 + i * 6, 21, 6 + i * 6);
    }
    break;
  case IC_BOOKMARK:
    L(6, 4, 6, 21); L(18, 4, 18, 21); L(6, 4, 18, 4);
    L(6, 21, 12, 15); L(12, 15, 18, 21);
    break;
  case IC_STATS:
    L(3, 20, 21, 20);
    R(5, 13, 3.2f, 7, 0.8f); R(10.4f, 7, 3.2f, 13, 0.8f); R(15.8f, 10, 3.2f, 10, 0.8f);
    break;
  case IC_CLOCK:
    ui_round_stroke(r, X(3), Y(3), (int)lroundf(18 * s), (int)lroundf(18 * s),
                    (int)lroundf(9 * s), t, color);
    L(12, 12, 12, 7); L(12, 12, 16, 14);
    break;
  case IC_PLUS: L(12, 5, 12, 19); L(5, 12, 19, 12); break;
  case IC_MINUS: L(5, 12, 19, 12); break;
  case IC_MORE:
    C(5, 12, 1.6f); C(12, 12, 1.6f); C(19, 12, 1.6f);
    break;
  case IC_CHECK: L(4, 12.5f, 9.5f, 18); L(9.5f, 18, 20, 5.5f); break;
  case IC_BT:
    L(7, 7.5f, 17, 16.5f); L(17, 16.5f, 12, 21.5f); L(12, 2.5f, 12, 21.5f);
    L(12, 2.5f, 17, 7.5f); L(17, 7.5f, 7, 16.5f);
    break;
  case IC_USB:
    L(12, 3, 12, 20); L(12, 9, 7, 12.5f); L(7, 12.5f, 7, 15); L(12, 10.5f, 17, 14.5f);
    C(7, 16.5f, 1.6f);
    L(17, 14.5f, 17, 17);
    R(15, 17, 4, 3, 0.6f);
    r->fill_triangle(X(9.5f), Y(3), X(14.5f), Y(3), X(12), Y(5.5f), color);
    break;
  case IC_IMPORT:
    L(4, 14, 4, 20); L(4, 20, 20, 20); L(20, 20, 20, 14);
    L(12, 4, 12, 14); L(8, 10, 12, 14); L(16, 10, 12, 14);
    break;
  case IC_WIFI:
    arc(r, X(12), Y(18), (int)lroundf(11 * s), t, 205, 335, color);
    arc(r, X(12), Y(18), (int)lroundf(6.5f * s), t, 210, 330, color);
    C(12, 18, 1.6f);
    break;
  case IC_HOTSPOT:
    arc(r, X(12), Y(13), (int)lroundf(8 * s), t, 120, 240, color);
    arc(r, X(12), Y(13), (int)lroundf(4.5f * s), t, 125, 235, color);
    C(12, 13, 1.6f);
    L(12, 16, 12, 21);
    break;
  case IC_SUN:
    ui_round_stroke(r, X(8), Y(8), (int)lroundf(8 * s), (int)lroundf(8 * s),
                    (int)lroundf(4 * s), t, color);
    for (int k = 0; k < 8; k++)
    {
      float a = k * 45 * 3.14159265f / 180.0f;
      stroke_line(r, X(12 + cosf(a) * 9), Y(12 + sinf(a) * 9), X(12 + cosf(a) * 10.8f),
                  Y(12 + sinf(a) * 10.8f), t, color);
    }
    break;
  case IC_MOON:
    arc(r, X(12), Y(12), (int)lroundf(8.5f * s), t, 200, 340, color);
    arc(r, X(17), Y(9), (int)lroundf(6.5f * s), t, 110, 250, color);
    break;
  case IC_LOCK:
    ui_round_fill(r, X(5), Y(10), (int)lroundf(14 * s), (int)lroundf(11 * s),
                  (int)lroundf(2.5f * s), color);
    ui_round_stroke(r, X(7.5f), Y(3), (int)lroundf(9 * s), (int)lroundf(11 * s),
                    (int)lroundf(4.5f * s), t, color);
    r->fill_rect(X(7.5f), Y(9), (int)lroundf(9 * s), (int)lroundf(5 * s), PAPER);
    ui_round_fill(r, X(5), Y(10), (int)lroundf(14 * s), (int)lroundf(11 * s),
                  (int)lroundf(2.5f * s), color);
    r->fill_circle(X(12), Y(15), (int)lroundf(1.5f * s), PAPER);
    break;
  case IC_REFRESH:
    arc(r, X(12), Y(12), (int)lroundf(8.5f * s), t, -60, 200, color);
    r->fill_triangle(X(19.5f), Y(3), X(20.5f), Y(10), X(14), Y(7), color);
    break;
  case IC_INFO:
    ui_round_stroke(r, X(3), Y(3), (int)lroundf(18 * s), (int)lroundf(18 * s),
                    (int)lroundf(9 * s), t, color);
    L(12, 11, 12, 17); C(12, 7.5f, 1.3f);
    break;
  case IC_TRASH:
    L(4, 7, 20, 7); L(9.5f, 7, 9.5f, 4); L(9.5f, 4, 14.5f, 4); L(14.5f, 4, 14.5f, 7);
    L(6, 7, 7, 20); L(7, 20, 17, 20); L(17, 20, 18, 7);
    L(10.3f, 10.5f, 10.3f, 17); L(13.7f, 10.5f, 13.7f, 17);
    break;
  case IC_HOME:
  default:
    L(3, 11, 12, 3); L(12, 3, 21, 11);
    L(5, 10, 5, 20); L(19, 10, 19, 20);
    L(5, 20, 19, 20);
    L(10, 20, 10, 14); L(10, 14, 14, 14); L(14, 14, 14, 20);
    break;
  }
}

// ---------------------------------------------------------------------------
// 文字
// ---------------------------------------------------------------------------
static void enter_text(int px, int bold, int *ps, int *pb, int *pl)
{
  *ps = epd_font_ft_get_size();
  *pb = epd_font_ft_get_bold();
  *pl = epd_font_ft_get_letter_spacing();
  if (*ps != px) epd_font_ft_set_size(px);
  const int wb = bold ? WEIGHT_BOLD : WEIGHT_REG;
  if (*pb != wb) epd_font_ft_set_bold(wb);
  /* 阅读字间距不能泄漏到 UI 字体；测宽和绘制须使用同一字距。 */
  if (*pl != 0) epd_font_ft_set_letter_spacing(0);
}
static void leave_text(int ps, int pb, int pl)
{
  if (epd_font_ft_get_letter_spacing() != pl) epd_font_ft_set_letter_spacing(pl);
  if (epd_font_ft_get_bold() != pb) epd_font_ft_set_bold(pb);
  if (epd_font_ft_get_size() != ps) epd_font_ft_set_size(ps);
}

void text(Renderer *r, int x, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  if (!s || !s[0]) return;
  int ps, pb, pl;
  enter_text(px, bold, &ps, &pb, &pl);
  color = snap(color);
  r->set_text_fg(color >> 4);
  ui_text(r, x, y_top, s, false);
  r->set_text_fg(0);
  leave_text(ps, pb, pl);
}

int text_width(Renderer *r, const char *s, int px, bool bold)
{
  if (!s || !s[0]) return 0;
  int ps, pb, pl;
  enter_text(px, bold, &ps, &pb, &pl);
  const int w = r->get_text_width(s, false);
  leave_text(ps, pb, pl);
  return w;
}

void text_crisp(Renderer *r, int x, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  const bool old_bw = g_bw;
  epd_font_ft_set_bw(1);
  text(r, x, y_top, s, px, bold, color);
  epd_font_ft_set_bw(old_bw ? 1 : 0);
}
void text_crisp_c(Renderer *r, int cx, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  text_crisp(r, cx - text_width(r, s, px, bold) / 2, y_top, s, px, bold, color);
}

void text_c(Renderer *r, int cx, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  text(r, cx - text_width(r, s, px, bold) / 2, y_top, s, px, bold, color);
}

void text_r(Renderer *r, int right_x, int y_top, const char *s, int px, bool bold, uint8_t color)
{
  text(r, right_x - text_width(r, s, px, bold), y_top, s, px, bold, color);
}

static int utf8_len(unsigned char c)
{
  if ((c & 0xE0) == 0xC0) return 2;
  if ((c & 0xF0) == 0xE0) return 3;
  if ((c & 0xF8) == 0xF0) return 4;
  return 1;
}

void text_fit(Renderer *r, int x, int y_top, int max_w, const char *s, int px, bool bold,
              uint8_t color)
{
  if (!s) return;
  if (text_width(r, s, px, bold) <= max_w)
  {
    text(r, x, y_top, s, px, bold, color);
    return;
  }
  char buf[192];
  int n = 0, last = 0;
  buf[0] = '\0';
  while (s[n] && n < (int)sizeof(buf) - 4)
  {
    int len = utf8_len((unsigned char)s[n]);
    memcpy(buf + n, s + n, len);
    n += len;
    buf[n] = '\0';
    if (text_width(r, buf, px, bold) > max_w)
    {
      buf[last] = '\0';
      break;
    }
    last = n;
  }
  if (last)
  {
    const int ew = text_width(r, "…", px, bold);
    while (last > 0 && text_width(r, buf, px, bold) + ew > max_w)
    {
      last--;
      while (last > 0 && ((unsigned char)buf[last] & 0xC0) == 0x80) last--;
      buf[last] = '\0';
    }
    strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
  }
  text(r, x, y_top, buf, px, bold, color);
}

int wrap_lines(Renderer *r, const char *s, int max_w, int px, int bold, int *starts,
               int max_lines, int *lens)
{
  if (!s) return 0;
  int ps, pb, pl;
  enter_text(px, bold, &ps, &pb, &pl);
  const int n = (int)strlen(s);
  char tmp[160];
  int pos = 0, li = 0;
  while (pos < n && li < max_lines)
  {
    int end = pos, last = pos;
    while (end < n)
    {
      const int len = utf8_len((unsigned char)s[end]);
      const int cand = end + len - pos;
      if (cand >= (int)sizeof(tmp)) break;
      memcpy(tmp, s + pos, cand);
      tmp[cand] = '\0';
      if (r->get_text_width(tmp, false) > max_w) break;
      end += len;
      last = end;
    }
    if (last == pos)   // 单个字都放不下：强制放一个
    {
      int len = utf8_len((unsigned char)s[pos]);
      if (pos + len > n) len = n - pos;
      last = pos + len;
    }
    starts[li] = pos;
    lens[li] = last - pos;
    li++;
    pos = last;
  }
  leave_text(ps, pb, pl);
  return li;
}

// ---------------------------------------------------------------------------
// 形状
// ---------------------------------------------------------------------------
void fill(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color)
{
  ui_round_fill(r, x, y, w, h, radius, snap(color));
}

void outline(Renderer *r, int x, int y, int w, int h, int radius, int thick)
{
  ui_round_stroke(r, x, y, w, h, radius, thick, INK);
}

/* 圆角矩形内判定（用于在圆角内铺网点） */
static bool in_round(int px, int py, int x, int y, int w, int h, int rad)
{
  int dx = 0, dy = 0;
  if (px < x + rad) dx = x + rad - px;
  else if (px > x + w - 1 - rad) dx = px - (x + w - 1 - rad);
  if (py < y + rad) dy = y + rad - py;
  else if (py > y + h - 1 - rad) dy = py - (y + h - 1 - rad);
  return dx * dx + dy * dy <= rad * rad;
}

void fill_gray(Renderer *r, int x, int y, int w, int h, int radius, int level)
{
  if (radius * 2 > h) radius = h / 2;
  if (radius * 2 > w) radius = w / 2;
  if (!g_bw && level == 1)
  {
    r->needs_gray(221);
    ui_round_fill(r, x, y, w, h, radius, 221);
    return;
  }
  const int grid = (level == 1) ? 3 : 4;
  const int dot = (level == 1) ? 1 : 2;
  for (int row = 0, py = y; py < y + h; row++, py += grid)
  {
    for (int col = 0, px = x + ((row & 1) ? grid / 2 : 0); px < x + w; col++, px += grid)
    {
      bool ok = true;
      for (int j = 0; j < dot && ok; j++)
        for (int i = 0; i < dot && ok; i++)
          if (!in_round(px + i, py + j, x, y, w, h, radius)) ok = false;
      if (ok) r->fill_rect(px, py, dot, dot, INK);
    }
  }
}

void icon_tile(Renderer *r, int x, int y, Icon ic, int size)
{
  /* 简约化：不再铺网点底板。网点在局刷下会留下颗粒残影，
   * 图标本身已经足够表达行类型，层次交给字重与留白。 */
  icon(r, ic, x + size / 2, y + size / 2, size * 5 / 8, INK);
}

void icon_button(Renderer *r, int cx, int cy, int diameter, Icon ic, int icon_size, bool framed)
{
  if (framed)
  {
    r->fill_circle(cx, cy, diameter / 2, PAPER);
    ui_round_stroke(r, cx - diameter / 2, cy - diameter / 2, diameter, diameter, diameter / 2,
                    HAIR, INK);
  }
  icon(r, ic, cx, cy, icon_size, INK);
}

void separator(Renderer *r, int x, int y, int w, int inset_left, int inset_right)
{
  const int len = w - inset_left - inset_right;
  if (len > 0) ui_rule_bar(r, x + inset_left, y, len, INK);
}

void rule(Renderer *r, int y)
{
  ui_rule_bar(r, MARGIN, y, CONTENT_W, INK);
}

// ---------------------------------------------------------------------------
// 控件
// ---------------------------------------------------------------------------
void toggle(Renderer *r, int right_x, int cy, bool on)
{
  /* 圆角矩形开关（与加减键同一套圆角方形语言） */
  const int w = 68, h = 38, rad = 12;
  const int x = right_x - w, y = cy - h / 2;
  if (on)
  {
    fill(r, x, y, w, h, rad, G_ACCENT);
    fill(r, x + w - 5 - 28, y + 5, 28, 28, 9, PAPER);
  }
  else
  {
    fill(r, x, y, w, h, rad, PAPER);
    ui_round_stroke(r, x, y, w, h, rad, HAIR, INK);
    fill(r, x + 5, y + 5, 28, 28, 9, INK);
  }
}

void segmented(Renderer *r, int x, int y, int w, int h, const char **labels, int n, int sel,
               int id_base)
{
  if (n <= 0) return;
  fill(r, x, y, w, h, 8, G_CARD);
  const int cell = w / n;
  fill(r, x + sel * cell + 4, y + 4, cell - 8, h - 8, 6, G_ACCENT);
  for (int i = 0; i < n; i++)
  {
    const int cx = x + cell * i + cell / 2;
    const int ty = y + (h - T_SUBHEAD) / 2 - 2;
    const bool on = (i == sel);
    text_c(r, cx, ty, labels[i], T_SUBHEAD, on, on ? PAPER : G_MUTE);
    g_ui_controls.add(x + cell * i, y, cell, h, id_base + i, UI_CTL_TAP);
  }
}

void slider(Renderer *r, int x, int cy, int w, int value, int id)
{
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  const int kx = x + w * value / 100;
  /* 未选段细线、已选段粗条：不依赖灰色也能区分 */
  r->fill_rect(kx, cy - 3, x + w - kx, 6, INK);
  if (kx - x > 0)
  {
    fill(r, x, cy - 4, kx - x, 8, 4, INK);
  }
  r->fill_circle(kx, cy, 16, INK);
  r->fill_circle(kx, cy, 7, PAPER);
  r->fill_circle(kx, cy, 3, INK);
  g_ui_controls.add(x - 24, cy - 44, w + 48, 88, id, UI_CTL_DRAG);
}

/* 档位条两端按钮占用：按钮 + 间距 */
static const int LEVEL_PAD = LEVEL_BTN + 12;

void level_bar(Renderer *r, int x, int cy, int w, int value, int minus_id, int plus_id,
               int bar_id)
{
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  const int b = LEVEL_BTN;           /* 40px 圆角方形 */
  const int mx = x, px = x + w - b;
  fill(r, mx, cy - b / 2, b, b, 10, PAPER);
  ui_round_stroke(r, mx, cy - b / 2, b, b, 10, 2, INK);
  icon(r, IC_MINUS, mx + b / 2, cy, 18, INK);
  fill(r, px, cy - b / 2, b, b, 10, G_ACCENT);
  icon(r, IC_PLUS, px + b / 2, cy, 18, PAPER);
  g_ui_controls.add(mx, cy - b / 2, b, b, minus_id, UI_CTL_TAP);
  g_ui_controls.add(px, cy - b / 2, b, b, plus_id, UI_CTL_TAP);

  const int bx0 = x + b + 12;
  const int bw = w - 2 * (b + 12);
  if (bw > 0)
  {
    ui_round_stroke(r, bx0, cy - 8, bw, 16, 8, 2, G_RULE);
    const int fw = (bw - 4) * value / 100;
    if (fw > 0) fill(r, bx0 + 2, cy - 6, fw < 12 ? 12 : fw, 12, 6, INK);
    g_ui_controls.add(bx0, cy - 24, bw, 48, bar_id, UI_CTL_TAP);
  }
}

int level_bar_value_at(int x, int w, int px)
{
  const int bx0 = x + LEVEL_BTN + 12;
  const int bw = w - 2 * (LEVEL_BTN + 12);
  if (bw <= 0 || px < bx0 || px >= bx0 + bw) return -1;
  int v = (px - bx0) * 100 / bw;
  if (v < 1) v = 1;
  if (v > 100) v = 100;
  return v;
}

void stepper(Renderer *r, int right_x, int cy, const char *value, int minus_id, int plus_id)
{
  const int d = 40, gap = 84;
  const int px = right_x - d / 2, mx = px - d - gap;
  fill(r, mx - d / 2, cy - d / 2, d, d, 10, PAPER);
  ui_round_stroke(r, mx - d / 2, cy - d / 2, d, d, 10, 2, INK);
  icon(r, IC_MINUS, mx, cy, 18, INK);
  fill(r, px - d / 2, cy - d / 2, d, d, 10, G_ACCENT);
  icon(r, IC_PLUS, px, cy, 18, PAPER);
  text_c(r, (mx + px) / 2, cy - T_HEADLINE / 2, value, T_HEADLINE, true, INK);
  g_ui_controls.add(mx - d / 2, cy - d / 2, d, d, minus_id, UI_CTL_TAP);
  g_ui_controls.add(px - d / 2, cy - d / 2, d, d, plus_id, UI_CTL_TAP);
}

void button(Renderer *r, int x, int y, int w, int h, const char *label, bool filled)
{
  const int rad = R_CONTROL;
  if (filled)
  {
    fill(r, x, y, w, h, rad, G_ACCENT);
    text_c(r, x + w / 2, y + (h - T_HEADLINE) / 2, label, T_HEADLINE, true, PAPER);
  }
  else
  {
    fill(r, x, y, w, h, rad, G_CARD);
    text_c(r, x + w / 2, y + (h - T_HEADLINE) / 2, label, T_HEADLINE, false, INK);
  }
}

void grabber(Renderer *r, int y)
{
  fill(r, W / 2 - 28, y, 56, 6, 3, INK);
}

void page_dots(Renderer *r, int cy, int count, int current, int id_base)
{
  if (count <= 1) return;
  const int d = 12, gap = 10, max_dots = 9;
  int first = current - max_dots / 2;
  if (first < 0) first = 0;
  if (first + max_dots > count) first = count - max_dots;
  const int shown = (count - first) < max_dots ? (count - first) : max_dots;
  const int total = shown * d + (shown - 1) * gap;
  const int x0 = W / 2 - total / 2;
  for (int k = 0; k < shown; k++)
  {
    const int idx = first + k;
    const int cx = x0 + k * (d + gap) + d / 2;
    if (idx == current)
      r->fill_circle(cx, cy, d / 2, INK);
    else
      r->fill_circle(cx, cy, 2, INK);
    g_ui_controls.add(cx - 22, cy - 22, 44, 44, id_base + k, UI_CTL_TAP);
  }
}

// ---------------------------------------------------------------------------
// 导航
// ---------------------------------------------------------------------------
void large_title(Renderer *r, const char *title)
{
  text(r, MARGIN, LARGETITLE_Y, title, T_LARGETITLE, true, INK);
}

void nav_bar(Renderer *r, const char *title, int back_id)
{
  /* 二级页统一：左上圆角返回按钮 + 居中标题 */
  fill(r, MARGIN, 44, 112, 48, 8, G_CARD);
  icon(r, IC_CHEVRON_L, MARGIN + 22, 68, 22, INK);
  text(r, MARGIN + 44, 55, "返回", 22, true, INK);
  text_c(r, W / 2, 52, title, 28, true, INK);
  if (back_id) g_ui_controls.add(MARGIN, 40, 128, 56, back_id, UI_CTL_TAP);
}

void group_header(Renderer *r, int y, const char *title)
{
  if (!title || !title[0]) return;
  text(r, MARGIN, y, title, T_FOOTNOTE, false, INK);
}

void group_footer(Renderer *r, int y, const char *text)
{
  if (!text || !text[0]) return;
  int starts[4], lens[4];
  char line[192];
  int n = wrap_lines(r, text, CONTENT_W - SP_5 * 2, T_FOOTNOTE, false, starts, 3, lens);
  for (int i = 0; i < n; i++)
  {
    int len = lens[i];
    if (len >= (int)sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, text + starts[i], len);
    line[len] = 0;
    Kk::text(r, MARGIN + SP_4, y + i * 26, line, T_FOOTNOTE, false, INK);
  }
}


// ---------------------------------------------------------------------------
// 兼容旧调用
// ---------------------------------------------------------------------------
void card(Renderer *r, int x, int y, int w, int h, int radius)
{
  outline(r, x, y, w, h, radius, HAIR);
}

void progress(Renderer *r, int x, int y, int w, int h, int pct)
{
  progress_bar(r, x, y, w, pct, h);
}

void progress(Renderer *r, int x, int y, int w, int h, int pct, uint8_t fg, uint8_t bg)
{
  (void)fg; (void)bg;
  progress_bar(r, x, y, w, pct, h);
}

void progress_blocks(Renderer *r, int x, int y, int w, int h, int pct, int segments)
{
  (void)segments;
  progress_bar(r, x, y, w, pct, h);
}

void panel(Renderer *r, int x, int y, int w, int h, int radius, uint8_t color)
{
  fill(r, x, y, w, h, radius, color);
}

void rule_full(Renderer *r, int x, int y, int w, uint8_t color)
{
  if (w <= 4) return;
  ui_rule_bar(r, x + 2, y, w - 4, color);
}

void progress_bar(Renderer *r, int x, int y, int w, int pct, int h, uint8_t track, uint8_t fillc)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  if (h < 6) h = 6;
  const int rad = h / 2;
  /* 白底轨道 + 描边，再在内部画墨色填充（描边函数会刷白内腔，须先描边后填充） */
  fill(r, x, y, w, h, rad, PAPER);
  if (h >= 12)
  {
    ui_round_stroke(r, x, y, w, h, rad, 2, G_RULE);
    const int fw = (w - 4) * pct / 100;
    if (fw > 0)
    {
      const int ih = h - 4;
      fill(r, x + 2, y + 2, fw < ih ? ih : fw, ih, ih / 2, fillc);
    }
  }
  else
  {
    ui_round_stroke(r, x, y, w, h, rad, 1, G_RULE);
    const int fw = (w - 2) * pct / 100;
    if (fw > 0) fill(r, x + 1, y + 1, fw, h - 2, (h - 2) / 2, fillc);
  }
  (void)track;
}

void trapezoid_rounded(Renderer *r, int cx, int top, int bottom, int half_top, int half_bottom,
                       int radius_top, int radius_bottom, uint8_t color)
{
  if (bottom <= top) return;
  color = snap(color);
  const int h = bottom - top;
  if (radius_top > half_top) radius_top = half_top;
  if (radius_top > h) radius_top = h;
  if (radius_bottom > half_bottom) radius_bottom = half_bottom;
  if (radius_bottom > h) radius_bottom = h;
  /* 逐行扫描：上窄下宽，顶部/底部四角均可圆角 */
  for (int y = top; y < bottom; y++)
  {
    const int dy = y - top;
    const int half = half_top + (half_bottom - half_top) * dy / h;
    int inset = 0;
    if (dy < radius_top)
    {
      const int d = radius_top - dy;
      int ext = (int)sqrtf((float)(radius_top * radius_top - d * d));
      inset = radius_top - ext;
    }
    if (radius_bottom > 0)
    {
      const int db = (bottom - 1) - y;
      if (db < radius_bottom)
      {
        const int d = radius_bottom - db;
        int ext = (int)sqrtf((float)(radius_bottom * radius_bottom - d * d));
        const int ib = radius_bottom - ext;
        if (ib > inset) inset = ib;
      }
    }
    int l = cx - half + inset;
    int w = half * 2 - inset * 2;
    if (w > 0) r->fill_rect(l, y, w, 1, color);
  }
}

void trapezoid(Renderer *r, int cx, int top, int bottom, int half_top, int half_bottom,
               int radius, uint8_t color)
{
  trapezoid_rounded(r, cx, top, bottom, half_top, half_bottom, radius, 0, color);
}

void dot_texture(Renderer *r, int x, int y, int w, int h, int step)
{
  if (step < 8) step = 8;
  const int x0 = x + 8, x1 = x + w - 8;
  const int y0 = y + 8, y1 = y + h - 8;
  for (int gx = x0; gx <= x1; gx += step)
    r->fill_rect(gx, y0, 1, y1 - y0, G_TRACK);
  for (int gy = y0; gy <= y1; gy += step)
    r->fill_rect(x0, gy, x1 - x0, 1, G_TRACK);
  int ix = 0;
  for (int gx = x0; gx <= x1; gx += step, ix++)
  {
    int iy = 0;
    for (int gy = y0; gy <= y1; gy += step, iy++)
    {
      if ((ix * 3 + iy * 2) % 7 == 0)
        r->fill_circle(gx, gy, 2, G_RULE);
      else if ((ix + iy) % 2 == 0)
        r->fill_circle(gx, gy, 1, G_TRACK);
    }
  }
}

void battery_pill(Renderer *r, int right_x, int cy, int pct, bool charging)
{
  /* iOS 电池图标：48x24 圆角外壳 + 正极凸起；内芯四周统一留 6px（含描边后 4px 视觉间隙） */
  const int w = 48, h = 24, rad = 7;
  const int x = right_x - w - 5, y = cy - h / 2;
  fill(r, x, y, w, h, rad, PAPER);
  outline(r, x, y, w, h, rad, HAIR);
  fill(r, x + w + 1, cy - 4, 4, 8, 2, INK);
  const int p = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
  const int iw = w - 12, fw = iw * p / 100;
  if (fw > 0) fill(r, x + 6, y + 6, fw < 6 ? 6 : fw, h - 12, 3, INK);
  if (charging)
  {
    const int cx = x + w / 2;
    stroke_line(r, cx + 2, cy - 5, cx - 3, cy + 1, 2, PAPER);
    stroke_line(r, cx - 3, cy + 1, cx + 1, cy, 2, PAPER);
    stroke_line(r, cx + 1, cy, cx - 2, cy + 5, 2, PAPER);
  }
}
}
