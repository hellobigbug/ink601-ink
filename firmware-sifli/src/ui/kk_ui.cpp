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
uint8_t G_CARD = 255;   /* 卡片 = 纸白；页面底色由 pageBg() 提供 */
uint8_t G_ACCENT = 0;
uint8_t G_MUTE = 0;
uint8_t G_SUB = 0;
uint8_t G_RULE = 187;
uint8_t G_TRACK = 187;
uint8_t SUBTLE = 0;
uint8_t MID = 0;
uint8_t GHOST = 0;
uint8_t TRACK = 187;
uint8_t CARD = 150;

static bool g_bw = false;
/* 灰阶主题已经删掉：界面固定纯黑白（白页面 + 白卡片黑描边）。
 * 主题相关的分支全部走纯黑白一侧，保留函数是为了让各处取色不用改。 */
uint8_t pageBg() { return PAPER; }

void page_background(Renderer *r)
{
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  r->fill_rect(0, 0, W, H, pageBg());
}

void setTheme(int theme)
{
  (void)theme;   /* 灰阶主题已删除，忽略传入值 */
  G_CARD = 255;
  G_ACCENT = 0;
  G_RULE = 0;
  G_TRACK = 255;
  G_MUTE = 0;
  G_SUB = 0;
  SUBTLE = G_SUB;
  MID = G_MUTE;
  GHOST = G_SUB;
  TRACK = G_TRACK;
  CARD = G_CARD;
}
int theme() { return 1; }
bool themeBw() { return true; }
void set_bw(bool on) { g_bw = on; epd_font_ft_set_bw(on ? 1 : 0); }
bool is_bw() { return g_bw; }
static inline uint8_t snap(uint8_t c)
{
  if (g_bw && c != PAPER) return INK;
  /* 灰阶主题已删除：界面一律纯黑白，界面上不再出现中间灰（照片走渲染器，不经过这里）。 */
  if (c != PAPER && c != INK) return INK;
  return c;
}

/* 字重：标题用最粗档，正文/说明用常规档。以前全局字重固定在最粗，
 * 所有文字一样粗，没有层次。 */
enum { WEIGHT_REG = 1, WEIGHT_BOLD = 2 };
const int SMALL_BOLD_PX = 27;   /* 25/26 小字一律用粗体（规格：小字不用宋体细笔画） */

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
  case IC_BOOKMARK_ADD:   // 书签轮廓里一个加号：添加当前页书签
    L(6, 4, 6, 21); L(18, 4, 18, 21); L(6, 4, 18, 4);
    L(6, 21, 12, 15); L(12, 15, 18, 21);
    L(12, 6.8f, 12, 11.8f); L(9.5f, 9.3f, 14.5f, 9.3f);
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
  case IC_BATTERY:   // 电池：外壳 + 正极 + 一格电量
    L(3, 7, 20, 7); L(20, 7, 20, 17); L(20, 17, 3, 17); L(3, 17, 3, 7);
    R(21, 10, 2, 4, 1);
    R(6, 10, 7, 4, 1);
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
/* 界面文字的最小字号：墨水屏上 22 号以下的宋体笔画不足一个像素，会发糊看不清。
 * 绘制和测宽都经过这里，所以所有更小的字号一律按 22 号显示。 */
const int MIN_TEXT_PX = 22;

/* 字号归一：只保留 22 号下限。v4 字阶令牌化后请求字号即实际字号
 * （旧的 22→24/24→26 放大已移除，否则 T_STATUS=24 会画成 26、字号预览失真）。
 * 绘制、测宽、垂直居中都必须用同一个归一后的字号。 */
static int norm_px(int px)
{
  if (px < MIN_TEXT_PX) return MIN_TEXT_PX;
  return px;
}

