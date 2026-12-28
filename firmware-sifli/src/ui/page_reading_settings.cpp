#include "page_reading_settings.h"

#include <rtthread.h>
#include <stdio.h>
#include <string.h>

#include "reading_settings.h"
#include "page_reader.h"
#include "Renderer/Renderer.h"
#include "ui_board.h"
#include "ui_settings.h"
#include "font_manager.h"
#include "epub_screen.h"
#include "kk_ui.h"
#include "ui_choice_page.h"

extern "C" {
#include "ttf_font.h"
}

namespace
{
const int ID_EXIT = 540;
const int ID_FONT = 541;
const int ID_SIZE_MINUS = 542, ID_SIZE_PLUS = 543;
const int ID_SPACING_MINUS = 544, ID_SPACING_PLUS = 545;
const int ID_MARGIN_MINUS = 546, ID_MARGIN_PLUS = 547;
const int ID_FONT_ITEM_BASE = 580;
const int ID_TAB_BASE = 600;
const int ID_LETTER_MINUS = 650, ID_LETTER_PLUS = 651;
const int ID_PARA_MINUS = 652, ID_PARA_PLUS = 653;
const int ID_IMAGES = 654, ID_IMMERSIVE = 655;
const int ID_AUTO_TURN = 656;
const int ID_TURN_MINUS = 657, ID_TURN_PLUS = 658;
const int ID_FINE_MINUS = 663, ID_FINE_PLUS = 664;
const int ID_AA = 665;
const int ID_ORIGINAL = 668;
const int ID_CONFIRM = 669;
const int ID_CANCEL = 670;
const int ID_MT_MINUS = 671, ID_MT_PLUS = 672;
const int ID_MB_MINUS = 673, ID_MB_PLUS = 674;
const int ID_ML_MINUS = 675, ID_ML_PLUS = 676;
const int ID_MR_MINUS = 677, ID_MR_PLUS = 678;
const int ID_FLIP_LEFT_NEXT = 679;
const int ID_VERT_SWIPE_PAGE = 680;
const int ID_LONG_PRESS_MENU = 681;
const int ID_HEADING_ALIGN_BASE = 682;   /* 682..684 标题对齐 左/中/右 */
const int ID_INDENT_ADJ_MINUS = 685, ID_INDENT_ADJ_PLUS = 686;
const int ID_EQUAL_MARGIN = 687;
const int ID_RIPPLE_EVERY = 688;
const int ID_CATEGORY_BASE = 690;
const int ID_OVERVIEW = 694;
const int ID_BOLD_CHOICE = 720;
const int ID_EDGE_CHOICE = 721;
const int ID_PAGE_WIPE_CHOICE = 722;
const int ID_READING_LINE_CHOICE = 723;

const int M = Kk::LIST_MARGIN;
const int CW = Kk::W - 2 * M;
const int FONT_ROWS = 6;
const int TAB_Y = 120;

const char *kBoldNames[3] = {"细", "中", "粗"};
const char *kEdgeNames[3] = {"浓墨", "标准", "锐利"};
const char *kLineNames[3] = {"无", "虚线", "点线"};
const UiChoiceOption kBoldOptions[] = {
    {"细", nullptr}, {"中", nullptr}, {"粗", nullptr}};
const UiChoiceOption kEdgeOptions[] = {
    {"浓墨", nullptr}, {"标准", nullptr}, {"锐利", nullptr}};
const UiChoiceOption kReadingLineOptions[] = {
    {"无", nullptr}, {"虚线", nullptr}, {"点线", nullptr}};
const int kPageWipeValues[] = {1, 5, 10, 20, 30, 0};
const UiChoiceOption kPageWipeOptions[] = {
    {"每 1 页", nullptr}, {"每 5 页", nullptr}, {"每 10 页", nullptr}, {"每 20 页", nullptr},
    {"每 30 页", nullptr}, {"永不", nullptr}};

void apply_bold_choice(int pick) { reading_settings_set_bold(pick); }
void apply_edge_choice(int pick) { reading_settings_set_edge(pick); }
void apply_reading_line_choice(int pick) { reading_settings_set_reading_line(pick); }

int page_wipe_choice_index(void)
{
  const int current = ui_settings().page_wipe;
  for (int i = 0; i < (int)(sizeof(kPageWipeValues) / sizeof(kPageWipeValues[0])); ++i)
    if (kPageWipeValues[i] == current) return i;
  return 5;
}

void apply_page_wipe_choice(int pick)
{
  const int count = (int)(sizeof(kPageWipeValues) / sizeof(kPageWipeValues[0]));
  if (pick < 0 || pick >= count) return;
  ui_settings().page_wipe = kPageWipeValues[pick];
}
const char *kPreviewLines[5] = {
    "山间的雨停了，陈平安收起伞，",
    "站在石阶上远望，云慢慢退开，",
    "露出一线淡淡的日光。",
    "他忽然想起先生说过的话：",
    "道理不在书上，在走过的路里。",
};

void draw_rule(Renderer *r, int y)
{
  Kk::rule_full(r, M, y, CW, Kk::G_RULE);
}

/* 设置行：左边 22 号粗体标题，右边是控件；不再放说明小字（与阅读菜单里的行一致） */
void draw_step_row(Renderer *r, int ry, int rh, const char *label, const char *hint,
                   const char *value, int minus_id, int plus_id)
{
  (void)hint;
  const int cy = ry + rh / 2;
  Kk::text_mid(r, M + 40, cy, label, 22, true, Kk::INK);
  Kk::stepper(r, M + CW - 40, cy, value ? value : "", minus_id, plus_id);
  draw_rule(r, ry + rh - 1);
}

void draw_toggle_row(Renderer *r, int ry, int rh, const char *label, const char *hint,
                     bool on, int id, bool rule)
{
  (void)hint;
  const int cy = ry + rh / 2;
  Kk::text_mid(r, M + 40, cy, label, 22, true, Kk::INK);
  Kk::toggle(r, M + CW - 40, cy, on);
  if (id) g_ui_controls.add(M, ry, CW, rh, id, UI_CTL_TAP);
  if (rule) draw_rule(r, ry + rh - 1);
}

/* 有限选项行：整行只打开选择弹窗，不在行内循环切换。 */
void draw_choice_row(Renderer *r, int ry, int rh, const char *label, const char *value,
                     int id, bool rule)
{
  const int cy = ry + rh / 2;
  Kk::text_mid(r, M + 40, cy, label, 22, true, Kk::INK);
  Kk::text_mid_r(r, M + CW - 68, cy, value ? value : "", 22, false, Kk::G_MUTE);
  Kk::icon(r, Kk::IC_CHEVRON_R, M + CW - 38, cy, Kk::CHEVRON_SIZE, Kk::INK);
  g_ui_controls.add(M, ry, CW, rh, id, UI_CTL_TAP);
  if (rule) draw_rule(r, ry + rh - 1);
}

static int preview_utf8_len(unsigned char c)
{
  if ((c & 0xE0) == 0xC0) return 2;
  if ((c & 0xF0) == 0xE0) return 3;
  if ((c & 0xF8) == 0xF0) return 4;
  return 1;
}

static int preview_line_width(Renderer *r, const char *s, int px, bool bold, int tracking)
{
  int w = 0;
  bool first = true;
  while (*s)
  {
    int len = preview_utf8_len((unsigned char)*s);
    char ch[5] = {0};
    memcpy(ch, s, len);
    int cw = Kk::text_width(r, ch, px, bold);
    if (!first) w += tracking;
    w += cw;
    first = false;
    s += len;
  }
  return w;
}

static void preview_draw_tracked(Renderer *r, int x, int y, const char *s, int px, bool bold,
                                 int tracking, uint8_t color)
{
  while (*s)
  {
    int len = preview_utf8_len((unsigned char)*s);
    char ch[5] = {0};
    memcpy(ch, s, len);
    int cw = Kk::text_width(r, ch, px, bold);
    Kk::text(r, x, y, ch, px, bold, color);
    x += cw + tracking;
    s += len;
  }
}

/* Closing punctuation must not start a line (same rule as the reader layout, book_layout.c). */
static bool preview_no_line_start(const char *s)
{
  const unsigned char *u = (const unsigned char *)s;
  if (u[0] < 0x80)
    return strchr(",.!?:;)%)]}", u[0]) != NULL && u[0] != 0;
  if (u[0] == 0xEF && u[1] == 0xBC &&
      (u[2] == 0x8C || u[2] == 0x81 || u[2] == 0x89 || u[2] == 0x9A || u[2] == 0x9B || u[2] == 0x9D))
    return true;   /* ，！）：；」 */
  if (u[0] == 0xE3 && u[1] == 0x80 && (u[2] == 0x82 || u[2] == 0x8D || u[2] == 0x8F))
    return true;   /* 。」』 */
  if (u[0] == 0xE2 && u[1] == 0x80 && (u[2] == 0x9D || u[2] == 0x99 || u[2] == 0xA6))
    return true;   /* ” ’ … */
  return false;
}

/* 按预览宽度折行绘制一段文字，返回下一行 y；底部超出即停止 */
static int preview_draw_para(Renderer *r, const char *s, int x, int max_w, int y, int px,
                             bool bold, int tracking, int pitch, int bottom, uint8_t color)
{
  char line[200];
  int n = 0, lw = 0;
  while (*s)
  {
    if (y + px > bottom) return y;
    int len = preview_utf8_len((unsigned char)*s);
    if (len < 1) len = 1;
    char ch[5] = {0};
    memcpy(ch, s, len);
    int cw = Kk::text_width(r, ch, px, bold);
    int add = (n == 0) ? cw : cw + tracking;
    if (n > 0 && lw + add > max_w && !preview_no_line_start(s))
    {
      line[n] = 0;
      preview_draw_tracked(r, x, y, line, px, bold, tracking, color);
      y += pitch;
      n = 0;
      lw = 0;
      add = cw;
      if (y + px > bottom) return y;
    }
    if (n + len < (int)sizeof(line) - 1)
    {
      memcpy(line + n, s, len);
      n += len;
      line[n] = 0;
    }
    lw += add;
    s += len;
  }
  if (n > 0)
  {
    preview_draw_tracked(r, x, y, line, px, bold, tracking, color);
    y += pitch;
  }
  return y;
}

struct PreviewTtfCtx
{
  uint8_t *fb;
  int x, y, max_w, bottom, px;
  int tracking, pitch, para_gap;
  const char *p1, *p2;
};

static int preview_ttf_draw_para(const PreviewTtfCtx *c, const char *s, int y)
{
  char line[200];
  int n = 0, lw = 0;
  const int asc = ttf_ascender_px(c->px);
  while (*s)
  {
    if (y + c->px > c->bottom) return y;
    int len = preview_utf8_len((unsigned char)*s);
    if (len < 1) len = 1;
    char ch[5] = {0};
    memcpy(ch, s, len);
    int cw = ttf_text_width_px(c->px, ch);
    int add = (n == 0) ? cw : cw + c->tracking;
    if (n > 0 && lw + add > c->max_w && !preview_no_line_start(s))
    {
      line[n] = 0;
      ttf_draw_text_px_spaced(c->fb, c->x, y + asc, c->px, line, c->tracking, 0, 15);
      y += c->pitch;
      n = 0;
      lw = 0;
      add = cw;
      if (y + c->px > c->bottom) return y;
    }
    if (n + len < (int)sizeof(line) - 1)
    {
      memcpy(line + n, s, len);
      n += len;
      line[n] = 0;
    }
    lw += add;
    s += len;
  }
  if (n > 0)
  {
    ttf_draw_text_px_spaced(c->fb, c->x, y + asc, c->px, line, c->tracking, 0, 15);
    y += c->pitch;
  }
  return y;
}

static bool preview_ttf_draw(void *context)
{
  const PreviewTtfCtx *c = (const PreviewTtfCtx *)context;
  if (!c || !c->fb) return false;
  const int bold = reading_settings_get_bold();
  const int bi = bold < 0 ? 0 : bold > 2 ? 2 : bold;
  static const int weights[3] = {400, 500, 650};
  static const int strokes[3] = {0, 4, 8};
  ttf_set_weight(weights[bi]);
  ttf_set_stroke_adjust_fine(strokes[bi] + reading_settings_get_stroke_fine());
  ttf_aa_tune_set_cover_gamma(reading_settings_get_edge_gamma());
  ttf_set_antialias(true);
  int y = preview_ttf_draw_para(c, c->p1, c->y);
  y += c->para_gap;
  if (y + c->px <= c->bottom) preview_ttf_draw_para(c, c->p2, y);
  return true;
}

void draw_preview(Renderer *r, int py = 626, int ph = 232)
{
  Kk::panel(r, M, py, CW, ph, 30, Kk::G_CARD);
  const int size = reading_settings_get_size();
  char head[96], info[128];
  if (reading_settings_get_original_style())
    rt_snprintf(head, sizeof(head), "预览 · 原书样式 · %s %dpx",
               reading_settings_get_font_name(), size);
  else
    rt_snprintf(head, sizeof(head), "预览 · %s · %dpx", reading_settings_get_font_name(), size);
  Kk::text_fit(r, M + 40, py + 18, 300, head, 20, true, Kk::G_SUB);
  rt_snprintf(info, sizeof(info), "边距 上%d 下%d 左%d 右%d",
              reading_settings_get_margin_top(), reading_settings_get_margin_bottom(),
              reading_settings_get_margin_left(), reading_settings_get_margin_right());
  Kk::text_r(r, M + CW - 40, py + 20, info, 20, false, Kk::G_SUB);

  /* 预览区按当前字号/字重/行距/字距/段距/四边距实时重排绘制 */
  int px = size * 3 / 4;
  if (px < 16) px = 16;
  if (px > 30) px = 30;
  /* The preview is drawn smaller than the real page; say so instead of implying 1:1. */
  if (px != size) rt_snprintf(head + strlen(head), sizeof(head) - strlen(head) - 1, "（缩小显示）");
  const bool bold = reading_settings_get_bold() >= 1;
  int pitch = px * reading_settings_get_spacing() / 10;
  if (pitch < px + 2) pitch = px + 2;
  const int tracking = reading_settings_get_letter();
  const int para_gap = pitch * reading_settings_get_para() / 100;

  /* 左右边距按预览宽度等比例缩进，上下边距按预览高度缩进 */
  const int inner_x = M + 40, inner_w = CW - 80;
  const int inset_l = reading_settings_get_margin_left() * inner_w / 758;
  const int inset_r = reading_settings_get_margin_right() * inner_w / 758;
  const int area_x = inner_x + inset_l;
  int area_w = inner_w - inset_l - inset_r;
  if (area_w < 140) area_w = 140;
  const int bottom_limit = py + ph - 8;
  int area_y = py + 58 + reading_settings_get_margin_top() * 3 / 10;
  int area_bottom = bottom_limit - reading_settings_get_margin_bottom() * 3 / 10;
  if (area_bottom < area_y + px) area_bottom = area_y + px;

  const char *p1 = "山间的雨停了，陈平安收起伞，站在石阶上远望，云慢慢退开，露出一线淡淡的日光。";
  const char *p2 = "他忽然想起先生说过的话：道理不在书上，在走过的路里。";

  /* 预览使用阅读页同一个 TTF 引擎与当前选中的字体，而不是界面内置字体。 */
  const char *wanted = font_manager_get_path(reading_settings_get_font_index());
  if (!wanted) wanted = "";
  const char *path = wanted[0] ? wanted : TTF_FONT_BUILTIN;
  uint8_t *fb = r->raw_framebuffer();
  PreviewTtfCtx ctx = {fb, area_x, area_y, area_w, area_bottom, px,
                       tracking, pitch, para_gap, p1, p2};
  if (fb && ttf_font_draw_with_path(path, preview_ttf_draw, &ctx)) return;

  /* 字体无法加载时退回内置界面字体绘制。 */
  int y = preview_draw_para(r, p1, area_x, area_w, area_y, px, bold, tracking, pitch,
                            area_bottom, Kk::G_MUTE);
  y += para_gap;
  if (y + px <= area_bottom)
    preview_draw_para(r, p2, area_x, area_w, y, px, bold, tracking, pitch, area_bottom,
                      Kk::G_MUTE);
}

void draw_confirm_bar(Renderer *r)
{
  /* 取消 / 确定同尺寸同圆角（原来取消 30、确定 16） */
  const int bw = (CW - 24) / 2;
  Kk::fill(r, M, 918, bw, 64, Kk::R_CONTROL, Kk::G_CARD);
  Kk::text_c(r, M + bw / 2, 939, "取消", 22, true, Kk::INK);
  Kk::fill(r, M + bw + 24, 918, bw, 64, Kk::R_CONTROL, Kk::G_ACCENT);
  Kk::text_crisp_c(r, M + bw + 24 + bw / 2, 939, "确定", 22, true, Kk::PAPER);
  g_ui_controls.add(M, 918, bw, 64, ID_CANCEL, UI_CTL_TAP);
  g_ui_controls.add(M + bw + 24, 918, bw, 64, ID_CONFIRM, UI_CTL_TAP);
}

void draw_category_card(Renderer *r, int x, int y, int w, int h, Kk::Icon icon,
                        const char *title, const char *line1, const char *line2, int id)
{
  Kk::panel(r, x, y, w, h, 28, Kk::G_CARD);
  Kk::icon_tile(r, x + 20, y + 24, icon, 54);
  Kk::text_fit(r, x + 88, y + 36, w - 112, title, 26, true, Kk::INK);
  Kk::text_fit(r, x + 24, y + 112, w - 48, line1, 20, false, Kk::G_SUB);
  Kk::text_fit(r, x + 24, y + 144, w - 48, line2, 20, false, Kk::G_SUB);
  Kk::rule_full(r, x + 20, y + h - 58, w - 40, Kk::G_RULE);
  /* “打开”和箭头共用一条中心线（原来箭头比文字高 6 像素） */
  const int open_cy = y + h - 26;
  Kk::text_mid(r, x + 24, open_cy, "打开", 20, true, Kk::INK);
  Kk::icon(r, Kk::IC_CHEVRON_R, x + w - 34, open_cy, Kk::CHEVRON_SIZE, Kk::INK);
  /* The drawn card and its complete touch area share this exact rectangle. */
  g_ui_controls.add(x, y, w, h, id, UI_CTL_TAP);
}

void draw_settings_overview(Renderer *r)
{
  Kk::nav_bar(r, "阅读设置", ID_EXIT);
  Kk::text(r, M, 132, "选择要调整的部分", 20, false, Kk::G_SUB);

  const int gap = 20;
  const int w = (CW - gap) / 2;
  const int h = 244;
  const int x0 = M;
  const int x1 = M + w + gap;
  const int y0 = 170;
  const int y1 = y0 + h + 20;
  draw_category_card(r, x0, y0, w, h, Kk::IC_FONT, "文字",
                     "字体、字号与笔画粗细", "调整文字边缘清晰度", ID_CATEGORY_BASE);
  draw_category_card(r, x1, y0, w, h, Kk::IC_READER, "排版",
                     "行距、字距、段距与缩进", "分别调整四边页边距", ID_CATEGORY_BASE + 1);
  draw_category_card(r, x0, y1, w, h, Kk::IC_IMAGE, "显示",
                     "书内图片、沉浸与阅读线", "还有翻页和清屏设置", ID_CATEGORY_BASE + 2);
  draw_category_card(r, x1, y1, w, h, Kk::IC_SETTINGS, "手势",
                     "点击区域、滑动和长按", "可调整阅读操作方式", ID_CATEGORY_BASE + 3);

}

/* 高级排版（源自 pico 的设置项）：占用排版 tab 原预览面板区域 660..892 */
void draw_advanced_typeset(Renderer *r)
{
  const int py = 626, rh = Kk::LIST_ROW_H;
  Kk::panel(r, M, py, CW, rh * 3, 30, Kk::G_CARD);
  const int cy0 = py + rh / 2;
  Kk::text_mid(r, M + 40, cy0, "标题对齐", 22, true, Kk::INK);
  static const char *kAlign[3] = {"左", "中", "右"};
  Kk::segmented(r, M + CW - 346, py + 11, 306, 48, kAlign, 3,
                reading_settings_get_heading_align(), ID_HEADING_ALIGN_BASE);
  draw_rule(r, py + rh - 1);
  char vb[24];
  rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_indent_adjust());
  draw_step_row(r, py + rh, rh, "缩进微调", "-100 — 100 px", vb,
                ID_INDENT_ADJ_MINUS, ID_INDENT_ADJ_PLUS);
  draw_toggle_row(r, py + 2 * rh, rh, "左右等边距", "右边距跟随左边距",
                  reading_settings_get_equal_margins() != 0, ID_EQUAL_MARGIN, false);
}

