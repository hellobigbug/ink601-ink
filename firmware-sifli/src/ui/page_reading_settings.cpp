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

namespace
{
const int ID_EXIT = 540;
const int ID_FONT = 541;
const int ID_SIZE_MINUS = 542, ID_SIZE_PLUS = 543;
const int ID_SPACING_MINUS = 544, ID_SPACING_PLUS = 545;
const int ID_MARGIN_MINUS = 546, ID_MARGIN_PLUS = 547;
const int ID_BOLD_MINUS = 548, ID_BOLD_PLUS = 549;
const int ID_FONT_ITEM_BASE = 580;
const int ID_TAB_BASE = 600;
const int ID_LETTER_MINUS = 650, ID_LETTER_PLUS = 651;
const int ID_PARA_MINUS = 652, ID_PARA_PLUS = 653;
const int ID_IMAGES = 654, ID_IMMERSIVE = 655;
const int ID_AUTO_TURN = 656;
const int ID_TURN_MINUS = 657, ID_TURN_PLUS = 658;
const int ID_PAGE_WIPE_MINUS = 659, ID_PAGE_WIPE_PLUS = 660;
const int ID_EDGE_MINUS = 661, ID_EDGE_PLUS = 662;
const int ID_FINE_MINUS = 663, ID_FINE_PLUS = 664;
const int ID_AA = 665;
const int ID_LINE_MINUS = 666, ID_LINE_PLUS = 667;

const int M = 32;
const int CW = Kk::W - 2 * M;
const int LIST_Y = 172;
const int FONT_ROWS = 6;
const int SETTING_ROW_H = 119;

/* 两端仍可点按：步进 API 会在边界钳制。虚线边框标明边界状态。 */
void step_button(Renderer *r, int x, int y, Kk::Icon ic, int id, bool at_limit)
{
  const int w = 68, h = 56;
  if (at_limit)
  {
    for (int dx = 0; dx < w; dx += 8)
    {
      const int len = dx + 4 <= w ? 4 : w - dx;
      r->fill_rect(x + dx, y, len, Kk::HAIR, Kk::INK);
      r->fill_rect(x + dx, y + h - Kk::HAIR, len, Kk::HAIR, Kk::INK);
    }
    for (int dy = 0; dy < h; dy += 8)
    {
      const int len = dy + 4 <= h ? 4 : h - dy;
      r->fill_rect(x, y + dy, Kk::HAIR, len, Kk::INK);
      r->fill_rect(x + w - Kk::HAIR, y + dy, Kk::HAIR, len, Kk::INK);
    }
  }
  else Kk::outline(r, x, y, w, h, Kk::R_SMALL, Kk::HAIR);
  Kk::icon(r, ic, x + w / 2, y + h / 2, 24, Kk::INK);
  g_ui_controls.add(x, y, w, h, id, UI_CTL_TAP);
}

void step_row(Renderer *r, int ry, const char *label, const char *caption, const char *value,
              int minus_id, int plus_id, bool at_min, bool at_max)
{
  const int cy = ry + 58;
  Kk::text(r, M, ry + 23, label, Kk::T_TITLE3, true, Kk::INK);
  Kk::text(r, M, ry + 54, caption, Kk::T_FOOTNOTE, false, Kk::INK);
  step_button(r, 454, cy - 28, Kk::IC_MINUS, minus_id, at_min);
  Kk::text_c(r, 590, cy - Kk::T_TITLE3 / 2, value, Kk::T_TITLE3, true, Kk::INK);
  step_button(r, 658, cy - 28, Kk::IC_PLUS, plus_id, at_max);
  r->fill_rect(M, ry + SETTING_ROW_H - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
}

void toggle_row_at(Renderer *r, int ry, const char *label, bool on, int id)
{
  const int cy = ry + SETTING_ROW_H / 2;
  Kk::text(r, M, cy - Kk::T_TITLE3 / 2, label, Kk::T_TITLE3, true, Kk::INK);
  Kk::toggle(r, Kk::W - M, cy, on);
  g_ui_controls.add(M, ry, CW, SETTING_ROW_H, id, UI_CTL_TAP);
  r->fill_rect(M, ry + SETTING_ROW_H - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
}

void toggle_row(Renderer *r, int i, const char *label, bool on, int id)
{
  toggle_row_at(r, LIST_Y + i * SETTING_ROW_H, label, on, id);
}

/* 排版页底部预览卡：按当前行距/段距/字重展示示例，改设置后立即可见。 */
void draw_layout_preview(Renderer *r)
{
  const int y = LIST_Y + 4 * SETTING_ROW_H + 10;   /* 658 */
  const int h = 252;                               /* 到 910 */
  Kk::fill(r, M, y, CW, h, 18, Kk::PAPER);
  Kk::outline(r, M, y, CW, h, 18, Kk::HAIR);
  Kk::text(r, M + 22, y + 16, "排版预览", Kk::T_FOOTNOTE, false, Kk::INK);
  char info[64];
  rt_snprintf(info, sizeof(info), "行距 %.1fx · 字距 %d · 段距 %d%%",
              reading_settings_get_spacing() / 10.0f, reading_settings_get_letter(),
              reading_settings_get_para());
  Kk::text_r(r, M + CW - 22, y + 16, info, Kk::T_FOOTNOTE, false, Kk::INK);

  int px = reading_settings_get_size();
  if (px > 32) px = 32;
  if (px < 22) px = 22;
  const bool bold = reading_settings_get_bold() >= 1;
  const int spacing = reading_settings_get_spacing();
  const int pitch = px * spacing / 10;
  const int tx_w = CW - 52;
  const int x = M + 26;
  const int y0 = y + 54;
  const char *l0 = "清晨入古寺，初日照高林。";
  const char *l1 = "曲径通幽处，禅房花木深。";
  const char *l2 = "山光悦鸟性，潭影空人心。";
  const char *l3 = "—— 常建《题破山寺后禅院》";
  const int bottom = y + h - 12;
  Kk::text_fit(r, x + px * 2, y0, tx_w - px * 2, l0, px, bold, Kk::INK);
  const int y1 = y0 + pitch;
  if (y1 + px <= bottom)
    Kk::text_fit(r, x, y1, tx_w, l1, px, bold, Kk::INK);
  const int y2 = y1 + pitch;
  if (y2 + px <= bottom)
    Kk::text_fit(r, x, y2, tx_w, l2, px, bold, Kk::INK);
  const int y3 = y2 + pitch + pitch * reading_settings_get_para() / 100;
  if (y3 + Kk::T_FOOTNOTE <= bottom)
    Kk::text_fit(r, x, y3, tx_w, l3, Kk::T_FOOTNOTE, false, Kk::INK);
}
}

/* 手势示意图：按屏幕比例画一个页面轮廓，用实线划出各触控区域并标注功能。
 * 分区规则与 PageReader::draw 注册的点击区域保持一致。 */
void draw_gesture_page(Renderer *r)
{
  const int W = Kk::W;
  const int pw = 320, ph = pw * Kk::H / Kk::W;     /* 432：与屏幕同比例 */
  const int px = (W - pw) / 2, py = LIST_Y + 6;
  const int split = py + ph * 2 / 3;               /* 上 2/3 与下 1/3 的分界 */
  const int col = pw / 3, half = pw / 2;

  /* 实线分区：上 2/3 三栏、下 1/3 左右两半。先画外框，避免覆盖内部分隔线。 */
  Kk::outline(r, px, py, pw, ph, 18, Kk::STROKE);
  r->fill_rect(px + col, py, Kk::HAIR, split - py, Kk::INK);
  r->fill_rect(px + col * 2, py, Kk::HAIR, split - py, Kk::INK);
  r->fill_rect(px, split, pw, Kk::HAIR, Kk::INK);
  r->fill_rect(px + half, split, Kk::HAIR, py + ph - split, Kk::INK);

  const int top_mid = py + (split - py) / 2;
  const int bot_mid = split + (py + ph - split) / 2;
  struct { int cx; const char *label; } top[3] = {
      {px + col / 2, "上一页"},
      {px + col + col / 2, "阅读设置"},
      {px + col * 2 + col / 2, "下一页"},
  };
  for (int i = 0; i < 3; i++)
  {
    Kk::text_c(r, top[i].cx, top_mid - 22, top[i].label, Kk::T_FOOTNOTE, true, Kk::INK);
    Kk::text_c(r, top[i].cx, top_mid + 4, "点击", Kk::T_CAPTION2, false, Kk::INK);
  }
  Kk::text_c(r, px + half / 2, bot_mid - 20, "上一页", Kk::T_FOOTNOTE, true, Kk::INK);
  Kk::text_c(r, px + half / 2, bot_mid + 6, "点击", Kk::T_CAPTION2, false, Kk::INK);
  Kk::text_c(r, px + half + half / 2, bot_mid - 20, "下一页", Kk::T_FOOTNOTE, true, Kk::INK);
  Kk::text_c(r, px + half + half / 2, bot_mid + 6, "点击", Kk::T_CAPTION2, false, Kk::INK);

  /* 文字说明 */
  int y = py + ph + Kk::SP_4;
  Kk::text(r, M, y, "上面 2/3：左=上一页　中=阅读设置　右=下一页", Kk::T_FOOTNOTE, false, Kk::INK);
  Kk::text(r, M, y + 26, "下面 1/3：左右两半，左=上一页，右=下一页", Kk::T_FOOTNOTE, false, Kk::INK);
  Kk::text(r, M, y + 60, "上滑 / 长按：呼出工具栏（目录、书签、统计、排版）", Kk::T_FOOTNOTE, false,
           Kk::INK);
  Kk::text(r, M, y + 86, "顶部下滑：快捷面板　左右滑动：翻页", Kk::T_FOOTNOTE, false, Kk::INK);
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

void ReadingSettingsPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  ui_gray_begin();

  Kk::icon(renderer, Kk::IC_CHEVRON_L, 43, 42, 28, Kk::INK);
  Kk::text(renderer, 64, 29, "返回", Kk::T_TITLE3, false, Kk::INK);
  Kk::text_c(renderer, Kk::W / 2, 26, "阅读设置", Kk::T_TITLE2, true, Kk::INK);
  g_ui_controls.add(0, 0, 150, 72, ID_EXIT, UI_CTL_TAP);
  renderer->fill_rect(M, 78, CW, Kk::HAIR, Kk::INK);
  static const char *tabs[4] = {"文字", "排版", "更多", "手势"};
  for (int i = 0; i < 4; i++)
  {
    const int x0 = M + CW * i / 4;
    const int x1 = M + CW * (i + 1) / 4;
    const int cx = (x0 + x1) / 2;
    Kk::text_c(renderer, cx, 104, tabs[i], Kk::T_TITLE3, i == m_tab, Kk::INK);
    g_ui_controls.add(x0, 88, x1 - x0, 60, ID_TAB_BASE + i, UI_CTL_TAP);
  }
  renderer->fill_rect(M, 148, CW, Kk::HAIR, Kk::INK);
  const int selected_cx = M + CW * m_tab / 4 + (CW * (m_tab + 1) / 4 - CW * m_tab / 4) / 2;
  renderer->fill_rect(selected_cx - 23, 146, 46, 4, Kk::INK);

  char vb[32];
  if (!m_font_list_open && m_tab == 0)
  {
    Kk::text(renderer, M, 183, "字体", Kk::T_FOOTNOTE, false, Kk::INK);
    const char *fn = reading_settings_get_font_name();
    Kk::text_fit(renderer, M, 227, CW - 50, fn ? fn : "内置", Kk::T_TITLE3, true, Kk::INK);
    Kk::icon(renderer, Kk::IC_CHEVRON_R, Kk::W - M - 12, 242, 24, Kk::INK);
    g_ui_controls.add(M, LIST_Y, CW, 106, ID_FONT, UI_CTL_TAP);
    renderer->fill_rect(M, 278, CW, Kk::HAIR, Kk::INK);

    const int size = reading_settings_get_size();
    rt_snprintf(vb, sizeof(vb), "%d", size);
    /* 文字页从字体行之后开始；其余标签从 LIST_Y 开始。 */
    step_row(renderer, 278, "字号", "24 — 48 px，按档调整", vb, ID_SIZE_MINUS, ID_SIZE_PLUS,
             size <= 24, size >= 48);
    static const char *kBoldNames[3] = {"细", "中", "粗"};
    const int b = reading_settings_get_bold();
    step_row(renderer, 397, "字重", "细 / 中 / 粗，整档加粗", kBoldNames[b >= 0 && b <= 2 ? b : 0],
             ID_BOLD_MINUS, ID_BOLD_PLUS, b <= 0, b >= 2);
    static const char *kEdgeNames[3] = {"浓墨", "标准", "锐利"};
    const int edge = reading_settings_get_edge();
    step_row(renderer, 516, "字缘", "抗锯齿边缘：浓墨 / 标准 / 锐利",
             kEdgeNames[edge >= 0 && edge <= 2 ? edge : 1],
             ID_EDGE_MINUS, ID_EDGE_PLUS, edge <= 0, edge >= 2);
    const int fine = reading_settings_get_stroke_fine();
    if (fine > 0) rt_snprintf(vb, sizeof(vb), "+%d", fine);
    else rt_snprintf(vb, sizeof(vb), "%d", fine);
    step_row(renderer, 635, "笔画微调", "-8 — +8，每档 1/16 像素", vb,
             ID_FINE_MINUS, ID_FINE_PLUS, fine <= -8, fine >= 8);
    toggle_row_at(renderer, 754, "抗锯齿", reading_settings_get_antialias() != 0, ID_AA);
  }
  else if (m_tab == 1)
  {
    const int spacing = reading_settings_get_spacing();
    rt_snprintf(vb, sizeof(vb), "%.1f", spacing / 10.0f);
    step_row(renderer, LIST_Y, "行距", "1.0 — 2.0，按档调整", vb, ID_SPACING_MINUS, ID_SPACING_PLUS,
             spacing <= 10, spacing >= 20);
    const int margin = reading_settings_get_margin();
    rt_snprintf(vb, sizeof(vb), "%d", margin);
    step_row(renderer, LIST_Y + SETTING_ROW_H, "页边距", "5 — 50 px，按档调整", vb, ID_MARGIN_MINUS, ID_MARGIN_PLUS,
             margin <= 5, margin >= 50);
    const int letter = reading_settings_get_letter();
    rt_snprintf(vb, sizeof(vb), "%d px", letter);
    step_row(renderer, LIST_Y + 2 * SETTING_ROW_H, "字间距", "0 — 6 px，按档调整", vb, ID_LETTER_MINUS, ID_LETTER_PLUS,
             letter <= 0, letter >= 6);
    const int para = reading_settings_get_para();
    rt_snprintf(vb, sizeof(vb), "%d%%", para);
    step_row(renderer, LIST_Y + 3 * SETTING_ROW_H, "段间距", "0 — 80%，按档调整", vb, ID_PARA_MINUS, ID_PARA_PLUS,
             para <= 0, para >= 80);
    draw_layout_preview(renderer);
  }
  else if (m_tab == 2)
  {
    toggle_row(renderer, 0, "显示书内图片", reading_settings_get_book_images() != 0, ID_IMAGES);
    toggle_row(renderer, 1, "全屏沉浸", reading_settings_get_immersive() != 0, ID_IMMERSIVE);
    toggle_row(renderer, 2, "自动翻页", ui_settings().auto_turn != 0, ID_AUTO_TURN);
    const int turn_sec = ui_settings().turn_sec;
    rt_snprintf(vb, sizeof(vb), "%d 秒", turn_sec);
    step_row(renderer, LIST_Y + 3 * SETTING_ROW_H, "翻页间隔", "3 — 60 秒，按秒调整", vb, ID_TURN_MINUS, ID_TURN_PLUS,
             turn_sec <= 3, turn_sec >= 60);
    const int wipe_interval = ui_settings().page_wipe;
    if (wipe_interval > 0) rt_snprintf(vb, sizeof(vb), "%d 页", wipe_interval);
    else rt_snprintf(vb, sizeof(vb), "永不");
    step_row(renderer, LIST_Y + 4 * SETTING_ROW_H, "水波纹清屏", "5 / 10 / 20 / 30 页 / 永不",
             vb, ID_PAGE_WIPE_MINUS, ID_PAGE_WIPE_PLUS, wipe_interval == 5, wipe_interval == 0);
    static const char *kLineNames[3] = {"无", "虚线", "点线"};
    const int rline = reading_settings_get_reading_line();
    step_row(renderer, LIST_Y + 5 * SETTING_ROW_H, "阅读线", "辅助对齐视线：无 / 虚线 / 点线",
             kLineNames[rline >= 0 && rline <= 2 ? rline : 0],
             ID_LINE_MINUS, ID_LINE_PLUS, rline <= 0, rline >= 2);
  }

  else if (m_tab == 3)
  {
    draw_gesture_page(renderer);
  }

  /* 字体列表（盖在内容上） */
  if (m_font_list_open)
  {
    const int start = m_font_page * FONT_ROWS;
    int n = m_font_count - start;
    if (n < 0) n = 0;
    if (n > FONT_ROWS) n = FONT_ROWS;
    const int ly = LIST_Y;
    const int rh = Kk::ROW_H_PLAIN;
    const int close_y = ly + rh * n + 8;
    Kk::text(renderer, M, close_y + 18, "收起字体列表", Kk::T_FOOTNOTE, false, Kk::INK);
    g_ui_controls.add(M, close_y, CW, 56, ID_FONT, UI_CTL_TAP);
    if (n > 0)
    {
      renderer->fill_rect(M, ly, CW, Kk::HAIR, Kk::INK);
      renderer->fill_rect(M, ly + rh * n - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
    }
    const int cur = reading_settings_get_font_index();
    for (int i = 0; i < n; i++)
    {
      const int ry = ly + i * rh;
      const int cy = ry + rh / 2;
      const int index = start + i;
      const char *name = font_manager_get_name(index);
      Kk::text_fit(renderer, M + 24, cy - Kk::T_BODY / 2, CW - 88, name ? name : "内置",
                   Kk::T_BODY, false, Kk::INK);
      if (index == cur) Kk::icon(renderer, Kk::IC_CHECK, M + CW - 32, cy, 24, Kk::INK);
      if (i) Kk::separator(renderer, M, ry - 2, CW, 24);
      g_ui_controls.add(M, ry, CW, rh, ID_FONT_ITEM_BASE + i, UI_CTL_TAP);
    }
    if (m_font_count > FONT_ROWS)
    {
      char pages[48];
      rt_snprintf(pages, sizeof(pages), "%d / %d  上下滑动翻页", m_font_page + 1,
                  (m_font_count + FONT_ROWS - 1) / FONT_ROWS);
      Kk::text_r(renderer, Kk::W - M, close_y + 18, pages, Kk::T_FOOTNOTE, false, Kk::INK);
    }
  }
  ui_gray_end();
}

UiEventResult ReadingSettingsPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  Renderer *r = UiServices::renderer();
  UiSettingsData &s = ui_settings();

  if (id >= ID_FONT_ITEM_BASE && id < ID_FONT_ITEM_BASE + FONT_ROWS)
  {
    const int index = m_font_page * FONT_ROWS + id - ID_FONT_ITEM_BASE;
    if (index >= m_font_count) return UiEventResult::HANDLED;
    reading_settings_set_font(index);
    m_font_list_open = false;
    ui_reader_mark_settings_changed();
    reading_settings_commit(r);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TAB_BASE && id < ID_TAB_BASE + 4)
  {
    m_tab = id - ID_TAB_BASE;
    m_font_list_open = false;
    return UiEventResult::HANDLED;
  }
  if (id == ID_EXIT)
  {
    reading_settings_commit(r);
    ui_reader_mark_settings_changed();
    int levels = 1;
    if (app.depth() >= 2)
    {
      UiPage *below = app.at(app.depth() - 2);
      if (below && !strcmp(below->name(), "reader_toolbar")) levels = 2;
    }
    app.requestPop(levels);
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_FONT:
    if (!m_font_list_open) scan_fonts();
    m_font_list_open = !m_font_list_open;
    app.markDirty();
    return UiEventResult::HANDLED;
  case ID_IMAGES:    reading_settings_toggle_book_images(); break;
  case ID_IMMERSIVE: reading_settings_toggle_immersive(); break;
  case ID_PAGE_WIPE_MINUS:
  case ID_PAGE_WIPE_PLUS:
  {
    static const int periods[] = {5, 10, 20, 30, 0};
    int index = 3;
    for (int i = 0; i < 5; ++i) if (periods[i] == s.page_wipe) { index = i; break; }
    if (id == ID_PAGE_WIPE_MINUS && index > 0) --index;
    if (id == ID_PAGE_WIPE_PLUS && index < 4) ++index;
    s.page_wipe = periods[index];
    ui_settings_save_deferred();
    return UiEventResult::HANDLED;
  }
  case ID_AUTO_TURN:
    s.auto_turn = !s.auto_turn;
    ui_settings_save_deferred();
    return UiEventResult::HANDLED;
  case ID_TURN_MINUS:
    if (s.turn_sec > 3) s.turn_sec--;
    ui_settings_save_deferred();
    return UiEventResult::HANDLED;
  case ID_TURN_PLUS:
    if (s.turn_sec < 60) s.turn_sec++;
    ui_settings_save_deferred();
    return UiEventResult::HANDLED;
  case ID_SIZE_MINUS:    reading_settings_step_size(-1); break;
  case ID_SIZE_PLUS:     reading_settings_step_size(1); break;
  case ID_SPACING_MINUS: reading_settings_step_spacing(-1); break;
  case ID_SPACING_PLUS:  reading_settings_step_spacing(1); break;
  case ID_MARGIN_MINUS:  reading_settings_step_margin(-1); break;
  case ID_MARGIN_PLUS:   reading_settings_step_margin(1); break;
  case ID_LETTER_MINUS:  reading_settings_step_letter(-1); break;
  case ID_LETTER_PLUS:   reading_settings_step_letter(1); break;
  case ID_PARA_MINUS:    reading_settings_step_para(-1); break;
  case ID_PARA_PLUS:     reading_settings_step_para(1); break;
  case ID_BOLD_MINUS:    reading_settings_step_bold(-1); break;
  case ID_BOLD_PLUS:     reading_settings_step_bold(1); break;
  case ID_EDGE_MINUS:    reading_settings_step_edge(-1); break;
  case ID_EDGE_PLUS:     reading_settings_step_edge(1); break;
  case ID_FINE_MINUS:    reading_settings_step_stroke_fine(-1); break;
  case ID_FINE_PLUS:     reading_settings_step_stroke_fine(1); break;
  case ID_AA:            reading_settings_toggle_antialias(); break;
  case ID_LINE_MINUS:    reading_settings_step_reading_line(-1); break;
  case ID_LINE_PLUS:     reading_settings_step_reading_line(1); break;
  default:
    return UiEventResult::IGNORED;
  }
  /* 排版变更只打标记：回到阅读页时 PageReader::resume() 按偏移重排并恢复位置。
   * 这里不能挂起会话，否则每次点按都要重新打开整本书。 */
  ui_reader_mark_settings_changed();
  reading_settings_commit(r);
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
    reading_settings_commit(UiServices::renderer());
    ui_reader_mark_settings_changed();
    int levels = 1;
    if (app.depth() >= 2)
    {
      UiPage *below = app.at(app.depth() - 2);
      if (below && !strcmp(below->name(), "reader_toolbar")) levels = 2;
    }
    app.requestPop(levels);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
