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
#include "refresh_preset.h"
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

  ID_REFRESH_PRESET_BASE = 3050, // 3050..3052 刷新预设 清晰/均衡/极速（翻页与显示 tab 共用）
  ID_AUTO_TURN = 3053,
  ID_TURN_MINUS = 3054,
  ID_TURN_PLUS = 3055,
  ID_FLIP_LEFT_NEXT = 3056,
  ID_VERT_SWIPE = 3057,
  ID_LONG_PRESS = 3058,
  ID_GRID_GUIDE = 3059,
  ID_MORE_STATS = 3060,

  ID_SIZE_PICK_BASE = 3070,    // 3070..3076 七档字号（即点即生效）

  ID_PRESET_BASE = 3080,       // 3080..3083 排版预设：标准 / 紧凑 / 大字 / 网文

  /* 高级排版子视图（排版 tab 内） */
  ID_ADVANCED_ROW = 3090,      // 高级排版入口行
  ID_EDGE_BASE = 3091,         // 3091..3093 字缘浓淡 浓墨/标准/锐利
  ID_HEADING_ALIGN_BASE = 3094,// 3094..3096 标题对齐 左/中/右
  ID_INDENT_ADJ_MINUS = 3097, ID_INDENT_ADJ_PLUS = 3098,
  ID_LETTER_MINUS = 3099, ID_LETTER_PLUS = 3100,
  ID_MARGIN4_BASE = 3101,      // 3101..3108 四边距 上/下/左/右 各 −/＋
  ID_ADV_PREV = 3110,          // 高级排版分页（13 行 × 80 装不下一屏，两段式）
  ID_ADV_NEXT = 3111,

  /* 书签面板 */
  ID_BM_BG = 3200,
  ID_BM_PANEL = 3201,
  ID_BM_CLOSE = 3202,
  ID_BM_TOGGLE = 3203,
  ID_BM_UNDO = 3204,           /* 删除撤销条「撤销」 */
  ID_BM_ROW_BASE = 3210,       // 3210..3214 一屏 5 行（点行 = 跳转）
  ID_BM_DEL_BASE = 3225,       // 3225..3231 每行「删除」按钮

  /* 手势示例图页 */
  ID_GRID_BACK = 3230,
};

const int TOP_Y = 880;             // 阅读工具栏底栏
const int TOP_H = 128;

/* 阅读设置（v4 字号/行高批次）：
 * 面板 x=40..718、顶 150、底 1008；内容贴边 40..718（行标签左缘 40、右值右缘 718），
 * 面板只用顶部 4px 主分隔与正文分界，不再画边框盒；
 * 标题行（四段文字 tab + 收起按钮）在 y=190..236，下划线 252；
 * 行从 260 起、行高 80（翻页 tab 9 行 = 720，260+720+24=1004 ≤ 1008）。
 * 高级排版 13 行 × 80 装不下：两段分页（8 + 5 + 分页行）。 */
const int TAB_X = Kk::MARGIN, TAB_Y = 924, TAB_W = Kk::CONTENT_W, TAB_H = 72;
const int SHEET_X = Kk::MARGIN, SHEET_W = Kk::CONTENT_W, SHEET_R = 0;   // 40..718，v4 方角
const int SHEET_TOP = 150, SHEET_BOTTOM_NEW = 1008;
const int PANEL_BOTTOM_PAD = 24;   /* 内容最后一行下方留白：面板按内容收紧，不再悬空 */
const int PANEL_PAD = 0;   /* 内容贴边：左缘 40 / 右缘 718 */
const int PANEL_X0 = SHEET_X + PANEL_PAD;              // 40
const int PANEL_X1 = SHEET_X + SHEET_W - PANEL_PAD;    // 718
const int TABROW_Y = 190, TABROW_H = 46;
const int ROW_Y0 = SHEET_TOP + 110;                    // 260
const int SHEET_BOTTOM = 908;      // 字号二级面板底边（下方留 16 给药丸导航）
const int BM_SHEET_BOTTOM = 1008;  // 书签面板无导航，落到安全底边
const int ROW_X0 = PANEL_X0, ROW_X1 = PANEL_X1;   /* 与面板内容边距同一体系 */
const int NEW_ROW_H = Kk::LIST_ROW_H;   // 80：与全站设置行一致
const int SIZE_OPT_TOP = 296;
const int BM_ROWS = 5;   /* 书签行 116（规格）后每页 5 条 */
const int BM_ROW_H = Kk::ROW_H_BOOKMARK;   // 116

const int kSizes[] = {24, 28, 32, 36, 40, 44, 48};
const int kSizeCount = 7;
const char *const kSizeLabels[] = {"24", "28", "32", "36", "40", "44", "48"};
const int kSpacings[] = {10, 12, 14, 16, 18, 20};
const int kSpacingCount = 6;
const int kParas[] = {0, 20, 30, 50, 80};
const int kParaCount = 5;
const int kIndents[] = {0, 1, 2, 3};
const int kIndentCount = 4;

/* 工具栏记住上次停留的 tab（本次开机内）：下次打开直接回到那一栏。 */
int s_last_toolbar_tab = 3;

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

/* v4：方角。填充 = 黑块；未填充 = 纸白 + 2px 方框（浮层与正文的分隔）。 */
void draw_box(Renderer *r, int x, int y, int w, int h, int radius, bool filled)
{
  (void)radius;
  if (filled)
  {
    r->fill_rect(x, y, w, h, Kk::INK);
  }
  else
  {
    r->fill_rect(x, y, w, h, Kk::PAPER);
    r->fill_rect(x, y, w, Kk::HAIR, Kk::INK);
    r->fill_rect(x, y + h - Kk::HAIR, w, Kk::HAIR, Kk::INK);
    r->fill_rect(x, y, Kk::HAIR, h, Kk::INK);
    r->fill_rect(x + w - Kk::HAIR, y, Kk::HAIR, h, Kk::INK);
  }
}

