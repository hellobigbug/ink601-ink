#include "overlay_reader_toolbar.h"

#include <rtthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "page_reader.h"
#include "page_reader_tools.h"
#include "page_reading_settings.h"
#include "reading_settings.h"
#include "book_progress.h"
#include "bookmarks.h"
#include "EpubList/EpubList.h"
#include "ui_choice_page.h"
#include "ui_settings.h"
#include "font_manager.h"
#include "Renderer/Renderer.h"
#include "kk_ui.h"
#include "ui_core.h"
#include "ui_board.h"

extern EpubListState epub_list_state;

namespace
{
enum
{
  /* 底部五按钮工具栏（VIEW_TOOLBAR） */
  ID_DISMISS = 800,
  ID_PANEL = 801,
  ID_BACK_HINT = 802,
  ID_TOOL_BASE = 810,          // 810..814
  ID_PAGE_PREV = 820,
  ID_PAGE_NEXT = 821,

  /* 阅读设置 v2 */
  ID_SET_BG = 3000,
  ID_SET_PANEL = 3001,
  ID_SET_CLOSE = 3002,
  ID_SET_BACK = 3003,
  ID_TAB_BASE = 3010,          // 3010..3013 排版/翻页/显示/更多
  ID_SIZE_ROW = 3020,
  ID_SIZE_MINUS = 3021,
  ID_SIZE_PLUS = 3022,
  ID_FONT_ROW = 3023,
  ID_BOLD_BASE = 3025,         // 3025..3027
  ID_SPACING_MINUS = 3030,
  ID_SPACING_PLUS = 3031,
  ID_PARA_MINUS = 3032,
  ID_PARA_PLUS = 3033,
  ID_INDENT_MINUS = 3034,
  ID_INDENT_PLUS = 3035,
  ID_MARGIN_MINUS = 3036,
  ID_MARGIN_PLUS = 3037,

  ID_BOOK_IMAGES = 3040,
  ID_IMMERSIVE = 3041,
  ID_ORIGINAL = 3042,
  ID_AA = 3043,
  ID_FINE_MINUS = 3044,
  ID_FINE_PLUS = 3045,
  ID_READING_LINE = 3046,
  ID_MARGIN_MODE_BASE = 3047,  // 3047..3048 等宽/自定义

  ID_EFFECT_BASE = 3050,       // 3050..3051 普通/水波纹
  ID_WIPE_ROW = 3052,
  ID_AUTO_TURN = 3053,
  ID_TURN_MINUS = 3054,
  ID_TURN_PLUS = 3055,
  ID_FLIP_LEFT_NEXT = 3056,
  ID_VERT_SWIPE = 3057,
  ID_LONG_PRESS = 3058,
  ID_GRID_GUIDE = 3059,
  ID_MORE_STATS = 3060,
  ID_RIPPLE_MINUS = 3061,
  ID_RIPPLE_PLUS = 3062,

  ID_SIZE_PICK_BASE = 3070,    // 3070..3076 七档字号
  ID_SIZE_CANCEL = 3078,
  ID_SIZE_OK = 3079,

  ID_PRESET_BASE = 3080,       // 3080..3083 排版预设：标准 / 紧凑 / 大字 / 网文

  /* 书签面板 */
  ID_BM_BG = 3200,
  ID_BM_PANEL = 3201,
  ID_BM_CLOSE = 3202,
  ID_BM_TOGGLE = 3203,
  ID_BM_ROW_BASE = 3210,       // 3210..3216 一屏 7 行（点行 = 跳转）
  ID_BM_DEL_BASE = 3225,       // 3225..3231 每行「删除」按钮

