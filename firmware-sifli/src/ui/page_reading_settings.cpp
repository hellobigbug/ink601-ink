#include "page_reading_settings.h"

#include <rtthread.h>
#include <stdio.h>

#include "reading_settings.h"
#include "page_reader.h"
#include "Renderer/Renderer.h"
#include "ui_board.h"          /* ui_board_frontlight_apply */
#include "ui_settings.h"       /* ui_settings().cold/warm */
#include "font_manager.h"      /* font_manager_get_name */

namespace
{
  const int ID_BACK = 540;
  const int ID_FONT = 541;
  const int ID_SIZE_MINUS = 542, ID_SIZE_PLUS = 543;
  const int ID_SPACING_MINUS = 544, ID_SPACING_PLUS = 545;
  const int ID_MARGIN_MINUS = 546, ID_MARGIN_PLUS = 547;
  const int ID_BOLD_MINUS = 548, ID_BOLD_PLUS = 549;
  const int ID_EXIT = 550;
  const int ID_COLD_SLIDER = 560;
  const int ID_WARM_SLIDER = 561;
  const int ID_FONT_ITEM_BASE = 580;   /* 580..599 字体列表项 */
  const int SLIDER_X0 = 48;
  int s_slider_x1 = 0;   /* 运行期按实际宽度算 */

  void draw_row_stepper(Renderer *r, int x, int y, int w, int lh,
                        const char *label, const char *value,
                        int minus_id, int plus_id)
  {
    ui_text(r, x + 20, y + (64 - lh) / 2, label, true);
    int bx2 = x + w - 20 - 48;
    int bx1 = bx2 - 72 - 48;
    ui_round_stroke(r, bx1, y + 8, 48, 48, UiTheme::R_MD, 2);
    int mw = r->get_text_width("-");
    ui_text(r, bx1 + (48 - mw) / 2, y + 8 + (48 - lh) / 2, "-");
    int vw = r->get_text_width(value);
    ui_text(r, bx1 + 48 + (72 - vw) / 2, y + (64 - lh) / 2, value);
    ui_round_stroke(r, bx2, y + 8, 48, 48, UiTheme::R_MD, 2);
    int pw = r->get_text_width("+");
    ui_text(r, bx2 + (48 - pw) / 2, y + 8 + (48 - lh) / 2, "+");
    g_ui_controls.add(bx1, y + 8, 48, 48, minus_id, UI_CTL_TAP);
    g_ui_controls.add(bx2, y + 8, 48, 48, plus_id, UI_CTL_TAP);
  }

  /* 滑条：label 在左，数值在右，G11 轨道 + G4 已选 + 实心旋钮 */
  void draw_slider_row(Renderer *r, int x, int y, int w, int lh,
                       const char *label, int value, int drag_id)
  {
    ui_text(r, x + 20, y + (64 - lh) / 2, label, true);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d", value);
    int vw = r->get_text_width(vb);
    ui_text(r, x + w - 20 - vw, y + (64 - lh) / 2, vb);

    int tx0 = x + 20;
    int tx1 = x + w - 20;
    int cy = y + 64 - 16;
    int kx = tx0 + (tx1 - tx0) * value / 100;
    const int th = 8;
    r->needs_gray(UiTheme::G_HAIR);
    ui_round_fill(r, tx0, cy - th / 2, tx1 - tx0, th, th / 2, UiTheme::G_HAIR);
    if (kx > tx0)
    {
      int fw = kx - tx0;
      if (fw < th) fw = th;
      r->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(r, tx0, cy - th / 2, fw, th, th / 2, UiTheme::G_ACCENT);
    }
    r->needs_gray(UiTheme::G_ACCENT);
    r->fill_circle(kx, cy, 14, UiTheme::G_ACCENT);
    r->fill_circle(kx, cy, 5, 255);

    g_ui_controls.add(tx0 - 24, cy - 26, (tx1 - tx0) + 48, 52, drag_id, UI_CTL_DRAG);
  }
}

int ReadingSettingsPage::fontBold() const
{
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 1;
}