void draw_capsule(Renderer *r, int x, int y, int w, int h, const char *label, bool filled,
                  int px = Kk::T_VALUE)
{
  draw_box(r, x, y, w, h, h / 2, filled);
  if (filled)
    Kk::text_mid_crisp_c(r, x + w / 2, y + h / 2, label, px, true, Kk::PAPER);
  else
    Kk::text_mid_c(r, x + w / 2, y + h / 2, label, px, true, Kk::INK);
}

void row_divider(Renderer *r, int y)
{
  Kk::rule_row(r, ROW_X0, y - 1, ROW_X1 - ROW_X0);
}

/* ---- 面板（内容 80..678，行高 64）的控件 ---- */
void new_row_divider(Renderer *r, int y)
{
  Kk::rule_row(r, PANEL_X0, y - 1, PANEL_X1 - PANEL_X0);
}

/* v4 步进器：− 数值 ＋，只画字形，热区 72×72。 */
void new_stepper(Renderer *r, int cy, const char *value, int minus_id, int plus_id)
{
  const int plus_x = PANEL_X1 - 36;
  const int minus_x = plus_x - 220;
  Kk::icon(r, Kk::IC_MINUS, minus_x, cy, 24, Kk::INK);
  Kk::icon(r, Kk::IC_PLUS, plus_x, cy, 24, Kk::INK);
  Kk::text_mid_c(r, (plus_x + minus_x) / 2, cy, value, Kk::T_VALUE, true, Kk::INK);
  /* 脏区覆盖 −/数值/＋ 全宽：步进只改数值文字，面板其余部分不变
   * （正文重排在面板下方被盖住，顶部浮动栏不随步进变化）。 */
  if (minus_id > 0)
    g_ui_controls.add_region(minus_x - 36, cy - 36, 72, 72, minus_id, UI_CTL_TAP,
                             minus_x - 36, cy - 40, PANEL_X1 - (minus_x - 36), 80);
  if (plus_id > 0)
    g_ui_controls.add_region(plus_x - 36, cy - 36, 72, 72, plus_id, UI_CTL_TAP,
                             minus_x - 36, cy - 40, PANEL_X1 - (minus_x - 36), 80);
}

/* v4 分段（右对齐 PANEL_X1）：文字 + 选中下划线，高 42 */
void new_segmented(Renderer *r, int cy, const char **labels, int n, int sel, int cell_w,
                   int id_base)
{
  const int w = cell_w * n, h = 42;
  const int x = PANEL_X1 - w;
  const int y = cy - h / 2;
  r->fill_rect(x, y + h - Kk::HAIR, w, Kk::HAIR, Kk::INK);
  for (int i = 0; i < n; ++i)
  {
    const int cx = x + cell_w * i + cell_w / 2;
    const bool on = (i == sel);
    Kk::text_mid_c(r, cx, cy - 4, labels[i], Kk::T_SECONDARY, on, Kk::INK);
    if (on)
    {
      const int tw = Kk::text_width(r, labels[i], Kk::T_SECONDARY, true);
      r->fill_rect(cx - tw / 2, y + h - Kk::SEL_UNDER, tw, Kk::SEL_UNDER, Kk::INK);
    }
    if (id_base > 0)
      g_ui_controls.add(x + cell_w * i, y, cell_w, h, id_base + i, UI_CTL_TAP);
  }
}

/* v4 文字开关（右对齐 PANEL_X1） */
void new_toggle(Renderer *r, int cy, bool on)
{
  Kk::toggle(r, PANEL_X1, cy, on);
}

/* 刷新三档预设行 + 后果说明行：显示/翻页 tab 共用同一控件与同一状态。
 * 兼容模式开着时说明行明示去哪关，选预设不会悄悄改掉它。说明行常驻，
 * 切换档位不引起布局偏移。返回下一行 y。 */
int draw_refresh_preset_rows(Renderer *r, int y)
{
  const UiSettingsData &s = ui_settings();
  const int cy = y + NEW_ROW_H / 2;
  Kk::text_mid(r, PANEL_X0, cy, "刷新预设", Kk::T_ROW, true, Kk::INK);
  static const char *kPresets[3] = {"清晰", "均衡", "极速"};
  new_segmented(r, cy, kPresets, 3, refresh_preset_clamp(s.refresh_preset), 110,
                ID_REFRESH_PRESET_BASE);
  y += NEW_ROW_H;
  new_row_divider(r, y);
  static const char *kDesc[3] = {"每页清残影全刷，字缘最细致",
                                 "每 5 页清残影，自动波形（推荐）",
                                 "每 20 页清残影，快速波形，字缘略硬"};
  const char *hint = s.official_refresh
                         ? "兼容模式已开启，在设置的高级实验中关闭"
                         : kDesc[refresh_preset_clamp(s.refresh_preset)];
  Kk::text_mid(r, PANEL_X0, y + NEW_ROW_H / 2, hint, Kk::T_NOTE, false, Kk::G_SUB);
  y += NEW_ROW_H;
  new_row_divider(r, y);
  return y;
}