void draw_gesture_page(Renderer *r)
{
  UiSettingsData &s = ui_settings();
  const int py = 188, rh = Kk::LIST_ROW_H;
  Kk::panel(r, M, py, CW, rh * 3, 30, Kk::G_CARD);
  draw_toggle_row(r, py, rh, "点击左侧翻到下一页", "关闭时：左侧上一页，右侧下一页",
                  s.flip_left_next != 0, ID_FLIP_LEFT_NEXT, true);
  draw_toggle_row(r, py + rh, rh, "上下滑动翻页", "上滑下一页，下滑上一页（顶部下滑仍为快捷面板）",
                  s.vert_swipe_page != 0, ID_VERT_SWIPE_PAGE, true);
  draw_toggle_row(r, py + 2 * rh, rh, "长按呼出菜单", "长按屏幕任意位置呼出 / 收起菜单",
                  s.long_press_menu != 0, ID_LONG_PRESS_MENU, false);

  /* 固定手势说明（照微信读书：中间轻点呼出菜单，两侧翻页） */
  /* 说明必须和阅读页真正注册的热区一致：上两行是左 / 中 / 右三段，
   * 最下面一行只有左右两段（没有菜单区），外加三条上滑手势。 */
  const int ipy = 420, irh = 62;
  const int kGestureRows = 7;
  Kk::panel(r, M, ipy, CW, irh * kGestureRows, 30, Kk::G_CARD);
  static const char *kAct[7] = {"呼出 / 收起菜单", "上一页 / 下一页", "上一页 / 下一页",
                                "上一页 / 下一页", "阅读菜单", "返回书库", "快捷面板"};
  static const char *kZone[7] = {"轻点中间（上面两行）", "轻点左侧 / 右侧", "最下面一行左右两段",
                                 "左右滑动", "中间上滑", "屏幕边缘上滑", "顶部下滑"};
  for (int i = 0; i < kGestureRows; i++)
  {
    const int cy = ipy + i * irh + irh / 2;
    Kk::text_mid(r, M + 40, cy, kZone[i], 22, true, Kk::INK);
    Kk::text_mid_r(r, M + CW - 40, cy, kAct[i], 22, false, Kk::INK);
    if (i < kGestureRows - 1) draw_rule(r, ipy + (i + 1) * irh - 1);
  }
  draw_confirm_bar(r);
}
}

