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
const int ID_ORIGINAL = 668;
const int ID_CONFIRM = 669;
const int ID_CANCEL = 670;

const int M = 32;
const int CW = Kk::W - 2 * M;
const int FONT_ROWS = 6;
const int TAB_Y = 120;

const char *kBoldNames[3] = {"细", "中", "粗"};
const char *kEdgeNames[3] = {"浓墨", "标准", "锐利"};
const char *kLineNames[3] = {"无", "虚线", "点线"};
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

void draw_step_row(Renderer *r, int ry, int rh, const char *label, const char *hint,
                   const char *value, int minus_id, int plus_id)
{
  const int cy = ry + rh / 2;
  Kk::text(r, 72, cy - 26, label, 22, true, Kk::INK);
  if (hint && hint[0]) Kk::text(r, 72, cy + 4, hint, 20, false, Kk::G_SUB);
  Kk::stepper(r, 686, cy, value ? value : "", minus_id, plus_id);
  draw_rule(r, ry + rh - 1);
}

void draw_toggle_row(Renderer *r, int ry, int rh, const char *label, const char *hint,
                     bool on, int id, bool rule)
{
  const int cy = ry + rh / 2;
  Kk::text(r, 72, cy - 26, label, 22, true, Kk::INK);
  if (hint && hint[0]) Kk::text(r, 72, cy + 4, hint, 20, false, Kk::G_SUB);
  Kk::toggle(r, 686, cy, on);
  if (id) g_ui_controls.add(M, ry, CW, rh, id, UI_CTL_TAP);
  if (rule) draw_rule(r, ry + rh - 1);
}

void draw_preview(Renderer *r)
{
  Kk::panel(r, M, 660, CW, 232, 8, Kk::G_CARD);
  const int size = reading_settings_get_size();
  char head[96], info[96];
  if (reading_settings_get_original_style())
    rt_snprintf(head, sizeof(head), "预览 · 原书样式 · %s %dpx",
               reading_settings_get_font_name(), size);
  else
    rt_snprintf(head, sizeof(head), "预览 · %s · %dpx", reading_settings_get_font_name(), size);
  Kk::text_fit(r, 72, 678, 300, head, 20, true, Kk::G_SUB);
  rt_snprintf(info, sizeof(info), "行距 %.1fx · 字距 %d · 段距 %d%%",
              reading_settings_get_spacing() / 10.0f, reading_settings_get_letter(),
              reading_settings_get_para());
  Kk::text_r(r, 686, 680, info, 20, false, Kk::G_SUB);

  /* 5 行预览：按当前字号/字重/行距渲染，超出预览框的行只显示框内能容纳的部分 */
  int px = size * 3 / 4;
  if (px < 16) px = 16;
  if (px > 30) px = 30;
  const bool bold = reading_settings_get_bold() >= 1;
  int pitch = px * reading_settings_get_spacing() / 10;
  if (pitch < px + 2) pitch = px + 2;
  const int bottom = 660 + 232 - 6;
  int y = 718;
  for (int i = 0; i < 5; i++)
  {
    if (y + px > bottom) break;
    Kk::text_fit(r, 72, y, CW - 48, kPreviewLines[i], px, bold, 17);
    y += pitch;
  }
}

void draw_confirm_bar(Renderer *r)
{
  Kk::fill(r, M, 918, 335, 64, 10, Kk::G_CARD);
  Kk::text_c(r, M + 335 / 2, 939, "取消", 22, true, Kk::INK);
  Kk::fill(r, M + 335 + 24, 918, 335, 64, 10, Kk::G_ACCENT);
  Kk::text_c(r, M + 335 + 24 + 335 / 2, 939, "确定", 22, true, Kk::PAPER);
  g_ui_controls.add(M, 918, 335, 64, ID_CANCEL, UI_CTL_TAP);
  g_ui_controls.add(M + 359, 918, 335, 64, ID_CONFIRM, UI_CTL_TAP);
}