/* 带箭头行：值右对齐 + 箭头；箭头图形右缘贴 PANEL_X1，值右缘让开箭头 32 */
void new_link_value(Renderer *r, int cy, const char *value)
{
  const int val_right = PANEL_X1 - 32;
  text_mid_right_fit(r, val_right, cy, 300, value, Kk::T_VALUE, false, Kk::INK);
  /* 图标 20 右尖约在 cx+3 → cx = PANEL_X1 - 3 */
  Kk::icon(r, Kk::IC_CHEVRON_R, PANEL_X1 - 3, cy, 20, Kk::INK);
}

/* 阅读设置 / 字号二级面板的全局 sheet 外壳（底部 908，下方留给药丸导航）。 */
void draw_sheet_console(Renderer *r, int top, const char *title, bool back,
                        const char *right_label, int right_id, int back_id)
{
  /* 浮层下面是真实阅读页：先把面板以下的正文盖成纸白，和设计稿一致。 */
  r->fill_rect(0, top, Kk::W, Kk::H - top, Kk::PAPER);
  Kk::rule_main(r, SHEET_X, top, SHEET_W);
  g_ui_controls.add(SHEET_X, top, SHEET_W, SHEET_BOTTOM - top, ID_SET_PANEL, UI_CTL_TAP);
  int tx = ROW_X0;
  if (back)
  {
    Kk::icon(r, Kk::IC_CHEVRON_L, 64, top + 68, 24, Kk::INK);
    tx = 88;
    if (back_id > 0) g_ui_controls.add(SHEET_X, top, 150, 98, back_id, UI_CTL_TAP);
  }
  Kk::text_mid(r, tx, top + 68, title, Kk::T_SHEET_TITLE, true, Kk::INK);
  const int bw = 104, bh = 46;
  const int bx = SHEET_X + SHEET_W - 28 - bw;
  const int by = top + 45;
  draw_capsule(r, bx, by, bw, bh, right_label, false, Kk::T_VALUE);
  if (right_id > 0) g_ui_controls.add(bx, by, bw, bh, right_id, UI_CTL_TAP);
  Kk::rule_row(r, ROW_X0, top + 98 - 1, ROW_X1 - ROW_X0);
}