  /* 手势示例图页 */
  ID_GRID_BACK = 3230,
};

const int TOP_Y = 880;             // 阅读工具栏底栏
const int TOP_H = 128;

/* 实验版阅读设置（design/global-ui-v2）：
 * 面板与顶部返回栏左右对齐：x=32..726（同一对边距）、顶 150、底 1008（圆角 30）；
 * 面板内左右留白 40 → 内容 72..686（回落到全局 40 的清单内边距）；
 * 标题行（四段胶囊 tab + 收起按钮）在 y=190..236，下划线 252；
 * 行从 260 起、行高 64。字号二级面板仍用原来的底部药丸导航。 */
const int TAB_X = 99, TAB_Y = 924, TAB_W = 560, TAB_H = 72;
const int SHEET_X = Kk::MARGIN, SHEET_W = Kk::CONTENT_W, SHEET_R = 30;   // 32..726
const int SHEET_TOP = 150, SHEET_BOTTOM_NEW = 1008;
const int PANEL_BOTTOM_PAD = 24;   /* 内容最后一行下方留白：面板按内容收紧，不再悬空 */
const int PANEL_PAD = 40;
const int PANEL_X0 = SHEET_X + PANEL_PAD;              // 72
const int PANEL_X1 = SHEET_X + SHEET_W - PANEL_PAD;    // 686
const int TABROW_Y = 190, TABROW_H = 46;
const int ROW_Y0 = SHEET_TOP + 110;                    // 260
const int SHEET_BOTTOM = 908;      // 字号二级面板底边（下方留 16 给药丸导航）
const int BM_SHEET_BOTTOM = 1008;  // 书签面板无导航，落到安全底边
const int ROW_X0 = 72, ROW_X1 = 686;
const int ROW_H = 60;
const int ROW_H_SMALL = 52;
const int NEW_ROW_H = 64;
const int SIZE_OPT_TOP = 296;
const int BM_ROWS = 7;
const int BM_ROW_H = 80;

const int kSizes[] = {24, 28, 32, 36, 40, 44, 48};
const int kSizeCount = 7;
const char *const kSizeLabels[] = {"24", "28", "32", "36", "40", "44", "48"};
const int kSpacings[] = {10, 12, 14, 16, 18, 20};
const int kSpacingCount = 6;
const int kParas[] = {0, 20, 30, 50, 80};
const int kParaCount = 5;
const int kIndents[] = {0, 1, 2, 3};
const int kIndentCount = 4;

int clamp_int(int v, int lo, int hi)
{
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

int value_index(const int *arr, int count, int value)
{
  for (int i = 0; i < count; ++i)
    if (arr[i] == value) return i;
  return 0;
}

/* 右对齐数值，超宽时按 UTF-8 字符截断并补 …，避免长字体名/路径压到左侧标签。 */
void text_mid_right_fit(Renderer *r, int right_x, int cy, int max_w, const char *s,
                        int px, bool bold, uint8_t color)
{
  if (!s || !s[0]) return;
  if (max_w < 20) max_w = 20;
  if (Kk::text_width(r, s, px, bold) <= max_w)
  {
    Kk::text_mid_r(r, right_x, cy, s, px, bold, color);
    return;
  }
  char buf[192];
  int len = (int)strlen(s);
  if (len > (int)sizeof(buf) - 8) len = (int)sizeof(buf) - 8;
  while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;
  while (len > 0)
  {
    len--;
    while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;
    memcpy(buf, s, (size_t)len);
    buf[len] = 0;
    strncat(buf, "…", sizeof(buf) - (size_t)len - 1);
    if (Kk::text_width(r, buf, px, bold) <= max_w)
    {
      Kk::text_mid_r(r, right_x, cy, buf, px, bold, color);
      return;
    }
  }
  Kk::text_mid_r(r, right_x, cy, "…", px, bold, color);
}

void draw_box(Renderer *r, int x, int y, int w, int h, int radius, bool filled)
{
  if (filled)
  {
    ui_round_fill(r, x, y, w, h, radius, Kk::INK);
  }
  else
  {
    ui_round_fill(r, x, y, w, h, radius, Kk::PAPER);
    ui_round_stroke_ring(r, x, y, w, h, radius, 2, Kk::INK);
  }
}

void draw_capsule(Renderer *r, int x, int y, int w, int h, const char *label, bool filled,
                  int px = 22)
{
  draw_box(r, x, y, w, h, h / 2, filled);
  if (filled)
    Kk::text_mid_crisp_c(r, x + w / 2, y + h / 2, label, px, true, Kk::PAPER);
  else
    Kk::text_mid_c(r, x + w / 2, y + h / 2, label, px, true, Kk::INK);
}

/* 圆形加减键：直径 40，两圆间距 84，右圆右沿贴 686，值在中间。 */
void draw_stepper_control(Renderer *r, int cy, const char *value, int minus_id, int plus_id)
{
  const int d = 40, gap = 84;
  const int px = ROW_X1 - d / 2;
  const int mx = px - d - gap;
  for (int i = 0; i < 2; ++i)
  {
    const int cx = (i == 0) ? mx : px;
    r->fill_circle(cx, cy, d / 2, Kk::PAPER);
    ui_round_stroke_ring(r, cx - d / 2, cy - d / 2, d, d, d / 2, 2, Kk::INK);
    r->fill_rect(cx - 6, cy - 1, 12, 2, Kk::INK);
    if (i == 1) r->fill_rect(cx - 1, cy - 6, 2, 12, Kk::INK);
  }
  Kk::text_mid_c(r, (mx + px) / 2, cy, value, 24, true, Kk::INK);
  if (minus_id > 0) g_ui_controls.add(mx - 24, cy - 24, 48, 48, minus_id, UI_CTL_TAP);
  if (plus_id > 0) g_ui_controls.add(px - 24, cy - 24, 48, 48, plus_id, UI_CTL_TAP);
}

/* 胶囊分段：外框白底 2px 环，选中项黑底白字，内缩 6。 */
void draw_segmented_control(Renderer *r, int cy, const char **labels, int n, int sel,
                            int cell_w, int h, int id_base)
{
  const int w = cell_w * n;
  const int x = ROW_X1 - w;
  const int y = cy - h / 2;
  draw_box(r, x, y, w, h, h / 2, false);
  const int pad = 6;
  if (sel >= 0 && sel < n)
    ui_round_fill(r, x + sel * cell_w + pad, y + pad, cell_w - pad * 2, h - pad * 2,
                  (h - pad * 2) / 2, Kk::INK);
  for (int i = 0; i < n; ++i)
  {
    const int cx = x + cell_w * i + cell_w / 2;
    if (i == sel)
      Kk::text_mid_crisp_c(r, cx, cy, labels[i], 20, true, Kk::PAPER);
    else
      Kk::text_mid_c(r, cx, cy, labels[i], 20, false, Kk::INK);
    if (id_base > 0)
      g_ui_controls.add(x + cell_w * i, y, cell_w, h, id_base + i, UI_CTL_TAP);
  }
}

/* 胶囊开关：60×40，开黑底白钮（偏右），关白底环黑钮（偏左）。 */
void draw_toggle_switch(Renderer *r, int cy, bool on)
{
  const int w = 60, h = 40;
  const int x = ROW_X1 - w;
  const int y = cy - h / 2;
  if (on)
  {
    ui_round_fill(r, x, y, w, h, h / 2, Kk::INK);
    r->fill_circle(x + w - 20, cy, 13, Kk::PAPER);
  }
  else
  {
    ui_round_fill(r, x, y, w, h, h / 2, Kk::PAPER);
    ui_round_stroke_ring(r, x, y, w, h, h / 2, 2, Kk::INK);
    r->fill_circle(x + 20, cy, 13, Kk::INK);
  }
}

/* 带箭头行：右对齐值 22 + chevron 22。 */
void draw_link_value(Renderer *r, int cy, int label_w, const char *value)
{
  const int val_right = ROW_X1 - 34;
  const int max_w = val_right - (ROW_X0 + label_w + 12);
  text_mid_right_fit(r, val_right, cy, max_w, value, 22, false, Kk::INK);
  Kk::icon(r, Kk::IC_CHEVRON_R, ROW_X1 - 12, cy, 22, Kk::INK);
}

void draw_plain_value(Renderer *r, int cy, int label_w, const char *value)
{
  const int max_w = ROW_X1 - (ROW_X0 + label_w + 16);
  text_mid_right_fit(r, ROW_X1, cy, max_w, value, 22, false, Kk::INK);
}

void row_divider(Renderer *r, int y)
{
  r->fill_rect(ROW_X0, y - 1, ROW_X1 - ROW_X0, 2, Kk::INK);
}

/* ---- 实验版面板（内容 56..702，行高 64）的控件 ---- */
void new_row_divider(Renderer *r, int y)
{
  r->fill_rect(PANEL_X0, y - 1, PANEL_X1 - PANEL_X0, 2, Kk::INK);
}

/* 圆形加减步进器：与快捷面板 / 设置行一致，− 在左、＋ 在右；加号圆右缘贴 PANEL_X1（702，
 * 与开关右缘对齐），两圆关于中间的数值对称（直径 44，圆心到数值中心各 110）。 */
void new_stepper(Renderer *r, int cy, const char *value, int minus_id, int plus_id)
{
  const int d = 44, half = 110;
  const int plus_x = PANEL_X1 - d / 2;  /* 加号圆（右）中心 680，右缘 702 */
  const int minus_x = plus_x - 2 * half; /* 减号圆（左）中心 460 */
  const int cx[2] = {minus_x, plus_x};
  for (int i = 0; i < 2; ++i)
  {
    r->fill_circle(cx[i], cy, d / 2, Kk::PAPER);
    ui_round_stroke_ring(r, cx[i] - d / 2, cy - d / 2, d, d, d / 2, 2, Kk::INK);
    r->fill_rect(cx[i] - 6, cy - 1, 12, 2, Kk::INK);
    if (i == 1) r->fill_rect(cx[i] - 1, cy - 6, 2, 12, Kk::INK);
  }
  Kk::text_mid_c(r, (plus_x + minus_x) / 2, cy, value, 21, true, Kk::INK);
  if (minus_id > 0) g_ui_controls.add(minus_x - 24, cy - 24, 48, 48, minus_id, UI_CTL_TAP);
  if (plus_id > 0) g_ui_controls.add(plus_x - 24, cy - 24, 48, 48, plus_id, UI_CTL_TAP);
}

/* 胶囊分段（右对齐 702）：高 42，字号 19 */
void new_segmented(Renderer *r, int cy, const char **labels, int n, int sel, int cell_w,
                   int id_base)
{
  const int w = cell_w * n, h = 42;
  const int x = PANEL_X1 - w;
  const int y = cy - h / 2;
  draw_box(r, x, y, w, h, h / 2, false);
  const int pad = 5;
  if (sel >= 0 && sel < n)
    ui_round_fill(r, x + sel * cell_w + pad, y + pad, cell_w - pad * 2, h - pad * 2,
                  (h - pad * 2) / 2, Kk::INK);
  for (int i = 0; i < n; ++i)
  {
    const int cx = x + cell_w * i + cell_w / 2;
    if (i == sel)
      Kk::text_mid_crisp_c(r, cx, cy, labels[i], 19, true, Kk::PAPER);
    else
      Kk::text_mid_c(r, cx, cy, labels[i], 19, false, Kk::INK);
    if (id_base > 0)
      g_ui_controls.add(x + cell_w * i, y, cell_w, h, id_base + i, UI_CTL_TAP);
  }
}

/* 胶囊开关 62×38（右对齐 702） */
void new_toggle(Renderer *r, int cy, bool on)
{
  const int w = 62, h = 38;
  const int x = PANEL_X1 - w, y = cy - h / 2;
  if (on)
  {
    ui_round_fill(r, x, y, w, h, h / 2, Kk::INK);
    r->fill_circle(x + w - 19, cy, 12, Kk::PAPER);
  }
  else
  {
    ui_round_fill(r, x, y, w, h, h / 2, Kk::PAPER);
    ui_round_stroke_ring(r, x, y, w, h, h / 2, 2, Kk::INK);
    r->fill_circle(x + 19, cy, 12, Kk::INK);
  }
}

/* 带箭头行：值右对齐 + 箭头；箭头图形右缘贴 PANEL_X1（702），值右缘让开箭头 32 */
void new_link_value(Renderer *r, int cy, const char *value)
{
  const int val_right = PANEL_X1 - 32;
  text_mid_right_fit(r, val_right, cy, 240, value, 21, false, Kk::INK);
  /* 图标 20：24 栅格内右尖在 x=16，右缘 = cx + (16-12)*20/24 = cx + 3.3 → cx = 702 - 3 */
  Kk::icon(r, Kk::IC_CHEVRON_R, PANEL_X1 - 3, cy, 20, Kk::INK);
}

/* 阅读设置 / 字号二级面板的全局 sheet 外壳（底部 908，下方留给药丸导航）。 */
void draw_sheet_console(Renderer *r, int top, const char *title, bool back,
                        const char *right_label, int right_id, int back_id)
{
  /* 浮层下面是真实阅读页：先把面板以下的正文盖成纸白，和设计稿一致。 */
  r->fill_rect(0, top, Kk::W, Kk::H - top, Kk::PAPER);
  draw_box(r, SHEET_X, top, SHEET_W, SHEET_BOTTOM - top, SHEET_R, false);
  g_ui_controls.add(SHEET_X, top, SHEET_W, SHEET_BOTTOM - top, ID_SET_PANEL, UI_CTL_TAP);
  Kk::grabber(r, top + 14);
  int tx = ROW_X0;
  if (back)
  {
    Kk::icon(r, Kk::IC_CHEVRON_L, 64, top + 68, 24, Kk::INK);
    tx = 88;
    if (back_id > 0) g_ui_controls.add(32, top, 150, 98, back_id, UI_CTL_TAP);
  }
  Kk::text_mid(r, tx, top + 68, title, 34, true, Kk::INK);
  const int bw = 104, bh = 46;
  const int bx = SHEET_X + SHEET_W - 28 - bw;
  const int by = top + 45;
  draw_capsule(r, bx, by, bw, bh, right_label, false, 20);
  if (right_id > 0) g_ui_controls.add(bx, by, bw, bh, right_id, UI_CTL_TAP);
  r->fill_rect(ROW_X0, top + 98 - 1, ROW_X1 - ROW_X0, 2, Kk::INK);
}

/* 底部药丸一级目录：四项纯文字，选中项黑底白字胶囊。 */
void draw_console_tabs(Renderer *r, int active)
{
  static const char *kTabs[4] = {"字体", "排版", "显示", "翻页"};
  draw_box(r, TAB_X, TAB_Y, TAB_W, TAB_H, TAB_H / 2, false);
  const int cell = TAB_W / 4;
  for (int i = 0; i < 4; ++i)
  {
    const int x = TAB_X + cell * i;
    if (i == active)
      ui_round_fill(r, x + 8, TAB_Y + 8, cell - 16, TAB_H - 16, (TAB_H - 16) / 2, Kk::INK);
    const int cx = x + cell / 2;
    const int cy = TAB_Y + TAB_H / 2;
    if (i == active)
      Kk::text_mid_crisp_c(r, cx, cy, kTabs[i], 26, true, Kk::PAPER);
    else
      Kk::text_mid_c(r, cx, cy, kTabs[i], 26, false, Kk::INK);
    g_ui_controls.add(x, TAB_Y - 6, cell, TAB_H + 12, ID_TAB_BASE + i, UI_CTL_TAP);
  }
}

int book_bookmark_count(const char *path)
{
  if (!path || !path[0]) return 0;
  int n = 0;
  const int total = bookmarks_count();
  for (int i = 0; i < total; ++i)
    if (!strcmp(bookmark_at(i).path, path)) ++n;
  return n;
}

void format_file_size(const char *path, char *out, int out_sz)
{
  if (!out || out_sz <= 0) return;
  out[0] = 0;
  struct stat st;
  if (!path || !path[0] || stat(path, &st) != 0 || st.st_size < 0)
  {
    rt_snprintf(out, out_sz, "未知");
    return;
  }
  const long sz = (long)st.st_size;
  if (sz >= 1024 * 1024)
    rt_snprintf(out, out_sz, "%.1f MB", (double)sz / (1024.0 * 1024.0));
  else if (sz >= 1024)
    rt_snprintf(out, out_sz, "%.1f KB", (double)sz / 1024.0);
  else
    rt_snprintf(out, out_sz, "%ld B", sz);
}
}  // namespace

/* ============================ ReaderToolbarPage ============================ */

ReaderToolbarPage::ReaderToolbarPage(PageReader *readerPage) : m_page(readerPage) {}

int ReaderToolbarPage::fontBold() const
{
  return reading_settings_get_bold();
}

int ReaderToolbarPage::uiFontSize() const
{
  return reading_settings_get_size();
}

float ReaderToolbarPage::uiLineSpacing() const
{
  return reading_settings_get_spacing() / 10.0f;
}

const char *ReaderToolbarPage::currentBookPath() const
{
  if (!m_page) return "";
  const int bi = m_page->bookIndex();
  if (bi < 0 || bi >= epub_list_state.num_epubs) return "";
  return epub_list_state.epub_list[bi].path;
}

bool ReaderToolbarPage::currentPageBookmarked() const
{
  if (!m_page) return false;
  return bookmarks_find(currentBookPath(), m_page->currentSection(), m_page->currentPage(),
                        m_page->chapterOffset(), (uint16_t)m_page->bookProgressPermille()) >= 0;
}

void ReaderToolbarPage::finishSettings(UiApp &app)
{
  reading_settings_commit(UiServices::renderer());
  reading_settings_save_deferred();
  ui_settings_save_deferred();
  ui_reader_mark_settings_changed();
  app.requestPop(1);
}

void ReaderToolbarPage::handleBack(UiApp &app)
{
  if (m_view == VIEW_SETTINGS)
  {
    finishSettings(app);
  }
  else
  {
    /* 字号二级选项：取消临时选择，回到排版面板 */
    m_view = VIEW_SETTINGS;
    m_tab = 0;
    app.markDirty();
  }
}

void ReaderToolbarPage::openFontPicker(UiApp &app)
{
  const int total = reading_settings_get_font_count();
  if (total <= 0) return;
  const int count = total > 10 ? 10 : total;
  static UiChoiceOption opts[10];
  for (int i = 0; i < count; ++i)
  {
    const char *name = font_manager_get_name(i);
    opts[i].label = name ? name : "内置";
    opts[i].description = nullptr;
  }
  app.push(new UiChoicePage("字体", "选择正文字体", opts, count, reading_settings_get_font_index(),
                            [](int pick) {
                              reading_settings_set_font(pick);
                              reading_settings_save_deferred();
                            }));
}

void ReaderToolbarPage::openWipePicker(UiApp &app)
{
  static const UiChoiceOption opts[] = {
      {"每 1 页", nullptr}, {"每 5 页", nullptr}, {"每 10 页", nullptr}, {"每 20 页", nullptr},
      {"每 30 页", nullptr}, {"不强制", nullptr}};
  static const int vals[] = {1, 5, 10, 20, 30, 0};
  int sel = 5;
  for (int i = 0; i < 6; ++i)
    if (vals[i] == ui_settings().page_wipe) sel = i;
  app.push(new UiChoicePage("全刷间隔", "每隔多少页做一次整屏清理", opts, 6, sel,
                            [](int pick) {
                              ui_settings().page_wipe = vals[pick];
                              ui_settings_save_deferred();
                            }));
}

void ReaderToolbarPage::openReadingLinePicker(UiApp &app)
{
  static const UiChoiceOption opts[] = {
      {"无", nullptr}, {"虚线", nullptr}, {"点线", nullptr}};
  const int sel = clamp_int(reading_settings_get_reading_line(), 0, 2);
  app.push(new UiChoicePage("阅读线", "选择辅助视线样式", opts, 3, sel, [](int pick) {
    reading_settings_set_reading_line(pick);
    reading_settings_save_deferred();
  }));
}

void ReaderToolbarPage::stepSpacing(int dir)
{
  int idx = value_index(kSpacings, kSpacingCount, reading_settings_get_spacing());
  idx = clamp_int(idx + dir, 0, kSpacingCount - 1);
  reading_settings_set_spacing(kSpacings[idx]);
}

void ReaderToolbarPage::stepPara(int dir)
{
  int idx = value_index(kParas, kParaCount, reading_settings_get_para());
  idx = clamp_int(idx + dir, 0, kParaCount - 1);
  reading_settings_set_para(kParas[idx]);
}

void ReaderToolbarPage::stepIndent(int dir)
{
  int idx = value_index(kIndents, kIndentCount, reading_settings_get_indent());
  idx = clamp_int(idx + dir, 0, kIndentCount - 1);
  reading_settings_set_indent(kIndents[idx]);
}

void ReaderToolbarPage::stepMarginPair(int dir)
{
  int v = reading_settings_get_margin_left() + dir * 4;
  v = clamp_int(v, 0, 100);
  reading_settings_set_margins(v, v, reading_settings_get_margin_top(),
                               reading_settings_get_margin_bottom());
}

void ReaderToolbarPage::onIdle(UiApp &app)
{
  /* 非不透明浮层盖在阅读页上时栈顶是本页；分片排版/跳动提交仍要靠阅读页 onIdle 推进，
   * 否则打开书或书签跳转后排版会一直 pending，章节/进度停在旧值甚至被存成 0。 */
  if (m_page) m_page->onIdle(app);
}

void ReaderToolbarPage::draw(UiApp &app, Renderer *r)
{
  (void)app;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  ui_gray_begin();
  if (m_view == VIEW_SIZE_OPTIONS)
    drawSizeOptions(r);
  else
    drawSettings(r);
  /* 顶部浮动栏随阅读设置浮层出现：正常阅读时阅读页全屏，不画返回栏。 */
  if (m_page) ui_draw_reader_top_bar(r, m_page);
  ui_gray_end();
}

/* 实验版阅读设置面板（design/global-ui-v2）：
 * 面板 32..726 × 150..1008（与顶部返回栏同边距），圆角 30；grabber、标题行（四段胶囊 tab +
 * 收起按钮）、下划线；默认展开「翻页」分栏（m_tab 默认 3）；点 tab 切换分栏，点「收起」保存并关闭。 */
void ReaderToolbarPage::drawSettings(Renderer *r)
{
  static const char *kTabs[4] = {"字体", "排版", "显示", "翻页"};
  const int tab = (m_tab >= 0 && m_tab <= 3) ? m_tab : 3;
  g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_SET_BG, UI_CTL_TAP);