int ReadingSettingsPage::fontBold() const
{
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 2;
}

int ReadingSettingsPage::uiFontSize() const
{
  return m_reader_font_size > 0 ? m_reader_font_size : 22;
}

float ReadingSettingsPage::uiLineSpacing() const
{
  return m_reader_font_size > 0 ? reading_settings_get_spacing() / 10.0f : 1.0f;
}

void ReadingSettingsPage::enter(UiApp &app)
{
  reading_settings_snapshot(m_snap);
  m_ui_wipe = ui_settings().page_wipe;
  m_ui_auto = ui_settings().auto_turn;
  m_ui_turn = ui_settings().turn_sec;
  m_ui_flip_left_next = ui_settings().flip_left_next;
  m_ui_vert_swipe = ui_settings().vert_swipe_page;
  m_ui_long_menu = ui_settings().long_press_menu;
  m_ui_ripple_every = ui_settings().ripple_every_page;
}

void ReadingSettingsPage::cancelRetreat(UiApp &app)
{
  reading_settings_restore(m_snap);
  ui_settings().page_wipe = m_ui_wipe;
  ui_settings().auto_turn = m_ui_auto;
  ui_settings().turn_sec = m_ui_turn;
  ui_settings().flip_left_next = m_ui_flip_left_next;
  ui_settings().vert_swipe_page = m_ui_vert_swipe;
  ui_settings().long_press_menu = m_ui_long_menu;
  ui_settings().ripple_every_page = m_ui_ripple_every;
  reading_settings_commit(UiServices::renderer());
  int levels = 1;
  if (app.depth() >= 2)
  {
    UiPage *below = app.at(app.depth() - 2);
    if (below && !strcmp(below->name(), "reader_toolbar")) levels = 2;
  }
  app.requestPop(levels);
}