/* v4 底部一级目录：四项文字，选中加粗 + 下划线，顶部 2px 线贯通内容宽。 */
void draw_console_tabs(Renderer *r, int active)
{
  static const char *kTabs[4] = {"字体", "排版", "显示", "翻页"};
  Kk::rule_row(r, TAB_X, TAB_Y, TAB_W);
  const int cell = TAB_W / 4;
  for (int i = 0; i < 4; ++i)
  {
    const int x = TAB_X + cell * i;
    const int cx = x + cell / 2;
    const int cy = TAB_Y + TAB_H / 2;
    const bool on = (i == active);
    Kk::text_mid_c(r, cx, cy - 4, kTabs[i], Kk::T_TAB, on, Kk::INK);
    if (on)
    {
      const int tw = Kk::text_width(r, kTabs[i], Kk::T_TAB, true);
      r->fill_rect(cx - tw / 2, TAB_Y + TAB_H - Kk::SEL_UNDER, tw, Kk::SEL_UNDER, Kk::INK);
    }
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

ReaderToolbarPage::ReaderToolbarPage(PageReader *readerPage, bool full_page, int initial_tab)
    : m_page(readerPage), m_full_page(full_page),
      m_tab(initial_tab >= 0 && initial_tab <= 3 ? initial_tab : s_last_toolbar_tab)
{
}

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
  if (m_view == VIEW_SETTINGS && m_advanced)
  {
    m_advanced = false;
    app.markDirty();
  }
  else if (m_view == VIEW_SETTINGS)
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
  if (m_full_page)
  {
    /* 整页形态：面板上方是标题/返回（与系统设置子页同款），内容与浮层共用。 */
    Kk::nav_bar(r, "阅读设置", ID_SET_BACK);
  }
  else if (m_page)
  {
    /* 顶部浮动栏随阅读设置浮层出现：正常阅读时阅读页全屏，不画返回栏。 */
    ui_draw_reader_top_bar(r, m_page);
  }
  ui_gray_end();
}

int ReaderToolbarPage::settingsRowCount(int tab) const
{
  if (tab == 0) return 3;                   // 字号/阅读字体/字重
  if (tab == 1) return m_advanced ? 9 : 4;  // 高级排版两段分页：8 行 + 分页行（第 2 段 5 行 + 分页行，面板高不变防跳动）
  if (tab == 2) return 6;                   // 刷新预设+说明/书内图片/全屏沉浸/原书样式/阅读线
  return m_full_page ? 8 : 9;               // 翻页：预设+说明/自动/间隔/手势x3/示例（+统计，整页无书上下文不显示）
}

/* 阅读设置面板（v4）：浮层与整页共用。
 * 面板 40..718 × 150..1008，方角；标题行四段文字标签 + 收起/返回按钮；
 * 点 tab 切换分栏，改动即时生效。 */
void ReaderToolbarPage::drawSettings(Renderer *r)
{
  static const char *kTabs[4] = {"字体", "排版", "显示", "翻页"};
  const int tab = (m_tab >= 0 && m_tab <= 3) ? m_tab : 3;
  g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_SET_BG, UI_CTL_TAP);

  /* 先把状态栏以下盖成纸白，再按内容高度画面板 */
  r->fill_rect(0, Kk::STATUS_H, Kk::W, Kk::H - Kk::STATUS_H, Kk::PAPER);
  const int rows = settingsRowCount(tab);
  int bottom = ROW_Y0 + rows * NEW_ROW_H + PANEL_BOTTOM_PAD;
  if (bottom > SHEET_BOTTOM_NEW) bottom = SHEET_BOTTOM_NEW;
  Kk::rule_main(r, SHEET_X, SHEET_TOP, SHEET_W);
  g_ui_controls.add(SHEET_X, SHEET_TOP, SHEET_W, bottom - SHEET_TOP, ID_SET_PANEL, UI_CTL_TAP);

  /* 标题行：四段文字标签（选中加粗 + 下划线）+ 右侧收起/返回按钮 */
  for (int i = 0; i < 4; ++i)
  {
    const int x = PANEL_X0 + i * 128;
    const bool on = (i == tab);
    Kk::text_mid_c(r, x + 58, TABROW_Y + TABROW_H / 2 - 4, kTabs[i], Kk::T_TAB, on, Kk::INK);
    if (on)
    {
      const int tw = Kk::text_width(r, kTabs[i], Kk::T_TAB, true);
      r->fill_rect(x + 58 - tw / 2, TABROW_Y + TABROW_H - Kk::SEL_UNDER, tw,
                   Kk::SEL_UNDER, Kk::INK);
    }
    g_ui_controls.add(x - 4, TABROW_Y - 4, 124, TABROW_H + 8, ID_TAB_BASE + i, UI_CTL_TAP);
  }
  {
    const int bw = 104, bh = 46;
    const int bx = PANEL_X1 - bw, by = TABROW_Y;
    draw_capsule(r, bx, by, bw, bh, m_full_page ? "返回" : "收起", false, Kk::T_VALUE);
    g_ui_controls.add(bx, by, bw, bh, ID_SET_CLOSE, UI_CTL_TAP);
  }
  new_row_divider(r, TABROW_Y + 62);

  if (tab == 0)
    drawSettingsTabFont(r, SHEET_TOP);
  else if (tab == 1 && m_advanced)
    drawAdvancedTypeset(r, SHEET_TOP);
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
  /* 1) 字号：加减步进 + 点整行打开二级选项（高频，tab 首行） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "字号", Kk::T_ROW, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
    new_stepper(r, cy, vb, ID_SIZE_MINUS, ID_SIZE_PLUS);
    g_ui_controls.add(LX0, y, 200, RH, ID_SIZE_ROW, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 阅读字体：带箭头行 → 字体选择页 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "阅读字体", Kk::T_ROW, true, Kk::INK);
    new_link_value(r, cy, reading_settings_get_font_name());
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_FONT_ROW, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 字重：细 / 中 / 粗（抗锯齿/笔画微调等专家项在排版→高级排版） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "字重", Kk::T_ROW, true, Kk::INK);
    static const char *kBoldLabels[3] = {"细", "中", "粗"};
    const int sel = clamp_int(reading_settings_get_bold(), 0, 2);
    new_segmented(r, cy, kBoldLabels, 3, sel, 96, ID_BOLD_BASE);
  }
}

void ReaderToolbarPage::drawSettingsTabLayout(Renderer *r, int top)
{
  (void)top;
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 0) 排版预设：主入口，一键套用常用组合 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "排版预设", Kk::T_ROW, true, Kk::INK);
    static const char *kPresets[4] = {"标准", "紧凑", "大字", "网文"};
    const int sel = reading_settings_match_preset();
    new_segmented(r, cy, kPresets, 4, sel, 88, ID_PRESET_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 1) 行距（高频，紧随预设） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "行距", Kk::T_ROW, true, Kk::INK);
    const int sp = reading_settings_get_spacing();
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d.%d", sp / 10, sp % 10);
    new_stepper(r, cy, vb, ID_SPACING_MINUS, ID_SPACING_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 边距（单值：左右同调；四边独立在高级排版） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "边距", Kk::T_ROW, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin_left());
    new_stepper(r, cy, vb, ID_MARGIN_MINUS, ID_MARGIN_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 高级排版入口：专家项都在子视图里，日常面不占行 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "高级排版", Kk::T_ROW, true, Kk::INK);
    new_link_value(r, cy, "");
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_ADVANCED_ROW, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
}

/* 高级排版子视图：专家项集中一区，日常 tab 只留高频项。
 * 13 行 × 80 装不下一屏（260 起仅容 9 行），两段分页：第 1 段 8 行
 * （笔画微调..段首缩进），第 2 段 5 行（边距模式 + 四边距），末尾分页行。
 * 两段面板高一致（9 行），翻段不引起布局偏移。 */
void ReaderToolbarPage::drawAdvancedTypeset(Renderer *r, int top)
{
  (void)top;
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;   /* 80：与四 tab 同一行高 */
  const int LX0 = PANEL_X0;
  char vb[24];
  if (m_adv_page < 0) m_adv_page = 0;
  if (m_adv_page > 1) m_adv_page = 1;
  int adv_idx = 0;
  auto adv_show = [&](int i) { return (i < 8) == (m_adv_page == 0); };
  /* 1) 笔画微调 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "笔画微调", Kk::T_ROW, true, Kk::INK);
    const int fine = reading_settings_get_stroke_fine();
    if (fine >= 0) rt_snprintf(vb, sizeof(vb), "+%d", fine);
    else rt_snprintf(vb, sizeof(vb), "%d", fine);
    new_stepper(r, cy, vb, ID_FINE_MINUS, ID_FINE_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 2) 字缘浓淡 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "字缘浓淡", Kk::T_ROW, true, Kk::INK);
    static const char *kEdge[3] = {"浓墨", "标准", "锐利"};
    new_segmented(r, cy, kEdge, 3, clamp_int(reading_settings_get_edge(), 0, 2), 96,
                  ID_EDGE_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 抗锯齿 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "抗锯齿", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_antialias() != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_AA, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 4) 标题对齐 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "标题对齐", Kk::T_ROW, true, Kk::INK);
    static const char *kAlign[3] = {"左", "中", "右"};
    new_segmented(r, cy, kAlign, 3,
                  clamp_int(reading_settings_get_heading_align(), 0, 2), 96,
                  ID_HEADING_ALIGN_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 5) 缩进微调 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "缩进微调", Kk::T_ROW, true, Kk::INK);
    rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_indent_adjust());
    new_stepper(r, cy, vb, ID_INDENT_ADJ_MINUS, ID_INDENT_ADJ_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 6) 字间距 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "字间距", Kk::T_ROW, true, Kk::INK);
    rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_letter());
    new_stepper(r, cy, vb, ID_LETTER_MINUS, ID_LETTER_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 段距 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "段距", Kk::T_ROW, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d%%", reading_settings_get_para());
    new_stepper(r, cy, vb, ID_PARA_MINUS, ID_PARA_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 段首缩进 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "段首缩进", Kk::T_ROW, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d 字", clamp_int(reading_settings_get_indent(), 0, 3));
    new_stepper(r, cy, vb, ID_INDENT_MINUS, ID_INDENT_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 7) 边距模式 */
  if (adv_show(adv_idx++))
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "边距模式", Kk::T_ROW, true, Kk::INK);
    static const char *kModes[2] = {"等宽", "自定义"};
    const int sel = reading_settings_get_equal_margins() ? 0 : 1;
    new_segmented(r, cy, kModes, 2, sel, 110, ID_MARGIN_MODE_BASE);
    y += RH;
    new_row_divider(r, y);
  }
  /* 8-11) 四边距独立（上/下/左/右）：整组在第 2 段 */
  if (adv_show(adv_idx++))
  {
    static const char *kLabels[4] = {"上边距", "下边距", "左边距", "右边距"};
    const int vals[4] = {reading_settings_get_margin_top(),
                         reading_settings_get_margin_bottom(),
                         reading_settings_get_margin_left(),
                         reading_settings_get_margin_right()};
    for (int i = 0; i < 4; ++i)
    {
      const int cy = y + RH / 2;
      Kk::text_mid(r, LX0, cy, kLabels[i], Kk::T_ROW, true, Kk::INK);
      rt_snprintf(vb, sizeof(vb), "%d", vals[i]);
      new_stepper(r, cy, vb, ID_MARGIN4_BASE + i * 2, ID_MARGIN4_BASE + i * 2 + 1);
      y += RH;
      if (i < 3) new_row_divider(r, y);
    }
  }
  /* 分页行：上一段 / 下一段 + 段码，行高与设置行一致 */
  {
    const int py = ROW_Y0 + 8 * RH;
    const int cy = py + RH / 2;
    Kk::rule_row(r, PANEL_X0, py - 1, PANEL_X1 - PANEL_X0);
    if (m_adv_page > 0)
    {
      Kk::text_mid(r, LX0, cy, "‹ 上一段", Kk::T_ROW, true, Kk::INK);
      g_ui_controls.add(LX0, py, 220, RH, ID_ADV_PREV, UI_CTL_TAP);
    }
    char pg[16];
    rt_snprintf(pg, sizeof(pg), "%d / 2", m_adv_page + 1);
    Kk::text_mid_c(r, Kk::W / 2, cy, pg, Kk::T_SECONDARY, false, Kk::INK);
    if (m_adv_page < 1)
    {
      Kk::text_mid_r(r, PANEL_X1, cy, "下一段 ›", Kk::T_ROW, true, Kk::INK);
      g_ui_controls.add(PANEL_X1 - 220, py, 220, RH, ID_ADV_NEXT, UI_CTL_TAP);
    }
  }
}