  /* 先把状态栏以下盖成纸白，再按内容高度画面板 */
  r->fill_rect(0, Kk::STATUS_H, Kk::W, Kk::H - Kk::STATUS_H, Kk::PAPER);
  int rows = 2;
  if (tab == 0) rows = 5;
  else if (tab == 1) rows = 8;
  else if (tab == 3) rows = 10;
  int bottom = ROW_Y0 + rows * NEW_ROW_H + PANEL_BOTTOM_PAD;
  if (bottom > SHEET_BOTTOM_NEW) bottom = SHEET_BOTTOM_NEW;
  draw_box(r, SHEET_X, SHEET_TOP, SHEET_W, bottom - SHEET_TOP, SHEET_R, false);
  g_ui_controls.add(SHEET_X, SHEET_TOP, SHEET_W, bottom - SHEET_TOP, ID_SET_PANEL, UI_CTL_TAP);
  Kk::grabber(r, SHEET_TOP + 14);

  /* 标题行：四段胶囊（每段 116 宽、间距 12）+ 右侧收起按钮 96×46 */
  for (int i = 0; i < 4; ++i)
  {
    const int x = PANEL_X0 + i * 128;
    if (i == tab)
    {
      ui_round_fill(r, x, TABROW_Y, 116, TABROW_H, TABROW_H / 2, Kk::INK);
      Kk::text_mid_crisp_c(r, x + 58, TABROW_Y + TABROW_H / 2, kTabs[i], 21, true, Kk::PAPER);
    }
    else
    {
      Kk::text_mid_c(r, x + 58, TABROW_Y + TABROW_H / 2, kTabs[i], 21, false, Kk::INK);
    }
    g_ui_controls.add(x - 4, TABROW_Y - 4, 124, TABROW_H + 8, ID_TAB_BASE + i, UI_CTL_TAP);
  }
  {
    const int bw = 104, bh = 46;
    const int bx = PANEL_X1 - bw, by = TABROW_Y;
    draw_capsule(r, bx, by, bw, bh, "收起", false, 22);
    g_ui_controls.add(bx, by, bw, bh, ID_SET_CLOSE, UI_CTL_TAP);
  }
  new_row_divider(r, TABROW_Y + 62);

