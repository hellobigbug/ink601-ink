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

const int M = Kk::MARGIN;
const int CW = Kk::CONTENT_W;
const int ROW = Kk::ROW_H;
const int LIST_Y = Kk::NAV_H + Kk::SP_3 + 48 + Kk::SP_6;   // 172
const int FONT_ROWS = 6;

/* 带步进器的设置行（无框列表） */
void step_row(Renderer *r, int i, Kk::Icon ic, const char *label, const char *value,
              int minus_id, int plus_id)
{
  const int ry = LIST_Y + i * ROW;
  const int cy = ry + ROW / 2;
  Kk::icon(r, ic, M + 28, cy, 28, Kk::INK);
  Kk::text_fit(r, M + 60, cy - Kk::T_BODY / 2, 290, label, Kk::T_BODY, false, Kk::INK);
  Kk::stepper(r, M + CW - 24, cy, value, minus_id, plus_id);
  if (i) Kk::separator(r, M, ry - 2, CW, 60);
}

/* 带开关的设置行 */
void toggle_row(Renderer *r, int i, Kk::Icon ic, const char *label, bool on, int id)
{
  const int ry = LIST_Y + i * ROW;
  const int cy = ry + ROW / 2;
  Kk::icon(r, ic, M + 28, cy, 28, Kk::INK);
  Kk::text_fit(r, M + 60, cy - Kk::T_BODY / 2, CW - 60 - 130, label, Kk::T_BODY, false, Kk::INK);
  Kk::toggle(r, M + CW - 24, cy, on);
  g_ui_controls.add(M, ry, CW, ROW, id, UI_CTL_TAP);
  if (i) Kk::separator(r, M, ry - 2, CW, 60);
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

  /* 实线分区：上 2/3 三栏、下 1/3 左右两半 */
  r->fill_rect(px + col, py, Kk::HAIR, split - py, Kk::INK);
  r->fill_rect(px + col * 2, py, Kk::HAIR, split - py, Kk::INK);
  r->fill_rect(px, split, pw, Kk::HAIR, Kk::INK);
  r->fill_rect(px + half, split, Kk::HAIR, py + ph - split, Kk::INK);
  Kk::outline(r, px, py, pw, ph, 18, Kk::STROKE);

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

  Kk::nav_bar(renderer, "阅读设置", ID_EXIT);
  static const char *tabs[4] = {"文字", "排版", "更多", "手势"};
  Kk::segmented(renderer, M, Kk::NAV_H + Kk::SP_3, CW, 48, tabs, 4, m_tab, ID_TAB_BASE);

  char vb[32];
  if (m_tab == 0)
  {
    /* 字体（无框列表，后续行用分隔线分隔） */
    {
      const int ry = LIST_Y, cy = ry + ROW / 2;
      Kk::icon(renderer, Kk::IC_FONT, M + 28, cy, 28, Kk::INK);
      const char *fn = reading_settings_get_font_name();
      Kk::icon(renderer, Kk::IC_CHEVRON_R, M + CW - 24, cy, 22, Kk::INK);
      Kk::text_r(renderer, M + CW - 52, cy - Kk::T_CALLOUT / 2, fn ? fn : "内置", Kk::T_CALLOUT,
                 false, Kk::INK);
      Kk::text(renderer, M + 60, cy - Kk::T_BODY / 2, "字体", Kk::T_BODY, false, Kk::INK);
      g_ui_controls.add(M, ry, CW, ROW, ID_FONT, UI_CTL_TAP);
    }
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
    step_row(renderer, 1, Kk::IC_READER, "字号", vb, ID_SIZE_MINUS, ID_SIZE_PLUS);
    static const char *kBoldNames[3] = {"细", "中", "粗"};
    int b = reading_settings_get_bold();
    step_row(renderer, 2, Kk::IC_CHECK, "字重", kBoldNames[b >= 0 && b <= 2 ? b : 0],
             ID_BOLD_MINUS, ID_BOLD_PLUS);
  }
  else if (m_tab == 1)
  {
    rt_snprintf(vb, sizeof(vb), "%.1f", reading_settings_get_spacing() / 10.0f);
    step_row(renderer, 0, Kk::IC_LIST, "行距", vb, ID_SPACING_MINUS, ID_SPACING_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin());
    step_row(renderer, 1, Kk::IC_IMAGE, "页边距", vb, ID_MARGIN_MINUS, ID_MARGIN_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_letter());
    step_row(renderer, 2, Kk::IC_FONT, "字间距", vb, ID_LETTER_MINUS, ID_LETTER_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d%%", reading_settings_get_para());
    step_row(renderer, 3, Kk::IC_TOC, "段间距", vb, ID_PARA_MINUS, ID_PARA_PLUS);
  }
  else if (m_tab == 2)
  {
    toggle_row(renderer, 0, Kk::IC_IMAGE, "显示书内图片", reading_settings_get_book_images() != 0,
               ID_IMAGES);
    toggle_row(renderer, 1, Kk::IC_READER, "全屏沉浸", reading_settings_get_immersive() != 0,
               ID_IMMERSIVE);
    toggle_row(renderer, 2, Kk::IC_PLAY, "自动翻页", ui_settings().auto_turn != 0, ID_AUTO_TURN);
    rt_snprintf(vb, sizeof(vb), "%d 秒", ui_settings().turn_sec);
    step_row(renderer, 3, Kk::IC_CLOCK, "翻页间隔", vb, ID_TURN_MINUS, ID_TURN_PLUS);
  }

  else if (m_tab == 3)
  {
    draw_gesture_page(renderer);
  }

  /* 字体列表（盖在内容上） */
  if (m_font_list_open)
  {
    const int n = m_font_count < FONT_ROWS ? m_font_count : FONT_ROWS;
    Kk::group_header(renderer, LIST_Y - Kk::SP_4, "选择字体");
    const int ly = LIST_Y;
    const int rh = Kk::ROW_H_PLAIN;
    /* 浮层：白底 + 首尾发丝线，不画粗描边圆角框。 */
    Kk::fill(renderer, M, ly, CW, rh * n, 0, Kk::PAPER);
    renderer->fill_rect(M, ly, CW, Kk::HAIR, Kk::INK);
    renderer->fill_rect(M, ly + rh * n - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
    const int cur = reading_settings_get_font_index();
    for (int i = 0; i < n; i++)
    {
      const int ry = ly + i * rh;
      const int cy = ry + rh / 2;
      Kk::text(renderer, M + 24, cy - Kk::T_BODY / 2, m_fonts[i], Kk::T_BODY, false, Kk::INK);
      if (i == cur) Kk::icon(renderer, Kk::IC_CHECK, M + CW - 32, cy, 24, Kk::INK);
      if (i) Kk::separator(renderer, M, ry - 2, CW, 24);
      g_ui_controls.add(M, ry, CW, rh, ID_FONT_ITEM_BASE + i, UI_CTL_TAP);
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
    reading_settings_set_font(id - ID_FONT_ITEM_BASE);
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
  m_font_count = 0;
  int n = reading_settings_get_font_count();
  if (n > 20) n = 20;
  for (int i = 0; i < n; i++)
  {
    const char *nm = font_manager_get_name(i);
    if (!nm) nm = "内置";
    rt_strncpy(m_fonts[i], nm, sizeof(m_fonts[i]) - 1);
    m_fonts[i][sizeof(m_fonts[i]) - 1] = 0;
    m_font_count++;
  }
}

UiEventResult ReadingSettingsPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT)
  {
    reading_settings_commit(UiServices::renderer());
    ui_reader_mark_settings_changed();
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