void ReaderToolbarPage::drawSettingsTabDisplay(Renderer *r, int top)
{
  (void)top;
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 1) 刷新预设（与翻页 tab 同一控件/状态）+ 说明行 */
  y = draw_refresh_preset_rows(r, y);
  /* 2) 书内图片 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "书内图片", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_book_images() != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_BOOK_IMAGES, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 全屏沉浸 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "全屏沉浸", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_immersive() != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_IMMERSIVE, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 4) 原书样式 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "原书样式", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, reading_settings_get_original_style() != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_ORIGINAL, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 5) 阅读线 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "阅读线", Kk::T_ROW, true, Kk::INK);
    static const char *kLines[3] = {"无", "虚线", "点线"};
    const int sel = clamp_int(reading_settings_get_reading_line(), 0, 2);
    new_link_value(r, cy, kLines[sel]);
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_READING_LINE, UI_CTL_TAP);
  }
}

void ReaderToolbarPage::drawSettingsTabTurn(Renderer *r, int top)
{
  (void)top;
  UiSettingsData &s = ui_settings();
  int y = ROW_Y0;
  const int RH = NEW_ROW_H;
  const int LX0 = PANEL_X0;
  /* 1) 刷新预设（与显示 tab 同一控件/状态）+ 说明行。
   * 旧的翻页效果/全刷间隔控件已移除，底层参数由预设统一驱动。 */
  y = draw_refresh_preset_rows(r, y);
  /* 2) 自动翻页 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "自动翻页", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, s.auto_turn != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_AUTO_TURN, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 3) 翻页间隔（5 秒一档） */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "翻页间隔", Kk::T_ROW, true, Kk::INK);
    char vb[24];
    rt_snprintf(vb, sizeof(vb), "%d 秒", s.turn_sec);
    new_stepper(r, cy, vb, ID_TURN_MINUS, ID_TURN_PLUS);
    y += RH;
    new_row_divider(r, y);
  }
  /* 4) 左右翻转 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "左右翻转", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, s.flip_left_next != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_FLIP_LEFT_NEXT, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 5) 上下滑动翻页 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "上下滑动翻页", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, s.vert_swipe_page != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_VERT_SWIPE, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 6) 长按呼出菜单 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "长按呼出菜单", Kk::T_ROW, true, Kk::INK);
    new_toggle(r, cy, s.long_press_menu != 0);
    g_ui_controls.add_region(LX0, y, PANEL_X1 - LX0, RH, ID_LONG_PRESS, UI_CTL_TAP,
                             PANEL_X1 - 96, y, 96, RH);
    y += RH;
    new_row_divider(r, y);
  }
  /* 7) 手势示例图 */
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "手势示例图", Kk::T_ROW, true, Kk::INK);
    new_link_value(r, cy, "");
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_GRID_GUIDE, UI_CTL_TAP);
    y += RH;
    new_row_divider(r, y);
  }
  /* 8) 阅读统计（整页形态没有当前书，不显示此行） */
  if (!m_full_page)
  {
    const int cy = y + RH / 2;
    Kk::text_mid(r, LX0, cy, "阅读统计", Kk::T_ROW, true, Kk::INK);
    new_link_value(r, cy, "");
    g_ui_controls.add(LX0, y, PANEL_X1 - LX0, RH, ID_MORE_STATS, UI_CTL_TAP);
  }
}