  if (tab == 0)
    drawSettingsTabFont(r, SHEET_TOP);
  else if (tab == 1)
    drawSettingsTabLayout(r, SHEET_TOP);
  else if (tab == 2)
    drawSettingsTabDisplay(r, SHEET_TOP);
  else
    drawSettingsTabTurn(r, SHEET_TOP);
}

void ReaderToolbarPage::drawSettingsTabFont(Renderer *r, int top)
{
  (void)top;
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 1) 字号：圆形加减 + 点整行打开二级选项 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "字号", 23, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
    new_stepper(r, cy, vb, ID_SIZE_MINUS, ID_SIZE_PLUS);
    g_ui_controls.add(LX0, y, 200, RH, ID_SIZE_ROW, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 阅读字体：带箭头行 → 现有字体选择页 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "阅读字体", 23, true, Kk::INK);
    new_link_value(r, cy, reading_settings_get_font_name());
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_FONT_ROW, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 字重：细 / 中 / 粗 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "字重", 23, true, Kk::INK);
    static const char *kBoldLabels[3] = {"细", "中", "粗"};
    const int sel = clamp_int(reading_settings_get_bold(), 0, 2);
    new_segmented(r, cy, kBoldLabels, 3, sel, 96, ID_BOLD_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 4) 抗锯齿 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "抗锯齿", 23, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_antialias() != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_AA, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 5) 笔画微调 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "笔画微调", 23, true, Kk::INK);
    const int fine = reading_settings_get_stroke_fine();
    char vb[16];
    if (fine >= 0) rt_snprintf(vb, sizeof(vb), "+%d", fine);
    else rt_snprintf(vb, sizeof(vb), "%d", fine);
    new_stepper(r, cy, vb, ID_FINE_MINUS, ID_FINE_PLUS);
  }
}