void ReadingSettingsPage::confirmRetreat(UiApp &app)
{
  reading_settings_commit(UiServices::renderer());
  ui_settings_save_deferred();
  ui_reader_mark_settings_changed();
  int levels = 1;
  if (app.depth() >= 2)
  {
    UiPage *below = app.at(app.depth() - 2);
    if (below && !strcmp(below->name(), "reader_toolbar")) levels = 2;
  }
  app.requestPop(levels);
}

void ReadingSettingsPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  Renderer *r = renderer;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::page_background(r);
  ui_gray_begin();

  if (m_overview)
  {
    draw_settings_overview(r);
    ui_gray_end();
    return;
  }

  Kk::nav_bar(r, "阅读设置", ID_EXIT);
  Kk::icon(r, Kk::IC_GRID, M + CW - 108, 90, 24, Kk::INK);
  Kk::text_mid_r(r, M + CW - 10, 90, "分类", 20, true, Kk::INK);
  g_ui_controls.add(M + CW - 152, 56, 152, 60, ID_OVERVIEW, UI_CTL_TAP);
  static const char *tabs[4] = {"文字", "排版", "显示", "手势"};
  Kk::segmented(r, M, TAB_Y, CW, 56, tabs, 4, m_tab, ID_TAB_BASE);

  char vb[32];
  if (m_tab == 0)
  {
    if (m_font_list_open)
    {
      const int py = 188, rh = Kk::LIST_ROW_H;
      Kk::panel(r, M, py, CW, rh * FONT_ROWS, 30, Kk::G_CARD);
      const int cur = reading_settings_get_font_index();
      for (int i = 0; i < FONT_ROWS; i++)
      {
        const int index = m_font_page * FONT_ROWS + i;
        if (index >= m_font_count) break;
        const int y = py + i * rh, cy = y + rh / 2;
        if (index == cur)
        {
          /* 选中项整行反黑，文字与对勾为白色。 */
          Kk::fill(r, M + 6, y + 4, CW - 12, rh - 8, 16, Kk::INK);
          Kk::icon(r, Kk::IC_CHECK, M + CW - 42, cy, 22, Kk::PAPER);
        }
        else
        {
          Kk::icon(r, Kk::IC_CHEVRON_R, M + CW - 38, cy, Kk::CHEVRON_SIZE, Kk::G_SUB);
        }
        const char *name = font_manager_get_name(index);
        if (index == cur)
          Kk::text_crisp_fit(r, M + 40, cy - 11, 560, name ? name : "内置", 22, true, Kk::PAPER);
        else
          Kk::text_fit(r, M + 40, cy - 11, 560, name ? name : "内置", 22, false, Kk::INK);
        if (i < FONT_ROWS - 1 && index + 1 < m_font_count) draw_rule(r, y + rh - 1);
        g_ui_controls.add(M, y, CW, rh, ID_FONT_ITEM_BASE + i, UI_CTL_TAP);
      }
      if (m_font_count > FONT_ROWS)
      {
        char pg[32];
        rt_snprintf(pg, sizeof(pg), "%d / %d", m_font_page + 1,
                    (m_font_count + FONT_ROWS - 1) / FONT_ROWS);
        Kk::text_mid_r(r, M + CW, 92, pg, 20, false, Kk::G_SUB);
      }
    }
    else
    {
      const int py = 188, rh = Kk::LIST_ROW_H;
      Kk::panel(r, M, py, CW, rh * 6, 30, Kk::G_CARD);
      {
        const int cy = py + rh / 2;
        Kk::text_mid(r, M + 40, cy - 15, "字体", 22, true, Kk::INK);
        Kk::text_mid(r, M + 40, cy + 15, "内置与存储卡字体", 20, false, Kk::G_SUB);
        Kk::text_mid_r(r, M + CW - 68, cy, reading_settings_get_font_name(), 22, false, Kk::G_MUTE);
        Kk::icon(r, Kk::IC_CHEVRON_R, M + CW - 38, cy, Kk::CHEVRON_SIZE, Kk::INK);
        draw_rule(r, py + rh - 1);
        g_ui_controls.add(M, py, CW, rh, ID_FONT, UI_CTL_TAP);
      }
      rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
      draw_step_row(r, py + rh, rh, "字号", "24 — 48 px，按档调整", vb,
                    ID_SIZE_MINUS, ID_SIZE_PLUS);
      const int b = reading_settings_get_bold();
        draw_choice_row(r, py + 2 * rh, rh, "字重",
                        kBoldNames[b >= 0 && b <= 2 ? b : 0], ID_BOLD_CHOICE, true);
      /* One "edge" group: the anti-aliasing switch first, then the edge style. The edge
       * style only matters while anti-aliasing is on, so it is hidden when it is off. */
      draw_toggle_row(r, py + 3 * rh, rh, "抗锯齿", "文字边缘灰阶平滑",
                      reading_settings_get_antialias() != 0, ID_AA, false);
      const int fine = reading_settings_get_stroke_fine();
      if (fine > 0) rt_snprintf(vb, sizeof(vb), "+%d", fine);
      else rt_snprintf(vb, sizeof(vb), "%d", fine);
      draw_step_row(r, py + 4 * rh, rh, "笔画微调", "-8 — +8，每档 1/16 像素", vb,
                    ID_FINE_MINUS, ID_FINE_PLUS);
      if (reading_settings_get_antialias())
      {
        const int edge = reading_settings_get_edge();
        draw_choice_row(r, py + 5 * rh, rh, "边缘",
                        kEdgeNames[edge >= 0 && edge <= 2 ? edge : 1], ID_EDGE_CHOICE, true);
      }
    }
    draw_preview(r, 626, 232);
    draw_confirm_bar(r);
  }
  else if (m_tab == 1)
  {
    const int py = 188, rh = Kk::LIST_ROW_H;
    Kk::panel(r, M, py, CW, rh * 6, 30, Kk::G_CARD);
    draw_toggle_row(r, py, rh, "原书样式", "保留书籍自带加粗、斜体、居中等样式",
                    reading_settings_get_original_style() != 0, ID_ORIGINAL, true);
    rt_snprintf(vb, sizeof(vb), "%.1f", reading_settings_get_spacing() / 10.0f);
    draw_step_row(r, py + rh, rh, "行距", "1.0 — 2.0，按档调整", vb,
                  ID_SPACING_MINUS, ID_SPACING_PLUS);

    /* 四个边距分开调整：2×2 网格，范围 0 — 100 px，每档 4px */
    const int my = py + 2 * rh;      /* 328 */
    struct { const char *label; int value; int minus; int plus; int lx; int rx; int cy; } mg[4] = {
        {"上边距", reading_settings_get_margin_top(), ID_MT_MINUS, ID_MT_PLUS, M + 20, M + 324, my + 35},
        {"下边距", reading_settings_get_margin_bottom(), ID_MB_MINUS, ID_MB_PLUS, M + 348, M + CW - 40, my + 35},
        {"左边距", reading_settings_get_margin_left(), ID_ML_MINUS, ID_ML_PLUS, M + 20, M + 324, my + 105},
        {"右边距", reading_settings_get_margin_right(), ID_MR_MINUS, ID_MR_PLUS, M + 348, M + CW - 40, my + 105}};
    for (int i = 0; i < 4; i++)
    {
      Kk::text(r, mg[i].lx, mg[i].cy - 15, mg[i].label, 20, true, Kk::INK);
      rt_snprintf(vb, sizeof(vb), "%d", mg[i].value);
      Kk::stepper(r, mg[i].rx, mg[i].cy, vb, mg[i].minus, mg[i].plus);
    }
    draw_rule(r, my + 139);

    rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_letter());
    draw_step_row(r, py + 4 * rh, rh, "字间距", "0 — 6 px，按档调整", vb,
                  ID_LETTER_MINUS, ID_LETTER_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d%%", reading_settings_get_para());
    draw_step_row(r, py + 5 * rh, rh, "段间距", "0 — 80%，按档调整", vb,
                  ID_PARA_MINUS, ID_PARA_PLUS);
    draw_advanced_typeset(r);
    draw_confirm_bar(r);
  }
  else if (m_tab == 2)
  {
    UiSettingsData &s = ui_settings();
    /* 7 行：行高收到 62，面板仍然落在预览区上方 */
    const int py = 188, rh = Kk::LIST_ROW_H;
    Kk::panel(r, M, py, CW, rh * 7, 30, Kk::G_CARD);
    draw_toggle_row(r, py, rh, "显示书内图片", "章节内插图按原比例显示",
                    reading_settings_get_book_images() != 0, ID_IMAGES, true);
    draw_toggle_row(r, py + rh, rh, "全屏沉浸", "隐藏状态栏与页码",
                    reading_settings_get_immersive() != 0, ID_IMMERSIVE, true);
    draw_toggle_row(r, py + 2 * rh, rh, "自动翻页", "定时自动翻到下一页",
                    s.auto_turn != 0, ID_AUTO_TURN, true);
    rt_snprintf(vb, sizeof(vb), "%d 秒", s.turn_sec);
    draw_step_row(r, py + 3 * rh, rh, "翻页间隔", "3 — 60 秒，按秒调整", vb,
                  ID_TURN_MINUS, ID_TURN_PLUS);
    if (s.page_wipe > 0) rt_snprintf(vb, sizeof(vb), "%d 页", s.page_wipe);
    else rt_snprintf(vb, sizeof(vb), "永不");
    draw_choice_row(r, py + 4 * rh, rh, "水波纹清屏", vb, ID_PAGE_WIPE_CHOICE, true);
    draw_toggle_row(r, py + 5 * rh, rh, "每页水波纹", "每一页都用水波纹翻页，不再按周期",
                    s.ripple_every_page != 0, ID_RIPPLE_EVERY, true);
    const int rline = reading_settings_get_reading_line();
    draw_choice_row(r, py + 6 * rh, rh, "阅读线",
                    kLineNames[rline >= 0 && rline <= 2 ? rline : 0], ID_READING_LINE_CHOICE, true);
    draw_preview(r, 694, 196);
    draw_confirm_bar(r);
  }
  else
  {
    draw_gesture_page(r);
  }
  ui_gray_end();
}