void ReaderToolbarPage::drawSizeOptions(Renderer *r)
{
  const int top = SIZE_OPT_TOP;
  g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_SET_BG, UI_CTL_TAP);
  draw_sheet_console(r, top, "字号", true, "返回", ID_SET_BACK, ID_SET_BACK);

  /* 七档字号：文字标签，选中加粗 + 下划线 */
  const int sx = Kk::MARGIN, sy = top + 126, sw = Kk::CONTENT_W, sh = 64;
  Kk::rule_row(r, sx, sy + sh - Kk::HAIR, sw);
  for (int i = 0; i < kSizeCount; ++i)
  {
    const int x0 = sx + sw * i / kSizeCount;
    const int x1 = sx + sw * (i + 1) / kSizeCount;
    const bool on = (kSizes[i] == m_size_pick);
    const int cx = (x0 + x1) / 2;
    Kk::text_mid_c(r, cx, sy + sh / 2 - 4, kSizeLabels[i], Kk::T_TAB, on, Kk::INK);
    if (on)
    {
      const int tw = Kk::text_width(r, kSizeLabels[i], Kk::T_TAB, true);
      r->fill_rect(cx - tw / 2, sy + sh - Kk::SEL_UNDER, tw, Kk::SEL_UNDER, Kk::INK);
    }
    g_ui_controls.add(x0, sy, x1 - x0, sh, ID_SIZE_PICK_BASE + i, UI_CTL_TAP);
  }

  /* 预览卡片 */
  const int px = Kk::MARGIN, py = sy + 86, pw = Kk::CONTENT_W, ph = 232;
  draw_box(r, px, py, pw, ph, 20, false);
  char head[48];
  rt_snprintf(head, sizeof(head), "预览 · 字号 %d", m_size_pick);
  Kk::text_mid(r, px + 28, py + 35, head, Kk::T_ROW_DENSE, true, Kk::INK);
  static const char *kPrev[3] = {
      "陈皮安收起柴刀，",
      "抬头望了一眼天色。",
      "山路上已经聚了不少赶考的少年。",
  };
  const int line_cy[3] = {py + 91, py + 143, py + 195};
  for (int i = 0; i < 3; ++i)
    Kk::text_mid_fit(r, px + 28, line_cy[i], pw - 56, kPrev[i], m_size_pick, false, Kk::INK);

  /* 即点即生效，无取消/确定：点上方字号立即套用，返回即回字体 tab。 */
  Kk::text_mid_c(r, Kk::W / 2, py + ph + 44, "点选字号立即生效", Kk::T_NOTE, false, Kk::G_SUB);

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
    const bool changed = (m_view != VIEW_SETTINGS || m_tab != t || m_advanced);
    m_view = VIEW_SETTINGS;
    m_advanced = false;
    m_tab = t;
    s_last_toolbar_tab = t;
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
    if (id >= ID_SIZE_PICK_BASE && id < ID_SIZE_PICK_BASE + kSizeCount)
    {
      /* 即点即生效：不再有取消/确定，预览随选择实时更新。 */
      m_size_pick = kSizes[id - ID_SIZE_PICK_BASE];
      reading_settings_set_size(m_size_pick);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  /* 刷新预设：显示/翻页 tab 共用，选档即套用（兼容模式状态不动）。 */
  if (id >= ID_REFRESH_PRESET_BASE && id < ID_REFRESH_PRESET_BASE + 3)
  {
    refresh_preset_apply(id - ID_REFRESH_PRESET_BASE);
    app.markDirty();
    return UiEventResult::HANDLED;
  }

  UiSettingsData &s = ui_settings();
  if (m_tab == 0)
  {
    /* 字体：字号 / 阅读字体 / 字重（专家项在排版→高级排版） */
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
  }
  else if (m_tab == 1)
  {
    /* 排版日常：预设 / 行距 / 边距 / 高级排版入口；其余排版项在高级排版子视图 */
    if (m_advanced)
    {
      if (id == ID_ADV_PREV || id == ID_ADV_NEXT)
      {
        m_adv_page += (id == ID_ADV_NEXT) ? 1 : -1;
        if (m_adv_page < 0) m_adv_page = 0;
        if (m_adv_page > 1) m_adv_page = 1;
        app.requestSmallClean();
        app.markDirty();
        return UiEventResult::HANDLED;
      }
      bool changed = true;
      if (id == ID_AA) reading_settings_toggle_antialias();
      else if (id == ID_FINE_MINUS) reading_settings_step_stroke_fine(-1);
      else if (id == ID_FINE_PLUS) reading_settings_step_stroke_fine(1);
      else if (id >= ID_EDGE_BASE && id < ID_EDGE_BASE + 3)
        reading_settings_set_edge(id - ID_EDGE_BASE);
      else if (id >= ID_HEADING_ALIGN_BASE && id < ID_HEADING_ALIGN_BASE + 3)
        reading_settings_set_heading_align(id - ID_HEADING_ALIGN_BASE);
      else if (id == ID_INDENT_ADJ_MINUS) reading_settings_step_indent_adjust(-1);
      else if (id == ID_INDENT_ADJ_PLUS) reading_settings_step_indent_adjust(1);
      else if (id == ID_PARA_MINUS) stepPara(-1);
      else if (id == ID_PARA_PLUS) stepPara(1);
      else if (id == ID_INDENT_MINUS) stepIndent(-1);
      else if (id == ID_INDENT_PLUS) stepIndent(1);
      else if (id == ID_LETTER_MINUS) reading_settings_step_letter(-1);
      else if (id == ID_LETTER_PLUS) reading_settings_step_letter(1);
      else if (id >= ID_MARGIN4_BASE && id < ID_MARGIN4_BASE + 8)
        reading_settings_step_margin((id - ID_MARGIN4_BASE) / 2,
                                     (id - ID_MARGIN4_BASE) % 2 ? 1 : -1);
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
      return UiEventResult::IGNORED;
    }
    if (id == ID_ADVANCED_ROW)
    {
      m_advanced = true;
      m_adv_page = 0;
      app.requestSmallClean();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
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
    if (id == ID_MARGIN_MINUS || id == ID_MARGIN_PLUS)
    {
      stepMarginPair(id == ID_MARGIN_PLUS ? 1 : -1);
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
  }
  else if (m_tab == 2)
  {
    /* 显示：刷新预设（上方共用）/ 书内图片 / 全屏沉浸 / 原书样式 / 阅读线 */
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
    if (id == ID_ORIGINAL)
    {
      reading_settings_toggle_original_style();
      reading_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_READING_LINE)
    {
      openReadingLinePicker(app);
      return UiEventResult::HANDLED;
    }
  }
  else if (m_tab == 3)
  {
    /* 翻页：刷新预设（上方共用）/ 自动翻页 / 翻页间隔 / 手势 / 手势示例图 */
    if (id == ID_AUTO_TURN)
    {
      s.auto_turn = s.auto_turn ? 0 : 1;
      ui_settings_save_deferred();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_TURN_MINUS || id == ID_TURN_PLUS)
    {
      /* 5 秒一档：5/10/.../60 */
      if (id == ID_TURN_MINUS && s.turn_sec > 5) s.turn_sec -= 5;
      if (id == ID_TURN_PLUS && s.turn_sec < 60) s.turn_sec += 5;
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
  Kk::rule_main(r, SHEET_X, top, SHEET_W);
  g_ui_controls.add(SHEET_X, top, SHEET_W, BM_SHEET_BOTTOM - top, ID_BM_PANEL, UI_CTL_TAP);

  /* 标题 + 收起 */
  Kk::text_mid(r, ROW_X0, top + 68, "书签", Kk::T_SHEET_TITLE, true, Kk::INK);
  const int close_x = SHEET_X + SHEET_W - 28 - 104;
  const int close_y = top + 45;
  draw_capsule(r, close_x, close_y, 104, 46, "收起", false, Kk::T_VALUE);
  g_ui_controls.add(close_x, close_y, 104, 46, ID_BM_CLOSE, UI_CTL_TAP);
  Kk::rule_row(r, ROW_X0, top + 98 - 1, ROW_X1 - ROW_X0);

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
  Kk::text_mid(r, ROW_X0, y + 30, "本页书签", Kk::T_ROW, true, Kk::INK);
  char sub[64];
  rt_snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页", cur_sec + 1, cur_page + 1);
  Kk::text_mid(r, ROW_X0, y + 66, sub, Kk::T_SECONDARY, false, Kk::INK);
  {
    const int cy = y + 44;
    const int bw = marked ? 140 : 184;
    const int bx = ROW_X1 - bw;
    const int by = cy - 24;
    draw_capsule(r, bx, by, bw, 48, marked ? "取消标记" : "添加本页书签", !marked, Kk::T_VALUE);
    g_ui_controls.add(bx, by, bw, 48, ID_BM_TOGGLE, UI_CTL_TAP);
  }
  y += 86;
  row_divider(r, y);

  Kk::text_mid(r, ROW_X0, y + 30, "全部书签", Kk::T_NOTE, true, Kk::INK);
  y += 38;

  if (m_count == 0)
  {
    Kk::text_mid_c(r, Kk::W / 2, y + 40, "还没有书签", Kk::T_ROW_DENSE, false, Kk::INK);
    Kk::text_mid_c(r, Kk::W / 2, y + 80, "点上方“添加本页书签”记录当前页", Kk::T_NOTE, false, Kk::INK);
  }

  /* 每条书签整行点击跳转，右侧只留行内文字「删除」（v4：不设重复的跳转按钮）。 */
  const int btn_w = 88, btn_h = 80;   /* 删除热区：左内边距 32 + 上下各 24（规格） */
  const int del_x = ROW_X1 - btn_w;
  const int body_right = del_x - 12;
  for (int i = 0; i < vis; ++i)
  {
    const int k = m_page * BM_ROWS + i;
    if (k >= m_count) break;
    const int bm = m_map[k];
    const BookmarkEntry &e = bookmark_at(bm);
    const int ry = y + i * BM_ROW_H;
    const bool hl = (cur_idx >= 0 && bm == cur_idx);

    if (hl) r->fill_rect(ROW_X0 - 16, ry + 20, Kk::SEL_BAR, BM_ROW_H - 40, Kk::INK);   /* 当前页左竖线：边距内侧，不压文字、不移位 */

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
    const int ty = ry + 40;
    const int sy2 = ry + 82;
    Kk::text_mid_fit(r, ROW_X0, ty, max_w, title, Kk::T_ROW, true, Kk::INK);

    char sub2[80];
    rt_snprintf(sub2, sizeof(sub2), "第 %d 章 · 第 %d 页 · %s", e.section + 1, e.page + 1, pct);
    Kk::text_mid_fit(r, ROW_X0, sy2, max_w, sub2, Kk::T_SECONDARY, hl, Kk::INK);

    const int by = ry + (BM_ROW_H - btn_h) / 2;
    Kk::text_mid_r(r, ROW_X1, ry + BM_ROW_H / 2, "删除", Kk::T_SECONDARY, false, Kk::INK);

    g_ui_controls.add(ROW_X0 - 4, ry, ROW_X1 - ROW_X0 + 8, BM_ROW_H, ID_BM_ROW_BASE + i, UI_CTL_TAP);
    g_ui_controls.add(del_x, by, btn_w, btn_h, ID_BM_DEL_BASE + i, UI_CTL_TAP);
    if (i < vis - 1) row_divider(r, ry + BM_ROW_H);
  }

  /* 删除撤销条贴面板底 928..1008（行列表底边 876，不移位）；
   * 显示期间页码行让位，避免与撤销条重叠。 */
  m_undo_shown = bookmarks_undo_pending();
  if (pages > 1 && !m_undo_shown)
  {
    char pg[64];
    rt_snprintf(pg, sizeof(pg), "第 %d / %d 页 · 上下滑动翻页", m_page + 1, pages);
    Kk::text_mid_c(r, Kk::W / 2, y + vis * BM_ROW_H + 40, pg, Kk::T_SECONDARY, false, Kk::INK);
  }
  if (m_undo_shown)
    Kk::undo_bar(r, BM_SHEET_BOTTOM - Kk::ROW_H, ID_BM_UNDO, bookmarks_undo_only_latest());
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
  if (id == ID_BM_UNDO)
  {
    bookmarks_undo_remove();   /* 按原下标插回，顺序不变 */
    buildList();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_BM_DEL_BASE && id < ID_BM_DEL_BASE + BM_ROWS)
  {
    const int k = m_page * BM_ROWS + (id - ID_BM_DEL_BASE);
    if (k >= 0 && k < m_count && m_map[k] >= 0 && m_map[k] < bookmarks_count())
      bookmarks_remove_undoable(m_map[k]);   /* 立即落盘 + 5 秒撤销条 */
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
      bookmarks_undo_clear();   /* 翻页即作废撤销 */
      ++m_page;
      app.markDirtyTop();
    }
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    if (m_page > 0)
    {
      bookmarks_undo_clear();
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

void BookmarkPanelPage::leave(UiApp &app)
{
  (void)app;
  bookmarks_undo_clear();   /* 离开面板即作废撤销 */
}

void BookmarkPanelPage::onPoll(UiApp &app)
{
  if (m_undo_shown && !bookmarks_undo_pending())
  {
    m_undo_shown = false;
    app.markDirtyTop();   /* 5 秒到期，撤下撤销条 */
  }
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

  ui_round_stroke_ring(r, x0, y0, w, h, 0, 2, Kk::INK);
  guide_dash_v(r, c1, y0, r2);
  guide_dash_v(r, c2, y0, r2);
  guide_dash_h(r, x0, x1, r1);
  guide_dash_h(r, x0, x1, r2);
  guide_dash_v(r, ch, r2, y1);

  /* 区域文字 */
  Kk::text_mid_c(r, (x0 + c1) / 2, (y0 + r1) / 2, "上一页", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (c1 + c2) / 2, (y0 + r1) / 2, "菜单", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (c2 + x1) / 2, (y0 + r1) / 2, "下一页", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (x0 + c1) / 2, (r1 + r2) / 2, "上一页", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (c1 + c2) / 2, (r1 + r2) / 2, "菜单", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (c2 + x1) / 2, (r1 + r2) / 2, "下一页", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (x0 + ch) / 2, (r2 + y1) / 2, "上一页", Kk::T_ROW_DENSE, true, Kk::INK);
  Kk::text_mid_c(r, (ch + x1) / 2, (r2 + y1) / 2, "下一页", Kk::T_ROW_DENSE, true, Kk::INK);

  /* 左右翻转开启时：左右两列对调（图中文字位置不变，下方说明提示） */
  Kk::text_mid_c(r, Kk::W / 2, y0 + h + 38, "矩形按屏幕 758×1024 真实比例绘制，虚线为点击区域", Kk::T_NOTE, false, Kk::INK);
  static const char *kNotes[3] = {
      "上两行：左 / 中 / 右 = 上一页 · 菜单 · 下一页",
      "第三行：左半上一页，右半下一页",
      "开启“左右翻转”后，左右两列对调。",
  };
  for (int i = 0; i < 3; ++i)
    Kk::text_mid_fit(r, Kk::MARGIN, 712 + i * 42, Kk::CONTENT_W, kNotes[i], Kk::T_NOTE, false, Kk::INK);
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