int ReadingSettingsPage::uiFontSize() const
{
  return m_reader_font_size > 0 ? m_reader_font_size : 28;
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

  const int W = UiTheme::SCREEN_W;
  const int M = UiTheme::MARGIN;
  const int content_w = W - M * 2;
  const int lh = renderer->get_line_height();

  // 页眉：圆形返回键 + 标题（与全站题头同一套）
  ui_gray_begin();
  {
    const int cy = 64, rr = 24, bx = M;
    renderer->fill_circle(bx + rr, cy, rr, 255);
    renderer->needs_gray(UiTheme::G_HAIR);
    ui_round_stroke(renderer, bx, cy - rr, rr * 2, rr * 2, rr, 2, UiTheme::G_HAIR);
    for (int i = 0; i < 9; i++)
    {
      renderer->fill_rect(bx + rr - 9 + i, cy - 2 - i, 3, 3, 0);
      renderer->fill_rect(bx + rr - 9 + i, cy + 2 + i, 3, 3, 0);
    }
    ui_text(renderer, bx + rr * 2 + 14, cy - lh / 2, "阅读排版", true);
    g_ui_controls.add(bx, cy - rr,
                      rr * 2 + 14 + renderer->get_text_width("阅读排版"),
                      rr * 2, ID_BACK, UI_CTL_TAP);
  }

  char vb[24];

  // 卡片 1：字体与字号
  int gy = 118;
  ui_text_tracked(renderer, M, gy, "字体与字号", 2, false, UiTheme::GRAY_TEXT_LIGHT);
  int card_y = gy + lh + 10;
  int card_h = 8 * 2 + 64 * 3;
  ui_frame(renderer, M, card_y, content_w, card_h);
  ui_card(renderer, M + 8, card_y + 8, content_w - 16, card_h - 16);
  {
    const int ix = M + 8, iw = content_w - 16, iy = card_y + 8;
    ui_text(renderer, ix + 20, iy + (64 - lh) / 2, "字体", true);
    const char *fn = reading_settings_get_font_name();
    char fbuf[48];
    rt_snprintf(fbuf, sizeof(fbuf), "%s  ▸", fn ? fn : "内置");
    int fw = renderer->get_text_width(fbuf);
    ui_text(renderer, ix + iw - 20 - fw, iy + (64 - lh) / 2, fbuf);
    g_ui_controls.add(ix, iy, iw, 64, ID_FONT, UI_CTL_TAP);

    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
    draw_row_stepper(renderer, ix, iy + 64, iw, lh, "字号", vb,
                     ID_SIZE_MINUS, ID_SIZE_PLUS);

    static const char *kBoldNames[3] = {"细", "中", "粗"};
    int b = reading_settings_get_bold();
    draw_row_stepper(renderer, ix, iy + 128, iw, lh, "字重",
                     kBoldNames[b >= 0 && b <= 2 ? b : 0], ID_BOLD_MINUS, ID_BOLD_PLUS);
  }

  // 卡片 2：版面
  gy = card_y + card_h + 22;
  ui_text_tracked(renderer, M, gy, "版面", 2, false, UiTheme::GRAY_TEXT_LIGHT);
  card_y = gy + lh + 10;
  card_h = 8 * 2 + 64 * 2;
  ui_frame(renderer, M, card_y, content_w, card_h);
  ui_card(renderer, M + 8, card_y + 8, content_w - 16, card_h - 16);
  {
    const int ix = M + 8, iw = content_w - 16, iy = card_y + 8;
    rt_snprintf(vb, sizeof(vb), "%.1f", reading_settings_get_spacing() / 10.0f);
    draw_row_stepper(renderer, ix, iy, iw, lh, "行距", vb,
                     ID_SPACING_MINUS, ID_SPACING_PLUS);
    rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin());
    draw_row_stepper(renderer, ix, iy + 64, iw, lh, "边距", vb,
                     ID_MARGIN_MINUS, ID_MARGIN_PLUS);
  }

  // 卡片 3：前光（冷暖同时亮）
  gy = card_y + card_h + 22;
  ui_text_tracked(renderer, M, gy, "前光（冷暖同时点亮）", 2, false, UiTheme::GRAY_TEXT_LIGHT);
  card_y = gy + lh + 10;
  card_h = 8 * 2 + 80 * 2;
  ui_frame(renderer, M, card_y, content_w, card_h);
  ui_card(renderer, M + 8, card_y + 8, content_w - 16, card_h - 16);
  {
    const int ix = M + 8, iw = content_w - 16, iy = card_y + 8;
    draw_slider_row(renderer, ix, iy, iw, lh, "冷光", ui_settings().cold, ID_COLD_SLIDER);
    draw_slider_row(renderer, ix, iy + 80, iw, lh, "暖光", ui_settings().warm, ID_WARM_SLIDER);
  }

  // 字体选择列表（点“字体”行展开）
  if (m_font_list_open)
  {
    int lx = M + 8;
    int ly = 118 + lh + 10 + 8 + 64 + 4;   /* 卡片1字体行下方 */
    int lw = content_w - 16;
    int item_h = 56;
    int cnt = m_font_count;
    if (cnt > 8) cnt = 8;
    int lh_total = cnt * item_h + 16;
    ui_round_fill(renderer, lx, ly, lw, lh_total, UiTheme::R_MD, 255);
    renderer->needs_gray(UiTheme::G_HAIR);
    ui_round_stroke(renderer, lx, ly, lw, lh_total, UiTheme::R_MD, 2, UiTheme::G_HAIR);
    int cur = reading_settings_get_font_index();
    for (int i = 0; i < cnt; i++)
    {
      int iy = ly + 8 + i * item_h;
      bool sel = (i == cur);
      if (sel)
      {
        renderer->needs_gray(UiTheme::G_ACCENT);
        ui_round_fill(renderer, lx + 8, iy + 4, lw - 16, item_h - 8,
                      UiTheme::R_MD, UiTheme::G_ACCENT);
      }
      renderer->set_text_fg(sel ? 15 : 0);
      ui_text(renderer, lx + 24, iy + (item_h - lh) / 2, m_fonts[i]);
      renderer->set_text_fg(0);
      g_ui_controls.add(lx + 8, iy + 4, lw - 16, item_h - 8,
                        ID_FONT_ITEM_BASE + i, UI_CTL_TAP);
    }
  }

  // 保存并退出
  int ey = UiTheme::SCREEN_H - 96;
  renderer->needs_gray(UiTheme::G_ACCENT);
  ui_round_fill(renderer, M, ey, content_w, 56, UiTheme::R_MD, UiTheme::G_ACCENT);
  const char *el = "保存并退出";
  int ew = renderer->get_text_width(el);
  renderer->set_text_fg(15);
  ui_text(renderer, M + (content_w - ew) / 2, ey + (56 - lh) / 2, el);
  renderer->set_text_fg(0);
  g_ui_controls.add(M, ey, content_w, 56, ID_EXIT, UI_CTL_TAP);

  ui_gray_end();
}