void draw_gesture_page(Renderer *r)
{
  Kk::panel(r, M, 198, CW, 430, 8, Kk::G_CARD);
  const int pw = 282, ph = 381;
  const int px = (Kk::W - pw) / 2, py = 223;
  const int split = py + ph * 2 / 3;
  const int col = pw / 3, half = pw / 2;
  Kk::fill(r, px, py, pw, ph, 8, Kk::PAPER);
  ui_round_stroke(r, px, py, pw, ph, 8, 2, Kk::INK);
  Kk::fill(r, px + col - 2, py + 10, 4, split - py - 18, 2, Kk::G_RULE);
  Kk::fill(r, px + col * 2 - 2, py + 10, 4, split - py - 18, 2, Kk::G_RULE);
  Kk::fill(r, px + 10, split - 2, pw - 20, 4, 2, Kk::G_RULE);
  Kk::fill(r, px + half - 2, split + 10, 4, py + ph - split - 20, 2, Kk::G_RULE);

  const int top_mid = py + (split - py) / 2;
  const int bot_mid = split + (py + ph - split) / 2;
  Kk::text_c(r, px + col / 2, top_mid - 9, "上一页", 20, false, Kk::G_MUTE);
  Kk::text_c(r, px + col + col / 2, top_mid - 9, "阅读设置", 20, true, Kk::INK);
  Kk::text_c(r, px + col * 2 + col / 2, top_mid - 9, "下一页", 20, false, Kk::G_MUTE);
  Kk::text_c(r, px + half / 2, bot_mid - 9, "上一页", 20, false, Kk::G_MUTE);
  Kk::text_c(r, px + half + half / 2, bot_mid - 9, "下一页", 20, false, Kk::G_MUTE);

  int y = 678;
  Kk::text(r, 64, y, "上面 2/3：左=上一页　中=阅读设置　右=下一页", 20, false, Kk::G_MUTE);
  Kk::text(r, 64, y + 34, "下面 1/3：左右两半，左=上一页，右=下一页", 20, false, Kk::G_MUTE);
  Kk::text(r, 64, y + 68, "上滑 / 长按：呼出工具栏（目录、书签、统计、排版）", 20, false, Kk::G_MUTE);
  Kk::text(r, 64, y + 102, "顶部下滑：快捷面板　左右滑动：翻页", 20, false, Kk::G_MUTE);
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
  app.requestFullRefresh();
  reading_settings_snapshot(m_snap);
  m_ui_wipe = ui_settings().page_wipe;
  m_ui_auto = ui_settings().auto_turn;
  m_ui_turn = ui_settings().turn_sec;
}