void ReaderToolbarPage::drawSettingsTabLayout(Renderer *r, int top)
{
  (void)top;
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 0) 排版预设：一键套用常用组合（参照 Kindle Themes / 掌阅排版预设） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "排版预设", 23, true, Kk::INK);
    static const char *kPresets[4] = {"标准", "紧凑", "大字", "网文"};
    const int sel = reading_settings_match_preset();
    new_segmented(r, cy, kPresets, 4, sel, 88, ID_PRESET_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 1) 行距 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "行距", 23, true, Kk::INK);
    const int sp = reading_settings_get_spacing();
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d.%d", sp / 10, sp % 10);
    new_stepper(r, cy, vb, ID_SPACING_MINUS, ID_SPACING_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 段距 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "段距", 23, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d%%", reading_settings_get_para());
    new_stepper(r, cy, vb, ID_PARA_MINUS, ID_PARA_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 段首缩进 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "段首缩进", 23, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d 字", clamp_int(reading_settings_get_indent(), 0, 3));
    new_stepper(r, cy, vb, ID_INDENT_MINUS, ID_INDENT_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 4) 左右边距 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "左右边距", 23, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin_left());
    new_stepper(r, cy, vb, ID_MARGIN_MINUS, ID_MARGIN_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 5) 边距模式 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "边距模式", 23, true, Kk::INK);
    static const char *kModes[2] = {"等宽", "自定义"};
    const int sel = reading_settings_get_equal_margins() ? 0 : 1;
    new_segmented(r, cy, kModes, 2, sel, 110, ID_MARGIN_MODE_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 6) 原书样式 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "原书样式", 23, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_original_style() != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_ORIGINAL, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 7) 阅读线 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "阅读线", 23, true, Kk::INK);
    static const char *kLines[3] = {"无", "虚线", "点线"};
    const int sel = clamp_int(reading_settings_get_reading_line(), 0, 2);
    new_link_value(r, cy, kLines[sel]);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_READING_LINE, UI_CTL_TAP);
  }
}

void ReaderToolbarPage::drawSettingsTabDisplay(Renderer *r, int top)
{
  (void)top;
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 1) 书内图片 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "书内图片", 23, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_book_images() != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_BOOK_IMAGES, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 全屏沉浸 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "全屏沉浸", 23, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_immersive() != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_IMMERSIVE, UI_CTL_TAP);
  }
}

void ReaderToolbarPage::drawSettingsTabTurn(Renderer *r, int top)
{
  (void)top;
  UiSettingsData &s = ui_settings();
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 1) 翻页效果 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "翻页效果", 23, true, Kk::INK);
    static const char *kEffects[2] = {"普通", "水波纹"};
    new_segmented(r, cy, kEffects, 2, s.ripple_every_page ? 1 : 0, 142, ID_EFFECT_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 波纹步数 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "波纹步数", 23, true, Kk::INK);
    char vb[24];
    rt_snprintf(vb, sizeof(vb), "%d 步", clamp_int(s.ripple_steps, 1, 32));
    new_stepper(r, cy, vb, ID_RIPPLE_MINUS, ID_RIPPLE_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 全刷间隔 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "全刷间隔", 23, true, Kk::INK);
    char vb[24];
    if (s.page_wipe > 0) rt_snprintf(vb, sizeof(vb), "每 %d 页", s.page_wipe);
    else rt_snprintf(vb, sizeof(vb), "不强制");
    new_link_value(r, cy, vb);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_WIPE_ROW, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 4) 自动翻页 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "自动翻页", 23, true, Kk::INK);
    new_toggle(r, cy, s.auto_turn != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_AUTO_TURN, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 5) 翻页间隔 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "翻页间隔", 23, true, Kk::INK);
    char vb[24];
    rt_snprintf(vb, sizeof(vb), "%d 秒", s.turn_sec);
    new_stepper(r, cy, vb, ID_TURN_MINUS, ID_TURN_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 6) 左右翻转 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "左右翻转", 23, true, Kk::INK);
    new_toggle(r, cy, s.flip_left_next != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_FLIP_LEFT_NEXT, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 7) 上下滑动翻页 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "上下滑动翻页", 23, true, Kk::INK);
    new_toggle(r, cy, s.vert_swipe_page != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_VERT_SWIPE, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 8) 长按呼出菜单 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "长按呼出菜单", 23, true, Kk::INK);
    new_toggle(r, cy, s.long_press_menu != 0);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_LONG_PRESS, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 9) 手势示例图 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "手势示例图", 23, true, Kk::INK);
    new_link_value(r, cy, "");
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_GRID_GUIDE, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 10) 阅读统计（本次阅读时长 / 翻页次数 / 全书进度 / 书签数） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "阅读统计", 23, true, Kk::INK);
    new_link_value(r, cy, "");
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_MORE_STATS, UI_CTL_TAP);
  }
}

void ReaderToolbarPage::drawSizeOptions(Renderer *r)
{
  const int top = SIZE_OPT_TOP;
  g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_SET_BG, UI_CTL_TAP);
  draw_sheet_console(r, top, "字号", true, "返回", ID_SET_BACK, ID_SET_BACK);

  /* 七档字号分段胶囊 */
  const int sx = 44, sy = top + 126, sw = 670, sh = 64;
  draw_box(r, sx, sy, sw, sh, sh / 2, false);
  for (int i = 0; i < kSizeCount; ++i)
  {
    const int x0 = sx + sw * i / kSizeCount;
    const int x1 = sx + sw * (i + 1) / kSizeCount;
    const bool on = (kSizes[i] == m_size_pick);
    if (on)
      ui_round_fill(r, x0 + 6, sy + 6, x1 - x0 - 12, sh - 12, (sh - 12) / 2, Kk::INK);
    const int cx = (x0 + x1) / 2;
    if (on)
      Kk::text_mid_crisp_c(r, cx, sy + sh / 2, kSizeLabels[i], 26, true, Kk::PAPER);
    else
      Kk::text_mid_c(r, cx, sy + sh / 2, kSizeLabels[i], 26, false, Kk::INK);
    g_ui_controls.add(x0, sy, x1 - x0, sh, ID_SIZE_PICK_BASE + i, UI_CTL_TAP);
  }

  /* 预览卡片 */
  const int px = 44, py = sy + 86, pw = 670, ph = 232;
  draw_box(r, px, py, pw, ph, 20, false);
  char head[48];
  rt_snprintf(head, sizeof(head), "预览 · 字号 %d", m_size_pick);
  Kk::text_mid(r, px + 28, py + 35, head, 22, true, Kk::INK);
  static const char *kPrev[3] = {
      "陈皮安收起柴刀，",
      "抬头望了一眼天色。",
      "山路上已经聚了不少赶考的少年。",
  };
  const int line_cy[3] = {py + 91, py + 143, py + 195};
  for (int i = 0; i < 3; ++i)
    Kk::text_mid_fit(r, px + 28, line_cy[i], pw - 56, kPrev[i], m_size_pick, false, Kk::INK);

  /* 取消 / 确定 */
  const int by = py + ph + 40;
  const int bh = 68, bw = 326;
  draw_box(r, 44, by, bw, bh, bh / 2, false);
  Kk::text_mid_c(r, 44 + bw / 2, by + bh / 2, "取消", 24, true, Kk::INK);
  g_ui_controls.add(44, by, bw, bh, ID_SIZE_CANCEL, UI_CTL_TAP);
  draw_box(r, 388, by, bw, bh, bh / 2, true);
  Kk::text_mid_crisp_c(r, 388 + bw / 2, by + bh / 2, "确定", 24, true, Kk::PAPER);
  g_ui_controls.add(388, by, bw, bh, ID_SIZE_OK, UI_CTL_TAP);

  draw_console_tabs(r, 0);
}