static void enter_text(int px, int bold, int *ps, int *pb, int *pl)
{
  px = norm_px(px);
  *ps = epd_font_ft_get_size();
  *pb = epd_font_ft_get_bold();
  *pl = epd_font_ft_get_letter_spacing();
  if (*ps != px) epd_font_ft_set_size(px);
  /* 小字一律加粗：24 号以下的宋体在墨水屏上笔画太细，常规字重看不清。 */
  const int wb = (bold || px < SMALL_BOLD_PX) ? WEIGHT_BOLD : WEIGHT_REG;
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
  epd_font_ft_set_bw(1);
  text(r, x, y_top, s, px, bold, color);
  epd_font_ft_set_bw(0);   /* UI text is anti-aliased again, see font_ft.c glyph_cov(). */
}
void text_crisp_fit(Renderer *r, int x, int y_top, int max_w, const char *s, int px, bool bold,
                    uint8_t color)
{
  if (!s) return;
  if (text_width(r, s, px, bold) <= max_w)
  {
    text_crisp(r, x, y_top, s, px, bold, color);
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
  text_crisp(r, x, y_top, buf, px, bold, color);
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

/* 汉字墨迹的中心大约在字形顶部下方 3/4 字号处（思源宋体 26 号：顶部下 8..31 像素）。
 * 字号必须先归一（22 号下限），否则同一行里请求字号不同的文字基线会错开。 */
static int mid_top(int cy, int px) { return cy - norm_px(px) * 3 / 4; }
void text_mid(Renderer *r, int x, int cy, const char *s, int px, bool bold, uint8_t color)
{
  text(r, x, mid_top(cy, px), s, px, bold, color);
}
void text_mid_c(Renderer *r, int cx, int cy, const char *s, int px, bool bold, uint8_t color)
{
  text_c(r, cx, mid_top(cy, px), s, px, bold, color);
}
void text_mid_r(Renderer *r, int right_x, int cy, const char *s, int px, bool bold, uint8_t color)
{
  text_r(r, right_x, mid_top(cy, px), s, px, bold, color);
}
void text_mid_crisp_c(Renderer *r, int cx, int cy, const char *s, int px, bool bold, uint8_t color)
{
  text_crisp_c(r, cx, mid_top(cy, px), s, px, bold, color);
}

void text_mid_fit(Renderer *r, int x, int cy, int max_w, const char *s, int px, bool bold,
                  uint8_t color)
{
  if (!s || !s[0]) return;
  text_fit(r, x, mid_top(cy, px), max_w, s, px, bold, color);
}

/* 真实小字号：界面文字有 22 号下限（小于 22 一律按 22 画），进度角标这类必须很小的
 * 数字走这里直接设字号，不经过归一。1 位黑白，笔画不会被灰阶抗锯齿吃掉。 */
static void raw_enter(int px, bool bold, int *ps, int *pb, int *pl)
{
  *ps = epd_font_ft_get_size();
  *pb = epd_font_ft_get_bold();
  *pl = epd_font_ft_get_letter_spacing();
  if (*ps != px) epd_font_ft_set_size(px);
  const int wb = bold ? WEIGHT_BOLD : WEIGHT_REG;
  if (*pb != wb) epd_font_ft_set_bold(wb);
  if (*pl != 0) epd_font_ft_set_letter_spacing(0);
}

static void raw_leave(int ps, int pb, int pl)
{
  if (epd_font_ft_get_letter_spacing() != pl) epd_font_ft_set_letter_spacing(pl);
  if (epd_font_ft_get_bold() != pb) epd_font_ft_set_bold(pb);
  if (epd_font_ft_get_size() != ps) epd_font_ft_set_size(ps);
}

int text_raw_width(Renderer *r, const char *s, int px, bool bold)
{
  if (!s || !s[0]) return 0;
  int ps, pb, pl;
  raw_enter(px, bold, &ps, &pb, &pl);
  const int w = r->get_text_width(s, false);
  raw_leave(ps, pb, pl);
  return w;
}

void text_raw_mid_c(Renderer *r, int cx, int cy, const char *s, int px, bool bold, uint8_t color)
{
  if (!s || !s[0]) return;
  int ps, pb, pl;
  raw_enter(px, bold, &ps, &pb, &pl);
  epd_font_ft_set_bw(1);
  color = snap(color);
  r->set_text_fg(color >> 4);
  const int w = r->get_text_width(s, false);
  /* ui_text 的 y_top 落在上升线上，基线在 y_top + ascent。
   * 数字的墨迹高度约 0.7 字号：让墨迹中心正好落在 cy（原来的 3/4 估算是给汉字用的，
   * 数字会明显偏上或偏下）。 */
  const int ascent = epd_font_ft_get_ascent();
  /* 实测（真机帧缓冲量出来的）：按 0.7 字号估墨迹高度时，数字比目标中心高 1.5 像素，
   * 这里按字号把这个偏差补回来（19 号补 2 像素，14 号补 1 像素）。 */
  const int fix = (px * 8 + 50) / 100;
  const int top = cy - ascent + (px * 7 / 20) + fix;
  ui_text(r, cx - w / 2, top, s, false);
  r->set_text_fg(0);
  epd_font_ft_set_bw(0);
  raw_leave(ps, pb, pl);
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
  (void)radius;   /* v4：无圆角，一律方角 */
  if (color == G_CARD)
  {
    /* v4：面板只是纸白底，不描边、不成卡片；层次交给分隔线 */
    r->fill_rect(x, y, w, h, PAPER);
    return;
  }
  r->fill_rect(x, y, w, h, snap(color));
}

void outline(Renderer *r, int x, int y, int w, int h, int radius, int thick)
{
  (void)radius;   /* v4：方框描边 */
  r->fill_rect(x, y, w, thick, INK);
  r->fill_rect(x, y + h - thick, w, thick, INK);
  r->fill_rect(x, y, thick, h, INK);
  r->fill_rect(x + w - thick, y, thick, h, INK);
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
  (void)diameter; (void)framed;   /* v4：只画图标，不画圆圈底 */
  icon(r, ic, cx, cy, icon_size, INK);
}

void rule_main(Renderer *r, int x, int y, int w)
{
  if (w > 0) r->fill_rect(x, y, w, RULE_MAIN, INK);
}

void rule_row(Renderer *r, int x, int y, int w)
{
  if (w > 0) r->fill_rect(x, y, w, RULE_ROW, INK);
}

void separator(Renderer *r, int x, int y, int w, int inset_left, int inset_right)
{
  (void)inset_left; (void)inset_right;   /* v4：分隔线贯通内容宽，不缩进 */
  rule_row(r, x, y, w);
}

void rule(Renderer *r, int y)
{
  rule_main(r, MARGIN, y, CONTENT_W);
}

// ---------------------------------------------------------------------------
// 控件
// ---------------------------------------------------------------------------
void toggle(Renderer *r, int right_x, int cy, bool on)
{
  /* v4：开关是文字，不是胶囊。开 = 加粗「开」，关 = 常规「关」。
   * 整行可点由调用方注册，文字本身不单独占热区。 */
  text_mid_r(r, right_x, cy, on ? "开" : "关", T_BODY, on, INK);
}

void segmented(Renderer *r, int x, int y, int w, int h, const char **labels, int n, int sel,
               int id_base)
{
  if (n <= 0) return;
  /* v4：文字标签。选中 = 加粗 + 5px 下划线，底部一条 2px 分隔线贯通。 */
  const int cell = w / n;
  r->fill_rect(x, y + h - HAIR, w, HAIR, INK);
  for (int i = 0; i < n; i++)
  {
    const int cx = x + cell * i + cell / 2;
    const bool on = (i == sel);
    text_mid_c(r, cx, y + h / 2 - 4, labels[i], T_BODY, on, INK);
    if (on)
    {
      const int tw = text_width(r, labels[i], T_BODY, true);
      r->fill_rect(cx - tw / 2, y + h - SEL_UNDER, tw, SEL_UNDER, INK);
    }
    g_ui_controls.add(x + cell * i, y, cell, h, id_base + i, UI_CTL_TAP);
  }
}

void slider(Renderer *r, int x, int cy, int w, int value, int id)
{
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  const int kx = x + w * value / 100;
  /* v4：2px 轨道 + 已选段 5px + 方形滑块 */
  r->fill_rect(x, cy - 1, w, HAIR, INK);
  if (kx > x) r->fill_rect(x, cy - 2, kx - x, 5, INK);
  r->fill_rect(kx - 8, cy - 16, 16, 32, INK);
  /* 脏区覆盖整条轨道+滑块；同行数值/联动选中态若在区外，调用方需
   * 自行 markDirtyRegion 扩区（并集）或不用局部刷新。 */
  g_ui_controls.add_region(x - 24, cy - 44, w + 48, 88, id, UI_CTL_DRAG,
                           x - 16, cy - 24, w + 32, 48);
}

/* 档位条两端按钮占用：按钮 + 间距 */
static const int LEVEL_PAD = LEVEL_BTN + 12;

void level_bar(Renderer *r, int x, int cy, int w, int value, int minus_id, int plus_id,
               int bar_id, uint8_t track)
{
  (void)track;
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  /* v4：− 档位条 ＋，不画方块；热区 72px */
  const int hit = 72;
  const int mx = x + hit / 2, px = x + w - hit / 2;
  icon(r, IC_MINUS, mx, cy, 24, INK);
  icon(r, IC_PLUS, px, cy, 24, INK);
  /* 脏区覆盖整条档位条（含两端按钮）；同行百分比在区外时调用方扩区。 */
  g_ui_controls.add_region(mx - hit / 2, cy - hit / 2, hit, hit, minus_id, UI_CTL_TAP,
                           x, cy - 40, w, 80);
  g_ui_controls.add_region(px - hit / 2, cy - hit / 2, hit, hit, plus_id, UI_CTL_TAP,
                           x, cy - 40, w, 80);
  const int bx0 = x + hit + 12;
  const int bw = w - 2 * (hit + 12);
  if (bw > 0)
  {
    r->fill_rect(bx0, cy - 1, bw, HAIR, INK);
    const int fw = bw * value / 100;
    if (fw > 0) r->fill_rect(bx0, cy - 4, fw, 8, INK);
    g_ui_controls.add_region(bx0, cy - 36, bw, 72, bar_id, UI_CTL_TAP,
                             x, cy - 40, w, 80);
  }
}

int level_bar_value_at(int x, int w, int px)
{
  const int bx0 = x + 72 + 12;
  const int bw = w - 2 * (72 + 12);
  if (bw <= 0 || px < bx0 || px >= bx0 + bw) return -1;
  int v = (px - bx0) * 100 / bw;
  if (v < 1) v = 1;
  if (v > 100) v = 100;
  return v;
}

void stepper(Renderer *r, int right_x, int cy, const char *value, int minus_id, int plus_id)
{
  /* v4：− 数值 ＋，不画方块。两侧热区各 72px 宽、72px 高。 */
  const int hit = 72, gap = 84;
  const int px = right_x - hit / 2, mx = px - gap - hit / 2;
  icon(r, IC_MINUS, mx, cy, 24, INK);
  icon(r, IC_PLUS, px, cy, 24, INK);
  text_mid_c(r, (mx + px) / 2, cy, value, T_HEADLINE, true, INK);
  /* 脏区覆盖 −/数值/＋ 全宽（数值变化在两按钮之间）。 */
  g_ui_controls.add_region(mx - hit / 2, cy - hit / 2, hit, hit, minus_id, UI_CTL_TAP,
                           mx - hit / 2, cy - 40, right_x - (mx - hit / 2), 80);
  g_ui_controls.add_region(px - hit / 2, cy - hit / 2, hit, hit, plus_id, UI_CTL_TAP,
                           mx - hit / 2, cy - 40, right_x - (mx - hit / 2), 80);
}

void button(Renderer *r, int x, int y, int w, int h, const char *label, bool filled)
{
  /* v4：主按钮黑底白字方框，次按钮 3px 黑框白底；不用胶囊。 */
  if (filled)
  {
    r->fill_rect(x, y, w, h, INK);
    text_mid_crisp_c(r, x + w / 2, y + h / 2, label, T_HEADLINE, true, PAPER);
  }
  else
  {
    r->fill_rect(x, y, w, h, PAPER);
    outline(r, x, y, w, h, 0, STROKE);
    text_mid_c(r, x + w / 2, y + h / 2, label, T_HEADLINE, true, INK);
  }
}

void action_item(Renderer *r, int x, int y, int w, int h, Icon ic, const char *label, int id)
{
  /* Keep the visible command and its hit area tied to the same cell bounds. */
  const int cx = x + w / 2;
  const int cy = y + h / 2;
  icon(r, ic, cx, cy - 20, 34, INK);
  text_mid_c(r, cx, cy + 31, label, T_SUBHEAD, true, INK);
  g_ui_controls.add(x, y, w, h, id, UI_CTL_TAP);
}

void page_dots(Renderer *r, int cy, int count, int current, int id_base)
{
  if (count <= 1) return;
  const int d = 12, gap = 10, max_dots = 9;
  int first = current - max_dots / 2;
  if (first < 0) first = 0;
  /* 页数少于 max_dots 时别把窗口推到负数：否则会画出一堆不存在的页码圆点 */
  if (first + max_dots > count) first = count - max_dots;
  if (first < 0) first = 0;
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
    /* id_base < 0 = 纯指示，不注册热区：圆点不是按钮，注册了只会和页面自己的控件 id 撞号 */
    if (id_base >= 0) g_ui_controls.add(cx - 22, cy - 22, 44, 44, id_base + k, UI_CTL_TAP);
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
  /* v4：‹ + 46 号粗体标题，左缘与页面边距对齐，共用中心 cy=90 */
  icon(r, IC_CHEVRON_L, MARGIN + 12, 90, 28, INK);
  text_mid(r, MARGIN + 40, 90, title, T_LARGETITLE, true, INK);
  if (back_id) g_ui_controls.add(0, 44, 200, 76, back_id, UI_CTL_TAP);
}

void group_header(Renderer *r, int y, const char *title)
{
  if (!title || !title[0]) return;
  text(r, MARGIN, y, title, T_FOOTNOTE, false, INK);
}

int full_page_header(Renderer *r, const char *title, int back_id, const char *subtitle)
{
  nav_bar(r, title, back_id);
  if (subtitle && subtitle[0])
    text_fit(r, MARGIN, 122, CONTENT_W, subtitle, T_NOTE, false, INK);
  rule_main(r, MARGIN, FULL_PAGE_TOP, CONTENT_W);
  return FULL_PAGE_TOP;
}

void full_page_action(Renderer *r, int y, const char *label, int id, bool chevron,
                      bool filled, bool divider)
{
  const int cy = y + ROW_H / 2;
  if (filled)
  {
    fill(r, MARGIN, y, CONTENT_W, ROW_H, 0, INK);
    text_crisp(r, MARGIN + 28, y + (ROW_H - T_ROW) / 2, label, T_ROW, true, PAPER);
    if (chevron) icon(r, IC_CHEVRON_R, LIST_RIGHT - 28, cy, CHEVRON_SIZE, PAPER);
  }
  else
  {
    text_mid_fit(r, MARGIN, cy, CONTENT_W - (chevron ? 56 : 0), label, T_ROW, true, INK);
    if (chevron) icon(r, IC_CHEVRON_R, LIST_RIGHT - 4, cy, CHEVRON_SIZE, INK);
    if (divider) rule_row(r, MARGIN, y + ROW_H - HAIR, CONTENT_W);
  }
  g_ui_controls.add(MARGIN, y, CONTENT_W, ROW_H, id, UI_CTL_TAP);
}

void full_page_choice(Renderer *r, int y, const char *label, const char *desc,
                      bool selected, int id, bool divider)
{
  const int cy = y + ROW_H / 2;
  const int tx = MARGIN + 28;   /* 全部行同缩进，左竖线出现时文字不移位 */
  if (selected) r->fill_rect(MARGIN, y + 10, SEL_BAR, ROW_H - 20, INK);
  if (desc && desc[0])
  {
    text_mid_fit(r, tx, cy - 18, CONTENT_W - 28 - 56, label, T_ROW, selected, INK);
    text_mid_fit(r, tx, cy + 20, CONTENT_W - 28 - 56, desc, T_NOTE, false, INK);
  }
  else
  {
    text_mid_fit(r, tx, cy, CONTENT_W - 28 - 56, label, T_ROW, selected, INK);
  }
  if (selected) icon(r, IC_CHECK, LIST_RIGHT - 28, cy, 28, INK);
  if (divider) rule_row(r, MARGIN, y + ROW_H - HAIR, CONTENT_W);
  g_ui_controls.add(MARGIN, y, CONTENT_W, ROW_H, id, UI_CTL_TAP);
}

void full_page_field(Renderer *r, int y, const char *label, const char *value, bool divider)
{
  const int cy = y + ROW_H / 2;
  text_mid(r, MARGIN, cy, label, T_NOTE, false, INK);
  text_mid_fit(r, MARGIN + 156, cy, LIST_RIGHT - (MARGIN + 156), value, T_VALUE, true, INK);
  if (divider) rule_row(r, MARGIN, y + ROW_H - HAIR, CONTENT_W);
}

void undo_bar(Renderer *r, int y, int undo_id, bool only_latest)
{
  fill(r, 0, y, W, ROW_H, 0, PAPER);
  rule_main(r, MARGIN, y, CONTENT_W);
  const int cy = y + ROW_H / 2;
  text_mid_fit(r, MARGIN, cy, CONTENT_W - 200,
               only_latest ? "已删除，仅可撤销最近一条" : "已删除",
               only_latest ? T_ROW_DENSE : T_ROW, false, INK);
  text_mid_r(r, LIST_RIGHT, cy, "撤销", T_ROW, true, INK);
  const int uw = text_width(r, "撤销", T_ROW, true);
  r->fill_rect(LIST_RIGHT - uw, cy + 22, uw, SEL_UNDER, INK);
  g_ui_controls.add(LIST_RIGHT - 200, y, 200, ROW_H, undo_id, UI_CTL_TAP);
}

void group_footer(Renderer *r, int y, const char *text)
{
  if (!text || !text[0]) return;
  int starts[4], lens[4];
  char line[192];
  int n = wrap_lines(r, text, CONTENT_W, T_FOOTNOTE, false, starts, 3, lens);
  for (int i = 0; i < n; i++)
  {
    int len = lens[i];
    if (len >= (int)sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, text + starts[i], len);
    line[len] = 0;
    Kk::text(r, MARGIN, y + i * 34, line, T_FOOTNOTE, false, INK);   /* 25 号说明行距 34 */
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
  (void)color;   /* 分隔线颜色统一纯黑，旧灰阶参数忽略 */
  rule_row(r, x, y, w);
}

void progress_bar(Renderer *r, int x, int y, int w, int pct, int h, uint8_t track, uint8_t fillc)
{
  (void)h; (void)track;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  /* v4：5px 方条。轨道用 2px 底线表示总量，填充段 5px 黑。 */
  r->fill_rect(x, y + 3, w, HAIR, INK);
  const int fw = w * pct / 100;
  if (fw > 0) r->fill_rect(x, y, fw, 5, snap(fillc));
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
  /* 瘦身版电池图标：42x18 圆角外壳 + 正极凸起；内芯四周留 5px */
  const int w = 40, h = 18, rad = 5;
  const int x = right_x - w - 4, y = cy - h / 2;
  outline(r, x, y, w, h, rad, HAIR);
  fill(r, x + w + 1, cy - 3, 4, 6, 2, INK);
  const int p = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
  const int iw = w - 10, fw = iw * p / 100;
  if (fw > 0) fill(r, x + 5, y + 5, fw < 5 ? 5 : fw, h - 10, 2, INK);
  if (charging)
  {
    const int cx = x + w / 2;
    stroke_line(r, cx + 2, cy - 4, cx - 2, cy + 1, 2, PAPER);
    stroke_line(r, cx - 2, cy + 1, cx + 1, cy, 2, PAPER);
    stroke_line(r, cx + 1, cy, cx - 1, cy + 4, 2, PAPER);
  }
}
}