void ReadingSettingsPage::cancelRetreat(UiApp &app)
{
  reading_settings_restore(m_snap);
  ui_settings().page_wipe = m_ui_wipe;
  ui_settings().auto_turn = m_ui_auto;
  ui_settings().turn_sec = m_ui_turn;
  reading_settings_commit(UiServices::renderer());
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
  r->clear_screen();
  ui_gray_begin();

  Kk::nav_bar(r, "阅读设置", ID_EXIT);
  static const char *tabs[4] = {"文字", "排版", "更多", "手势"};
  Kk::segmented(r, M, TAB_Y, CW, 56, tabs, 4, m_tab, ID_TAB_BASE);

  char vb[32];
  if (m_tab == 0)
  {
    if (m_font_list_open)
    {
      const int py = 188, rh = 76;
      Kk::panel(r, M, py, CW, rh * FONT_ROWS, 8, Kk::G_CARD);
      const int cur = reading_settings_get_font_index();
      for (int i = 0; i < FONT_ROWS; i++)
      {
        const int index = m_font_page * FONT_ROWS + i;
        if (index >= m_font_count) break;
        const int y = py + i * rh, cy = y + rh / 2;
        if (index == cur)
        {
          Kk::fill(r, M + 6, y + 4, CW - 12, rh - 8, 6, Kk::PAPER);
          Kk::fill(r, 54, y + 18, 5, 40, 2, Kk::INK);
          Kk::fill(r, 672, cy - 12, 24, 24, 7, Kk::G_ACCENT);
          Kk::icon(r, Kk::IC_CHECK, 684, cy, 16, Kk::PAPER);
        }
        else
        {
          Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 20, Kk::G_SUB);
        }
        const char *name = font_manager_get_name(index);
        Kk::text_fit(r, 80, cy - 11, 560, name ? name : "内置", 22, index == cur, Kk::INK);
        if (i < FONT_ROWS - 1 && index + 1 < m_font_count) draw_rule(r, y + rh - 1);
        g_ui_controls.add(M, y, CW, rh, ID_FONT_ITEM_BASE + i, UI_CTL_TAP);
      }
      if (m_font_count > FONT_ROWS)
      {
        char pg[32];
        rt_snprintf(pg, sizeof(pg), "%d / %d", m_font_page + 1,
                    (m_font_count + FONT_ROWS - 1) / FONT_ROWS);
        Kk::text_r(r, 690, 163, pg, 20, false, Kk::G_SUB);
      }
    }
    else
    {
      const int py = 188, rh = 76;
      Kk::panel(r, M, py, CW, rh * 6, 8, Kk::G_CARD);
      {
        const int cy = py + rh / 2;
        Kk::text(r, 72, cy - 26, "字体", 22, true, Kk::INK);
        Kk::text(r, 72, cy + 4, "内置与存储卡字体", 20, false, Kk::G_SUB);
        Kk::text_r(r, 658, cy - 9, reading_settings_get_font_name(), 22, false, Kk::G_MUTE);
        Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 22, Kk::INK);
        draw_rule(r, py + rh - 1);
        g_ui_controls.add(M, py, CW, rh, ID_FONT, UI_CTL_TAP);
      }
      rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
      draw_step_row(r, py + rh, rh, "字号", "24 — 48 px，按档调整", vb,
                    ID_SIZE_MINUS, ID_SIZE_PLUS);
      const int b = reading_settings_get_bold();
      draw_step_row(r, py + 2 * rh, rh, "字重", "细 / 中 / 粗，整档加粗",
                    kBoldNames[b >= 0 && b <= 2 ? b : 0], ID_BOLD_MINUS, ID_BOLD_PLUS);
      const int edge = reading_settings_get_edge();
      draw_step_row(r, py + 3 * rh, rh, "字缘", "抗锯齿边缘：浓墨 / 标准 / 锐利",
                    kEdgeNames[edge >= 0 && edge <= 2 ? edge : 1], ID_EDGE_MINUS, ID_EDGE_PLUS);
      const int fine = reading_settings_get_stroke_fine();
      if (fine > 0) rt_snprintf(vb, sizeof(vb), "+%d", fine);
      else rt_snprintf(vb, sizeof(vb), "%d", fine);
      draw_step_row(r, py + 4 * rh, rh, "笔画微调", "-8 — +8，每档 1/16 像素", vb,
                    ID_FINE_MINUS, ID_FINE_PLUS);
      draw_toggle_row(r, py + 5 * rh, rh, "抗锯齿", "文字边缘灰阶平滑",
                      reading_settings_get_antialias() != 0, ID_AA, false);
    }
    draw_preview(r);
    draw_confirm_bar(r);
  }
  else if (m_tab == 1)
  {
    const int py = 188, rh = 88;
    Kk::panel(r, M, py, CW, rh * 5, 8, Kk::G_CARD);
    draw_toggle_row(r, py, rh, "原书样式", "保留书籍自带加粗、斜体、居中等样式",
                    reading_settings_get_original_style() != 0, ID_ORIGINAL, true);
    rt_snprintf(vb, sizeof(vb), "%.1f", reading_settings_get_spacing() / 10.0f);
    draw_step_row(r, py + rh, rh, "行距", "1.0 — 2.0，按档调整", vb,
                  ID_SPACING_MINUS, ID_SPACING_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin());
    draw_step_row(r, py + 2 * rh, rh, "页边距", "5 — 50 px，按档调整", vb,
                  ID_MARGIN_MINUS, ID_MARGIN_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_letter());
    draw_step_row(r, py + 3 * rh, rh, "字间距", "0 — 6 px，按档调整", vb,
                  ID_LETTER_MINUS, ID_LETTER_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d%%", reading_settings_get_para());
    draw_step_row(r, py + 4 * rh, rh, "段间距", "0 — 80%，按档调整", vb,
                  ID_PARA_MINUS, ID_PARA_PLUS);
    draw_preview(r);
    draw_confirm_bar(r);
  }
  else if (m_tab == 2)
  {
    UiSettingsData &s = ui_settings();
    const int py = 188, rh = 76;
    Kk::panel(r, M, py, CW, rh * 6, 8, Kk::G_CARD);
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
    draw_step_row(r, py + 4 * rh, rh, "水波纹清屏", "5 / 10 / 20 / 30 页 / 永不", vb,
                  ID_PAGE_WIPE_MINUS, ID_PAGE_WIPE_PLUS);
    const int rline = reading_settings_get_reading_line();
    draw_step_row(r, py + 5 * rh, rh, "阅读线", "辅助对齐视线：无 / 虚线 / 点线",
                  kLineNames[rline >= 0 && rline <= 2 ? rline : 0], ID_LINE_MINUS, ID_LINE_PLUS);
    draw_preview(r);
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
  Renderer *r = UiServices::renderer();
  UiSettingsData &s = ui_settings();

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
  if (id == ID_EXIT || id == ID_CANCEL)
  {
    cancelRetreat(app);
    return UiEventResult::HANDLED;
  }
  if (id == ID_CONFIRM)
  {
    reading_settings_commit(r);
    ui_settings_save_deferred();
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
    break;
  case ID_ORIGINAL:      reading_settings_toggle_original_style(); break;
  case ID_IMAGES:        reading_settings_toggle_book_images(); break;
  case ID_IMMERSIVE:     reading_settings_toggle_immersive(); break;
  case ID_PAGE_WIPE_MINUS:
  case ID_PAGE_WIPE_PLUS:
  {
    static const int periods[] = {5, 10, 20, 30, 0};
    int index = 3;
    for (int i = 0; i < 5; ++i) if (periods[i] == s.page_wipe) { index = i; break; }
    if (id == ID_PAGE_WIPE_MINUS && index > 0) --index;
    if (id == ID_PAGE_WIPE_PLUS && index < 4) ++index;
    s.page_wipe = periods[index];
    break;
  }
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
    cancelRetreat(app);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