UiEventResult ReadingSettingsPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  UiSettingsData &s = ui_settings();

  if (id >= ID_CATEGORY_BASE && id < ID_CATEGORY_BASE + 4)
  {
    m_tab = id - ID_CATEGORY_BASE;
    m_overview = false;
    m_font_list_open = false;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_OVERVIEW)
  {
    m_overview = true;
    m_font_list_open = false;
    app.markDirty();
    return UiEventResult::HANDLED;
  }

  if (id >= ID_FONT_ITEM_BASE && id < ID_FONT_ITEM_BASE + FONT_ROWS)
  {
    const int index = m_font_page * FONT_ROWS + id - ID_FONT_ITEM_BASE;
    if (index < m_font_count) reading_settings_set_font(index);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TAB_BASE && id < ID_TAB_BASE + 4)
  {
    m_tab = id - ID_TAB_BASE;
    if (m_tab != 0) m_font_list_open = false;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_EXIT)
  {
    /* 顶部返回/手势返回都保存已调整的排版；要放弃请点“取消”。 */
    confirmRetreat(app);
    return UiEventResult::HANDLED;
  }
  if (id == ID_CANCEL)
  {
    cancelRetreat(app);
    return UiEventResult::HANDLED;
  }
  if (id == ID_CONFIRM)
  {
    confirmRetreat(app);
    return UiEventResult::HANDLED;
  }
  if (id >= ID_HEADING_ALIGN_BASE && id < ID_HEADING_ALIGN_BASE + 3)
  {
    reading_settings_set_heading_align(id - ID_HEADING_ALIGN_BASE);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_BOLD_CHOICE:
    app.push(new UiChoicePage("字重", "选择正文笔画粗细", kBoldOptions, 3,
                              reading_settings_get_bold(), apply_bold_choice));
    return UiEventResult::HANDLED;
  case ID_EDGE_CHOICE:
    app.push(new UiChoicePage("边缘", "选择抗锯齿文字边缘", kEdgeOptions, 3,
                              reading_settings_get_edge(), apply_edge_choice));
    return UiEventResult::HANDLED;
  case ID_PAGE_WIPE_CHOICE:
    app.push(new UiChoicePage("水波纹清屏", "选择每隔多少页清理一次残影",
                              kPageWipeOptions, 6, page_wipe_choice_index(),
                              apply_page_wipe_choice));
    return UiEventResult::HANDLED;
  case ID_READING_LINE_CHOICE:
    app.push(new UiChoicePage("阅读线", "选择辅助视线样式", kReadingLineOptions, 3,
                              reading_settings_get_reading_line(), apply_reading_line_choice));
    return UiEventResult::HANDLED;
  case ID_FONT:
    if (!m_font_list_open) scan_fonts();
    m_font_list_open = !m_font_list_open;
    break;
  case ID_ORIGINAL:      reading_settings_toggle_original_style(); break;
  case ID_IMAGES:        reading_settings_toggle_book_images(); break;
  case ID_IMMERSIVE:     reading_settings_toggle_immersive(); break;
  case ID_AUTO_TURN:
    s.auto_turn = !s.auto_turn;
    break;
  case ID_TURN_MINUS:
    if (s.turn_sec > 3) s.turn_sec--;
    break;
  case ID_TURN_PLUS:
    if (s.turn_sec < 60) s.turn_sec++;
    break;
  case ID_SIZE_MINUS:    reading_settings_step_size(-1); break;
  case ID_SIZE_PLUS:     reading_settings_step_size(1); break;
  case ID_SPACING_MINUS: reading_settings_step_spacing(-1); break;
  case ID_SPACING_PLUS:  reading_settings_step_spacing(1); break;
  case ID_EQUAL_MARGIN:     reading_settings_toggle_equal_margins(); break;
  case ID_INDENT_ADJ_MINUS: reading_settings_step_indent_adjust(-1); break;
  case ID_INDENT_ADJ_PLUS:  reading_settings_step_indent_adjust(1); break;
  case ID_MT_MINUS:      reading_settings_step_margin(0, -1); break;
  case ID_MT_PLUS:       reading_settings_step_margin(0, 1); break;
  case ID_MB_MINUS:      reading_settings_step_margin(1, -1); break;
  case ID_MB_PLUS:       reading_settings_step_margin(1, 1); break;
  case ID_ML_MINUS:      reading_settings_step_margin(2, -1); break;
  case ID_ML_PLUS:       reading_settings_step_margin(2, 1); break;
  case ID_MR_MINUS:      reading_settings_step_margin(3, -1); break;
  case ID_MR_PLUS:       reading_settings_step_margin(3, 1); break;
  case ID_LETTER_MINUS:  reading_settings_step_letter(-1); break;
  case ID_LETTER_PLUS:   reading_settings_step_letter(1); break;
  case ID_PARA_MINUS:    reading_settings_step_para(-1); break;
  case ID_PARA_PLUS:     reading_settings_step_para(1); break;
  case ID_FINE_MINUS:    reading_settings_step_stroke_fine(-1); break;
  case ID_FINE_PLUS:     reading_settings_step_stroke_fine(1); break;
  case ID_AA:            reading_settings_toggle_antialias(); break;
  case ID_FLIP_LEFT_NEXT: s.flip_left_next = s.flip_left_next ? 0 : 1; break;
  case ID_VERT_SWIPE_PAGE: s.vert_swipe_page = s.vert_swipe_page ? 0 : 1; break;
  case ID_LONG_PRESS_MENU: s.long_press_menu = s.long_press_menu ? 0 : 1; break;
  case ID_RIPPLE_EVERY:   s.ripple_every_page = s.ripple_every_page ? 0 : 1; break;
  default:
    return UiEventResult::IGNORED;
  }
  app.markDirty();
  return UiEventResult::HANDLED;
}

void ReadingSettingsPage::scan_fonts()
{
  m_font_count = reading_settings_get_font_count();
  if (m_font_count < 0) m_font_count = 0;
  const int current = reading_settings_get_font_index();
  m_font_page = current >= 0 && current < m_font_count ? current / FONT_ROWS : 0;
}

UiEventResult ReadingSettingsPage::onInput(UiApp &app, const UiInput &input)
{
  if (m_font_list_open)
  {
    const int pages = (m_font_count + FONT_ROWS - 1) / FONT_ROWS;
    if (input.gesture == UiGesture::SWIPE_UP)
    {
      if (m_font_page + 1 < pages) ++m_font_page;
      return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_DOWN)
    {
      if (m_font_page > 0) --m_font_page;
      return UiEventResult::HANDLED;
    }
  }
  if (m_font_list_open && input.gesture == UiGesture::SWIPE_RIGHT)
  {
    m_font_list_open = false;
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT)
  {
    confirmRetreat(app);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