UiEventResult ReadingSettingsPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  Renderer *r = UiServices::renderer();

  /* 字体列表项 */
  if (id >= ID_FONT_ITEM_BASE && id < ID_FONT_ITEM_BASE + 20)
  {
    int idx = id - ID_FONT_ITEM_BASE;
    reading_settings_set_font(idx);
    m_font_list_open = false;
    ui_reader_quiesce();
    reading_settings_commit(r);
    app.markDirty();
    return UiEventResult::HANDLED;
  }

  switch (id)
  {
  case ID_BACK:
  case ID_EXIT:
    ui_reader_quiesce();   /* P0-2：先停排版线程再改字体/清缓存 */
    reading_settings_commit(r);
    ui_reader_mark_settings_changed();
    app.requestPop(1);
    return UiEventResult::HANDLED;
  case ID_FONT:
    /* 展开/收起字体列表 */
    if (!m_font_list_open) scan_fonts();
    m_font_list_open = !m_font_list_open;
    app.markDirty();
    return UiEventResult::HANDLED;
  case ID_SIZE_MINUS:    reading_settings_step_size(-1); break;
  case ID_SIZE_PLUS:     reading_settings_step_size(1); break;
  case ID_SPACING_MINUS: reading_settings_step_spacing(-1); break;
  case ID_SPACING_PLUS:  reading_settings_step_spacing(1); break;
  case ID_MARGIN_MINUS:  reading_settings_step_margin(-1); break;
  case ID_MARGIN_PLUS:   reading_settings_step_margin(1); break;
  case ID_BOLD_MINUS:    reading_settings_step_bold(-1); break;
  case ID_BOLD_PLUS:     reading_settings_step_bold(1); break;
  default:
    return UiEventResult::IGNORED;
  }
  ui_reader_quiesce();          /* P0-2：先停排版线程再改字体/清缓存 */
  reading_settings_commit(r);   /* 即时生效 + 落盘 */
  app.markDirty();
  return UiEventResult::HANDLED;
}

/* 字体列表：从 font_manager 取全部字体名 */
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

/* 滑条拖拽：按 x 映射 0-100，写 ui_settings 并立即下发硬件 */
void ReadingSettingsPage::apply_frontlight(int id, int x)
{
  int W = UiTheme::SCREEN_W;
  int M = UiTheme::MARGIN;
  int tx0 = M + 48;
  int tx1 = M + (W - M * 2) - 24;
  int pct = (x - tx0) * 100 / (tx1 - tx0);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  if (id == ID_COLD_SLIDER) ui_settings().cold = pct;
  else if (id == ID_WARM_SLIDER) ui_settings().warm = pct;
  else return;
  ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
}

void ReadingSettingsPage::onDragStart(UiApp &app, int id, int x, int y)
{
  (void)y; apply_frontlight(id, x); app.markDirty();
}
void ReadingSettingsPage::onDragMove(UiApp &app, int id, int x, int y)
{
  (void)y; apply_frontlight(id, x); app.markDirty();
}
void ReadingSettingsPage::onDragEnd(UiApp &app, int id, int x, int y)
{
  (void)y; apply_frontlight(id, x); ui_settings_save(); app.markDirty();
}

UiEventResult ReadingSettingsPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    ui_reader_quiesce();   /* P0-2：先停排版线程再改字体/清缓存 */
    reading_settings_commit(UiServices::renderer());
    ui_reader_mark_settings_changed();
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}