UiEventResult ReaderToolbarPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)x;
  (void)y;
  if (id == UI_TOP_ID_BACK)
  {
    app.popToRoot();               /* 返回：退出阅读，回到书架/主页 */
    return UiEventResult::HANDLED;
  }
  if (id == UI_TOP_ID_BOOKMARK)
  {
    /* 实验版：不嵌套弹窗 —— 先收起设置浮层，再推书签面板。
     * 注意要同步 pop：requestPop 是延迟出栈，会在 handleInput 末尾把刚 push 的面板又弹掉
     * （表现为点书签没反应）。先取出成员再出栈，出栈后 this 已释放，不能再碰成员。 */
    PageReader *pg = m_page;
    if (m_view == VIEW_SETTINGS) app.pop();
    if (pg) app.push(new BookmarkPanelPage(pg));
    return UiEventResult::HANDLED;
  }
  if (id == UI_TOP_ID_TOC)
  {
    PageReader *pg = m_page;
    if (m_view == VIEW_SETTINGS) app.pop();
    if (pg) app.push(new TocPage(pg));
    return UiEventResult::HANDLED;
  }
  if (id == ID_PANEL || id == ID_SET_PANEL) return UiEventResult::HANDLED;
  if (id == ID_BACK_HINT)
  {
    handleBack(app);
    return UiEventResult::HANDLED;
  }
  if (id == ID_DISMISS)
  {
    handleBack(app);
    return UiEventResult::HANDLED;
  }

  /* 设置 / 字号二级选项 */
  if (id == ID_SET_BG)
  {
    handleBack(app);          /* 点空白：退出阅读设置（实验版面板始终展开一栏） */
    return UiEventResult::HANDLED;
  }
  if (id == ID_SET_CLOSE)
  {
    finishSettings(app);
    return UiEventResult::HANDLED;
  }
  if (id == ID_SET_BACK)
  {
    handleBack(app);
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TAB_BASE && id < ID_TAB_BASE + 4)
  {
    const int t = id - ID_TAB_BASE;
    /* 实验版：四个分页始终显示一个，点哪个切哪个（再点当前不收起） */
    const bool changed = (m_view != VIEW_SETTINGS || m_tab != t);
    m_view = VIEW_SETTINGS;
    m_tab = t;
    /* 整栏内容换成另一栏：大块内容替换，按页面切换级别走清洁灰阶差分（不累计控件点击）。 */
    if (changed) app.requestSmallClean();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_GRID_GUIDE)
  {
    app.push(new GridGuidePage());
    return UiEventResult::HANDLED;
  }
  if (id == ID_MORE_STATS)
  {
    if (m_page) app.push(new ReaderStatsPage(m_page));
    return UiEventResult::HANDLED;
  }

  if (m_view == VIEW_SIZE_OPTIONS)
  {
    if (id == ID_SIZE_CANCEL)
    {
      m_view = VIEW_SETTINGS;
      m_tab = 0;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_SIZE_OK)
    {
      reading_settings_set_size(m_size_pick);
      reading_settings_save_deferred();
      m_view = VIEW_SETTINGS;
      m_tab = 0;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id >= ID_SIZE_PICK_BASE && id < ID_SIZE_PICK_BASE + kSizeCount)
    {
      m_size_pick = kSizes[id - ID_SIZE_PICK_BASE];
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiSettingsData &s = ui_settings();
  if (m_tab == 0)
  {
    /* 字体：字号 / 阅读字体 / 字重 / 抗锯齿 / 笔画微调 */
    if (id == ID_SIZE_ROW)
    {
      m_size_pick = reading_settings_get_size();
      m_view = VIEW_SIZE_OPTIONS;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_SIZE_MINUS || id == ID_SIZE_PLUS)
    {
      reading_settings_step_size(id == ID_SIZE_PLUS ? 1 : -1);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FONT_ROW)
    {
      openFontPicker(app);
      return UiEventResult::HANDLED;
    }
    if (id >= ID_BOLD_BASE && id < ID_BOLD_BASE + 3)
    {
      reading_settings_set_bold(id - ID_BOLD_BASE);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    bool changed = true;
    if (id == ID_AA) reading_settings_toggle_antialias();
    else if (id == ID_FINE_MINUS) reading_settings_step_stroke_fine(-1);
    else if (id == ID_FINE_PLUS) reading_settings_step_stroke_fine(1);
    else changed = false;
    if (changed)
    {
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
  }
  else if (m_tab == 1)
  {
    /* 排版：预设 / 行距 / 段距 / 缩进 / 边距 / 边距模式 / 原书样式 / 阅读线 */
    if (id >= ID_PRESET_BASE && id < ID_PRESET_BASE + 4)
    {
      reading_settings_apply_preset(id - ID_PRESET_BASE);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_SPACING_MINUS || id == ID_SPACING_PLUS)
    {
      stepSpacing(id == ID_SPACING_PLUS ? 1 : -1);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_PARA_MINUS || id == ID_PARA_PLUS)
    {
      stepPara(id == ID_PARA_PLUS ? 1 : -1);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_INDENT_MINUS || id == ID_INDENT_PLUS)
    {
      stepIndent(id == ID_INDENT_PLUS ? 1 : -1);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_MARGIN_MINUS || id == ID_MARGIN_PLUS)
    {
      stepMarginPair(id == ID_MARGIN_PLUS ? 1 : -1);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_READING_LINE)
    {
      openReadingLinePicker(app);
      return UiEventResult::HANDLED;
    }
    bool changed = true;
    if (id == ID_ORIGINAL) reading_settings_toggle_original_style();
    else if (id >= ID_MARGIN_MODE_BASE && id < ID_MARGIN_MODE_BASE + 2)
    {
      const bool want_equal = (id - ID_MARGIN_MODE_BASE) == 0;
      const bool is_equal = reading_settings_get_equal_margins() != 0;
      if (want_equal != is_equal) reading_settings_toggle_equal_margins();
    }
    else changed = false;
    if (changed)
    {
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
  }
  else if (m_tab == 2)
  {
    /* 显示：书内图片 / 全屏沉浸 */
    if (id == ID_BOOK_IMAGES)
    {
      reading_settings_toggle_book_images();
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_IMMERSIVE)
    {
      reading_settings_toggle_immersive();
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
  }
  else if (m_tab == 3)
  {
    /* 翻页：翻页效果 / 全刷间隔 / 自动翻页 / 翻页间隔 / 手势 / 手势示例图 */
    if (id >= ID_EFFECT_BASE && id < ID_EFFECT_BASE + 2)
    {
      const int pick = id - ID_EFFECT_BASE;
      s.ripple_every_page = (pick == 1) ? 1 : 0;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_RIPPLE_MINUS || id == ID_RIPPLE_PLUS)
    {
      int v = clamp_int(s.ripple_steps, 1, 32);
      if (id == ID_RIPPLE_MINUS && v > 1) --v;
      if (id == ID_RIPPLE_PLUS && v < 32) ++v;
      s.ripple_steps = v;
      ui_board_epd_set_ripple_steps(v);
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_WIPE_ROW)
    {
      openWipePicker(app);
      return UiEventResult::HANDLED;
    }
    if (id == ID_AUTO_TURN)
    {
      s.auto_turn = s.auto_turn ? 0 : 1;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_TURN_MINUS || id == ID_TURN_PLUS)
    {
      if (id == ID_TURN_MINUS && s.turn_sec > 3) --s.turn_sec;
      if (id == ID_TURN_PLUS && s.turn_sec < 60) ++s.turn_sec;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FLIP_LEFT_NEXT)
    {
      s.flip_left_next = s.flip_left_next ? 0 : 1;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_VERT_SWIPE)
    {
      s.vert_swipe_page = s.vert_swipe_page ? 0 : 1;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_LONG_PRESS)
    {
      s.long_press_menu = s.long_press_menu ? 0 : 1;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
  }
  return UiEventResult::IGNORED;
}

UiEventResult ReaderToolbarPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    handleBack(app);
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    handleBack(app);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::HANDLED;
}

/* ============================ BookmarkPanelPage ============================ */

int BookmarkPanelPage::fontBold() const
{
  return reading_settings_get_bold();
}

int BookmarkPanelPage::uiFontSize() const
{
  return reading_settings_get_size();
}

float BookmarkPanelPage::uiLineSpacing() const
{
  return reading_settings_get_spacing() / 10.0f;
}

const char *BookmarkPanelPage::bookPath() const
{
  if (!m_reader) return "";
  const int bi = m_reader->bookIndex();
  if (bi < 0 || bi >= epub_list_state.num_epubs) return "";
  return epub_list_state.epub_list[bi].path;
}

void BookmarkPanelPage::buildList()
{
  m_count = 0;
  if (!m_reader) return;
  const char *path = bookPath();
  if (!path || !path[0]) return;
  bookmarks_load();
  const int cur = bookmarks_find(path, m_reader->currentSection(), m_reader->currentPage(),
                                 m_reader->chapterOffset(),
                                 (uint16_t)m_reader->bookProgressPermille());
  if (cur >= 0) m_map[m_count++] = cur;
  const int total = bookmarks_count();
  for (int i = 0; i < total && m_count < 32; ++i)
  {
    if (i == cur) continue;
    if (!strcmp(bookmark_at(i).path, path)) m_map[m_count++] = i;
  }
}

void BookmarkPanelPage::onIdle(UiApp &app)
{
  if (m_reader) m_reader->onIdle(app);
}

void BookmarkPanelPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  Renderer *r = renderer;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  ui_gray_begin();

  buildList();
  const int pages = m_count > 0 ? (m_count + BM_ROWS - 1) / BM_ROWS : 1;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;
  const int vis = m_count < BM_ROWS ? m_count : BM_ROWS;
  /* 设计稿：面板底部 1008，高度按可见行数收口（多留一行呼吸空间）。 */
  const int top = BM_SHEET_BOTTOM - (98 + 86 + 38) - BM_ROW_H * (vis + 1) - 16;

  g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_BM_BG, UI_CTL_TAP);
  r->fill_rect(0, top, Kk::W, Kk::H - top, Kk::PAPER);
  draw_box(r, SHEET_X, top, SHEET_W, BM_SHEET_BOTTOM - top, SHEET_R, false);
  g_ui_controls.add(SHEET_X, top, SHEET_W, BM_SHEET_BOTTOM - top, ID_BM_PANEL, UI_CTL_TAP);
  Kk::grabber(r, top + 14);

  /* 标题 + 收起 */
  Kk::text_mid(r, ROW_X0, top + 68, "书签", 34, true, Kk::INK);
  const int close_x = SHEET_X + SHEET_W - 28 - 104;
  const int close_y = top + 45;
  draw_capsule(r, close_x, close_y, 104, 46, "收起", false, 22);
  g_ui_controls.add(close_x, close_y, 104, 46, ID_BM_CLOSE, UI_CTL_TAP);
  r->fill_rect(ROW_X0, top + 98 - 1, ROW_X1 - ROW_X0, 2, Kk::INK);

  const char *path = bookPath();
  const int cur_sec = m_reader ? m_reader->currentSection() : 0;
  const int cur_page = m_reader ? m_reader->currentPage() : 0;
  const int cur_idx = m_reader ? bookmarks_find(path, cur_sec, cur_page,
                                                m_reader->chapterOffset(),
                                                (uint16_t)m_reader->bookProgressPermille())
                               : -1;
  const bool marked = cur_idx >= 0;

  int y = top + 98;
  /* 第一行：本页书签 + 添加/取消胶囊 */
  Kk::text_mid(r, ROW_X0, y + 33, "本页书签", 24, true, Kk::INK);
  char sub[64];
  rt_snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页", cur_sec + 1, cur_page + 1);
  Kk::text_mid(r, ROW_X0, y + 68, sub, 22, false, Kk::INK);
  {
    const int cy = y + 44;
    const int bw = marked ? 140 : 184;
    const int bx = ROW_X1 - bw;
    const int by = cy - 24;
    draw_capsule(r, bx, by, bw, 48, marked ? "取消标记" : "添加本页书签", !marked, 20);
    g_ui_controls.add(bx, by, bw, 48, ID_BM_TOGGLE, UI_CTL_TAP);
  }
  y += 86;
  row_divider(r, y);

  char head[48];
  rt_snprintf(head, sizeof(head), "全部书签 · %d", m_count);
  Kk::text_mid(r, ROW_X0, y + 30, head, 22, true, Kk::INK);
  y += 38;

  if (m_count == 0)
  {
    Kk::text_mid_c(r, Kk::W / 2, y + 36, "还没有书签", 22, false, Kk::INK);
    Kk::text_mid_c(r, Kk::W / 2, y + 68, "点上方“添加本页书签”记录当前页", 22, false, Kk::INK);
  }

  /* 每条书签右侧直接常驻显示两个按钮：跳转 / 删除（点行本身也跳转）。 */
  const int btn_w = 72, btn_h = 38, btn_gap = 8;
  const int del_x = ROW_X1 - btn_w;
  const int jump_x = del_x - btn_gap - btn_w;
  const int body_right = jump_x - 12;
  for (int i = 0; i < vis; ++i)
  {
    const int k = m_page * BM_ROWS + i;
    if (k >= m_count) break;
    const int bm = m_map[k];
    const BookmarkEntry &e = bookmark_at(bm);
    const int ry = y + i * BM_ROW_H;
    const bool hl = (cur_idx >= 0 && bm == cur_idx);

    if (hl) ui_round_fill(r, ROW_X0 - 4, ry + 4, ROW_X1 - ROW_X0 + 8, 72, 16, Kk::INK);

    char pct[24];
    book_progress_format(pct, (int)sizeof(pct), e.permille);
    char chapter_fb[48];
    const char *title = e.title[0] ? e.title : nullptr;
    if (!title)
    {
      rt_snprintf(chapter_fb, sizeof(chapter_fb), "第 %d 章", e.section + 1);
      title = chapter_fb;
    }
    const int max_w = body_right - ROW_X0;
    const int ty = ry + 27;
    const int sy2 = ry + 58;
    if (hl)
      Kk::text_crisp_fit(r, ROW_X0, ty - 16, max_w, title, 22, true, Kk::PAPER);
    else
      Kk::text_mid_fit(r, ROW_X0, ty, max_w, title, 22, true, Kk::INK);

    char sub2[80];
    rt_snprintf(sub2, sizeof(sub2), "第 %d 章 · 第 %d 页 · %s", e.section + 1, e.page + 1, pct);
    if (hl)
      Kk::text_crisp_fit(r, ROW_X0, sy2 - 16, max_w, sub2, 22, false, Kk::PAPER);
    else
      Kk::text_mid_fit(r, ROW_X0, sy2, max_w, sub2, 22, false, Kk::INK);

    const int by = ry + 21;
    /* 跳转：黑底白字；当前页行反白显示 */
    if (hl)
    {
      /* 黑底行上：跳转按钮反白显示，删除用白描边 */
      ui_round_fill(r, jump_x, by, btn_w, btn_h, btn_h / 2, Kk::PAPER);
      Kk::text_mid_crisp_c(r, jump_x + btn_w / 2, by + btn_h / 2, "跳转", 22, true, Kk::INK);
      ui_round_stroke_ring(r, del_x, by, btn_w, btn_h, btn_h / 2, 2, Kk::PAPER);
      Kk::text_mid_crisp_c(r, del_x + btn_w / 2, by + btn_h / 2, "删除", 22, true, Kk::PAPER);
    }
    else
    {
      draw_capsule(r, jump_x, by, btn_w, btn_h, "跳转", true, 22);
      draw_capsule(r, del_x, by, btn_w, btn_h, "删除", false, 22);
    }

    g_ui_controls.add(ROW_X0 - 4, ry, ROW_X1 - ROW_X0 + 8, BM_ROW_H, ID_BM_ROW_BASE + i, UI_CTL_TAP);
    g_ui_controls.add(del_x, by, btn_w, btn_h + 4, ID_BM_DEL_BASE + i, UI_CTL_TAP);
    if (i < vis - 1) row_divider(r, ry + BM_ROW_H);
  }

  if (pages > 1)
  {
    char pg[64];
    rt_snprintf(pg, sizeof(pg), "第 %d / %d 页 · 上下滑动翻页", m_page + 1, pages);
    Kk::text_mid_c(r, Kk::W / 2, y + vis * BM_ROW_H + 40, pg, 22, false, Kk::INK);
  }
  if (m_reader) ui_draw_reader_top_bar(r, m_reader);
  ui_gray_end();
}

UiEventResult BookmarkPanelPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)x;
  (void)y;
  if (id == UI_TOP_ID_BACK)
  {
    app.popToRoot();
    return UiEventResult::HANDLED;
  }
  if (id == UI_TOP_ID_BOOKMARK || id == UI_TOP_ID_TOC)
  {
    app.requestPop(1);             /* 再点书签/目录：先收起书签面板 */
    return UiEventResult::HANDLED;
  }
  if (id == ID_BM_PANEL) return UiEventResult::HANDLED;
  if (id == ID_BM_BG || id == ID_BM_CLOSE)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_BM_TOGGLE)
  {
    if (m_reader)
    {
      bookmarks_toggle(bookPath(), m_reader->bookTitle(), m_reader->currentSection(),
                       m_reader->currentPage(), m_reader->chapterOffset(),
                       (uint16_t)m_reader->bookProgressPermille());
      app.markDirty();
    }
    return UiEventResult::HANDLED;
  }
  if (id >= ID_BM_DEL_BASE && id < ID_BM_DEL_BASE + BM_ROWS)
  {
    const int k = m_page * BM_ROWS + (id - ID_BM_DEL_BASE);
    if (k >= 0 && k < m_count && m_map[k] >= 0 && m_map[k] < bookmarks_count())
      bookmarks_remove(m_map[k]);
    buildList();
    const int pages = m_count > 0 ? (m_count + BM_ROWS - 1) / BM_ROWS : 1;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_BM_ROW_BASE && id < ID_BM_ROW_BASE + BM_ROWS)
  {
    const int i = id - ID_BM_ROW_BASE;
    const int k = m_page * BM_ROWS + i;
    if (k < 0 || k >= m_count) return UiEventResult::HANDLED;
    const int bm = m_map[k];
    if (m_reader)
    {
      const BookmarkEntry &e = bookmark_at(bm);
      m_reader->jumpToBookmark(e.section, e.page, e.offset, e.permille);
      app.requestFullRefresh();
      /* 跳转后直接回到阅读页（书签面板 + 设置浮层一起收起），让阅读页重新成为栈顶推进排版。 */
      app.popToPage(m_reader);

    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult BookmarkPanelPage::onInput(UiApp &app, const UiInput &input)
{
  const int pages = m_count > 0 ? (m_count + BM_ROWS - 1) / BM_ROWS : 1;
  if (input.gesture == UiGesture::SWIPE_UP)
  {
    if (m_page + 1 < pages)
    {
      ++m_page;
      app.markDirtyTop();
    }
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    if (m_page > 0)
    {
      --m_page;
      app.markDirtyTop();
    }
    else
    {
      app.requestPop(1);
    }
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
/* ============================ 手势示例图页 ============================ */

/* 画 2px 虚线（真机墨水屏不支持线型，用短线段拼） */
static void guide_dash_h(Renderer *r, int x1, int x2, int y)
{
  for (int x = x1; x < x2; x += 18)
  {
    int w = x2 - x;
    if (w > 11) w = 11;
    r->fill_rect(x, y - 1, w, 2, Kk::INK);
  }
}

static void guide_dash_v(Renderer *r, int x, int y1, int y2)
{
  for (int y = y1; y < y2; y += 18)
  {
    int h = y2 - y;
    if (h > 11) h = 11;
    r->fill_rect(x - 1, y, 2, h, Kk::INK);
  }
}

void GridGuidePage::draw(UiApp &app, Renderer *r)
{
  (void)app;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::page_background(r);
  ui_gray_begin();
  Kk::nav_bar(r, "手势示例图", ID_GRID_BACK);

  /* 按屏幕真实比例 758×1024 画的矩形：宽 340 → 高 459（同比例）。 */
  const int x0 = 209, y0 = 176, w = 340;
  const int h = 459;
  const int x1 = x0 + w, y1 = y0 + h;
  /* 实际点击区域：列 758/3≈252，行 1024/3≈341；第三行左右各一半。 */
  const int c1 = x0 + w * 252 / 758;
  const int c2 = x0 + w * 504 / 758;
  const int r1 = y0 + h * 341 / 1024;
  const int r2 = y0 + h * 682 / 1024;
  const int ch = x0 + w / 2;

  ui_round_stroke_ring(r, x0, y0, w, h, 8, 2, Kk::INK);
  guide_dash_v(r, c1, y0, r2);
  guide_dash_v(r, c2, y0, r2);
  guide_dash_h(r, x0, x1, r1);
  guide_dash_h(r, x0, x1, r2);
  guide_dash_v(r, ch, r2, y1);

  /* 区域文字 */
  Kk::text_mid_c(r, (x0 + c1) / 2, (y0 + r1) / 2, "上一页", 22, true, Kk::INK);
  Kk::text_mid_c(r, (c1 + c2) / 2, (y0 + r1) / 2, "菜单", 22, true, Kk::INK);
  Kk::text_mid_c(r, (c2 + x1) / 2, (y0 + r1) / 2, "下一页", 22, true, Kk::INK);
  Kk::text_mid_c(r, (x0 + c1) / 2, (r1 + r2) / 2, "上一页", 22, true, Kk::INK);
  Kk::text_mid_c(r, (c1 + c2) / 2, (r1 + r2) / 2, "菜单", 22, true, Kk::INK);
  Kk::text_mid_c(r, (c2 + x1) / 2, (r1 + r2) / 2, "下一页", 22, true, Kk::INK);
  Kk::text_mid_c(r, (x0 + ch) / 2, (r2 + y1) / 2, "上一页", 22, true, Kk::INK);
  Kk::text_mid_c(r, (ch + x1) / 2, (r2 + y1) / 2, "下一页", 22, true, Kk::INK);

  /* 左右翻转开启时：左右两列对调（图中文字位置不变，下方说明提示） */
  Kk::text_mid_c(r, Kk::W / 2, y0 + h + 34, "矩形按屏幕 758×1024 真实比例绘制，虚线为点击区域", 22, false, Kk::INK);
  static const char *kNotes[3] = {
      "上两行：左 / 中 / 右 = 上一页 · 菜单 · 下一页",
      "第三行：左半上一页，右半下一页",
      "开启“左右翻转”后，左右两列对调。",
  };
  for (int i = 0; i < 3; ++i)
    Kk::text_mid_fit(r, 44, 700 + i * 38, 670, kNotes[i], 22, false, Kk::INK);
  ui_gray_end();
}

UiEventResult GridGuidePage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture;
  (void)x;
  (void)y;
  if (id == ID_GRID_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult GridGuidePage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_RIGHT || input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
