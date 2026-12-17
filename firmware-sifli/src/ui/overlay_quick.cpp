#include "overlay_quick.h"

#include <rtthread.h>
#include <stdio.h>

#include "epub_screen.h"
#include "ui_settings.h"
#include "ui_board.h"
#include "reading_settings.h"
#include "kk_ui.h"

namespace
{
  const int ID_BG = 700;
  const int ID_BT = 701;
  const int ID_FULL = 707;
  const int ID_SLEEP = 708;
  const int ID_CLOSE = 709;
  const int ID_COLD_SLIDER = 720;
  const int ID_WARM_SLIDER = 721;
  const int ID_OFFICIAL = 722;
  const int ID_MODE_OPEN = 723;
  const int ID_MODE_BACK = 724;
  const int ID_MODE_BASE = 730;
  const int ID_WIPE_BASE = 740;

  struct RefreshMode { int period; const char *name; const char *detail; };
  const RefreshMode REFRESH_MODES[] = {
      {-1, "极速黑白", "速度较快；文字边缘为黑白"},
      {40, "灰阶", "文字边缘平滑；翻页稍慢"}};
  const int MODE_COUNT = sizeof(REFRESH_MODES) / sizeof(REFRESH_MODES[0]);
  const int WIPE_PERIODS[] = {5, 10, 20, 30, 0};
  const char *WIPE_LABELS[] = {"5 页", "10 页", "20 页", "30 页", "永不"};

  const int PANEL_H = 710;
  const int SLIDER_X = 80;
  const int SLIDER_W = 626;
  const int SLIDER_RY[2] = {128, 227};
  const int ROW_Y[2] = {336, 413};
  const int BUTTON_Y = 608;

  /* 独立绘制滑条，命中区与相邻行不重叠；值到坐标映射与 applySlider 一致。 */
  void draw_slider(Renderer *r, int cy, int value, int id)
  {
    const int v = value < 0 ? 0 : (value > 100 ? 100 : value);
    const int kx = SLIDER_X + SLIDER_W * v / 100;
    r->fill_rect(SLIDER_X, cy - 1, SLIDER_W, 2, Kk::INK);
    if (kx > SLIDER_X) r->fill_rect(SLIDER_X, cy - 3, kx - SLIDER_X, 6, Kk::INK);
    r->fill_circle(kx, cy, 15, Kk::INK);
    r->fill_circle(kx, cy, 11, Kk::PAPER);
    g_ui_controls.add(SLIDER_X - 24, cy - 28, SLIDER_W + 48, 56, id, UI_CTL_DRAG);
  }

  int clamp_pct(int v)
  {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
  }

  int refresh_mode_index()
  {
    return screen_get_full_refresh_period() < 0 ? 0 : 1;
  }

  void draw_refresh_modes(Renderer *r)
  {
    const int M = 32, CW = Kk::W - 2 * M;
    Kk::icon(r, Kk::IC_CHEVRON_L, 45, 52, 26, Kk::INK);
    Kk::text(r, 66, 40, "返回", Kk::T_BODY, false, Kk::INK);
    Kk::text_c(r, Kk::W / 2, 37, "阅读刷新模式", Kk::T_TITLE2, true, Kk::INK);
    g_ui_controls.add(0, 16, 160, 72, ID_MODE_BACK, UI_CTL_TAP);
    r->fill_rect(M, 96, CW, Kk::HAIR, Kk::INK);
    Kk::text(r, M, 118, "灰阶翻页较慢，但字缘更平滑。", Kk::T_FOOTNOTE, false, Kk::INK);
    if (ui_settings().official_refresh)
      Kk::text(r, M, 147, "全局官方波形已开：极速也使用灰阶。",
               Kk::T_FOOTNOTE, false, Kk::INK);
    else
      Kk::text(r, M, 147, "开启全局官方波形后，极速也使用灰阶。",
               Kk::T_FOOTNOTE, false, Kk::INK);
    const int selected = refresh_mode_index();
    for (int i = 0; i < MODE_COUNT; ++i)
    {
      const int y = 181 + i * 89;
      if (i == selected) r->fill_rect(M, y + 15, 4, 50, Kk::INK);
      Kk::text(r, M + 18, y + 8, REFRESH_MODES[i].name, Kk::T_TITLE3,
               i == selected, Kk::INK);
      Kk::text_fit(r, M + 18, y + 43, CW - 64, REFRESH_MODES[i].detail,
                   Kk::T_FOOTNOTE, false, Kk::INK);
      if (i == selected) Kk::icon(r, Kk::IC_CHECK, Kk::W - M - 15, y + 28, 24, Kk::INK);
      r->fill_rect(M + 18, y + 86, CW - 18, Kk::HAIR, Kk::INK);
      g_ui_controls.add(M, y, CW, 86, ID_MODE_BASE + i, UI_CTL_TAP);
    }
    Kk::text(r, M, 377, "水波纹清屏间隔", Kk::T_TITLE3, true, Kk::INK);
    Kk::text(r, M, 412, "普通翻页局刷，到期时分段全刷。", Kk::T_FOOTNOTE, false, Kk::INK);
    for (int i = 0; i < 5; ++i)
    {
      const int x = M + i * CW / 5;
      const int width = (i + 1) * CW / 5 - i * CW / 5 - 6;
      const bool selected_wipe = ui_settings().page_wipe == WIPE_PERIODS[i];
      Kk::fill(r, x, 454, width, 54, Kk::R_SMALL, selected_wipe ? Kk::INK : Kk::PAPER);
      if (!selected_wipe) Kk::outline(r, x, 454, width, 54, Kk::R_SMALL, Kk::HAIR);
      Kk::text_c(r, x + width / 2, 470, WIPE_LABELS[i], Kk::T_FOOTNOTE,
                 selected_wipe, selected_wipe ? Kk::PAPER : Kk::INK);
      g_ui_controls.add(x, 454, width, 54, ID_WIPE_BASE + i, UI_CTL_TAP);
    }
    Kk::text(r, M, 539, "永不仅关闭水波纹；手动清屏仍可用。",
             Kk::T_FOOTNOTE, false, Kk::INK);
  }
}

int QuickPanelPage::fontBold() const
{
  /* 从阅读页呼出时沿用阅读字重，避免正文在浮层下方回流 */
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 2;
}

int QuickPanelPage::uiFontSize() const
{
  return m_reader_font_size > 0 ? m_reader_font_size : 22;
}

float QuickPanelPage::uiLineSpacing() const
{
  return m_reader_font_size > 0 ? reading_settings_get_spacing() / 10.0f : 1.0f;
}

/* 白底直边面板；保留下方原页面，避免快速刷新时铺满网点遮罩。 */
void QuickPanelPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  const int W = Kk::W;
  const int M = 32;
  const int CW = W - M * 2;

  renderer->fill_rect(0, 0, W, PANEL_H, Kk::PAPER);
  /* 面板下方保留原页面作为关闭区域，避免一大片空白和不必要的整屏擦除。 */
  renderer->fill_rect(0, PANEL_H, W, Kk::HAIR, Kk::INK);
  Kk::grabber(renderer, 20);
  g_ui_controls.add(0, PANEL_H, W, Kk::SAFE_BOTTOM - PANEL_H, ID_BG, UI_CTL_TAP);

  if (m_show_refresh_modes)
  {
    draw_refresh_modes(renderer);
    return;
  }

  Kk::text(renderer, M, 39, "快捷面板", Kk::T_TITLE1, true, Kk::INK);
  Kk::text_r(renderer, W - M - 26, 48, "收起", Kk::T_BODY, false, Kk::INK);
  Kk::icon(renderer, Kk::IC_CHEVRON_U, W - M - 10, 59, 20, Kk::INK);
  g_ui_controls.add(W - M - 130, 30, 130, 64, ID_CLOSE, UI_CTL_TAP);
  renderer->fill_rect(M, 100, CW, Kk::HAIR, Kk::INK);

  struct SliderRow { const char *label; int value; int id; };
  const SliderRow sliders[2] = {
      {"冷光", ui_settings().cold, ID_COLD_SLIDER},
      {"暖光", ui_settings().warm, ID_WARM_SLIDER}};
  for (int i = 0; i < 2; ++i)
  {
    const int y = SLIDER_RY[i];
    Kk::icon(renderer, Kk::IC_SUN, M + 14, y + 18, 28, Kk::INK);
    Kk::text(renderer, 78, y + 7, sliders[i].label, Kk::T_TITLE3, true, Kk::INK);
    char value[16];
    rt_snprintf(value, sizeof(value), "%d%%", clamp_pct(sliders[i].value));
    Kk::text_r(renderer, W - M, y + 7, value, Kk::T_TITLE3, false, Kk::INK);
    draw_slider(renderer, y + 62, sliders[i].value, sliders[i].id);
  }
  renderer->fill_rect(M, 330, CW, Kk::HAIR, Kk::INK);

  const bool enabled[2] = {bluetooth_ui_enabled != 0, ui_settings().official_refresh != 0};
  const int ids[2] = {ID_BT, ID_OFFICIAL};
  const char *labels[2] = {"蓝牙", "官方波形"};
  const Kk::Icon icons[2] = {Kk::IC_BT, Kk::IC_REFRESH};
  for (int i = 0; i < 2; ++i)
  {
    const int cy = ROW_Y[i] + 36;
    Kk::icon(renderer, icons[i], M + 14, cy, 28, Kk::INK);
    Kk::text(renderer, 78, cy - 12, labels[i], Kk::T_TITLE3, true, Kk::INK);
    const char *state = enabled[i] ? "已开启" : "已关闭";
    if (i == 0 && enabled[i] && g_bluetooth_connected) state = "已连接";
    Kk::text_r(renderer, 610, cy - 9, state, Kk::T_FOOTNOTE, false, Kk::INK);
    Kk::toggle(renderer, W - M, cy, enabled[i]);
    g_ui_controls.add(M, ROW_Y[i], CW, 72, ids[i], UI_CTL_TAP);
  }
  renderer->fill_rect(78, 407, W - M - 78, Kk::HAIR, Kk::INK);
  renderer->fill_rect(M, 492, CW, Kk::HAIR, Kk::INK);
  Kk::icon(renderer, Kk::IC_BOOK, M + 14, 531, 28, Kk::INK);
  Kk::text(renderer, 78, 510, "阅读刷新", Kk::T_TITLE3, true, Kk::INK);
  Kk::text(renderer, 78, 542, "速度 / 字缘 / 水波纹间隔", Kk::T_FOOTNOTE, false, Kk::INK);
  Kk::text_r(renderer, W - M - 40, 515, REFRESH_MODES[refresh_mode_index()].name,
             Kk::T_FOOTNOTE, false, Kk::INK);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, W - M - 12, 531, 22, Kk::INK);
  g_ui_controls.add(M, 493, CW, 87, ID_MODE_OPEN, UI_CTL_TAP);

  const int by = BUTTON_Y, bh = 64, bw = (CW - 24) / 2;
  Kk::fill(renderer, M, by, bw, bh, Kk::R_SMALL, Kk::PAPER);
  Kk::outline(renderer, M, by, bw, bh, Kk::R_SMALL, Kk::HAIR);
  Kk::text_c(renderer, M + bw / 2, by + 19, "清除残影", Kk::T_TITLE3, true, Kk::INK);
  Kk::fill(renderer, M + bw + 24, by, bw, bh, Kk::R_SMALL, Kk::INK);
  Kk::text_c(renderer, M + bw + 24 + bw / 2, by + 19, "休眠", Kk::T_TITLE3, true, Kk::PAPER);
  g_ui_controls.add(M, by, bw, bh, ID_FULL, UI_CTL_TAP);
  g_ui_controls.add(M + bw + 24, by, bw, bh, ID_SLEEP, UI_CTL_TAP);
  /* 外部区域允许点击收起；不覆盖底层书页或书库内容。 */
}

void QuickPanelPage::applySlider(int id, int x)
{
  /* 与 draw_slider() 使用完全相同的轨道端点。 */
  const int x0 = SLIDER_X;
  const int x1 = SLIDER_X + SLIDER_W;
  int pct = (x - x0) * 100 / (x1 - x0);
  pct = clamp_pct(pct);
  if (id == ID_COLD_SLIDER)
    ui_settings().cold = pct;
  else if (id == ID_WARM_SLIDER)
    ui_settings().warm = pct;
  ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
}

void QuickPanelPage::onDragStart(UiApp &app, int id, int x, int y)
{
  (void)app; (void)y;
  applySlider(id, x);
}

void QuickPanelPage::onDragMove(UiApp &app, int id, int x, int y)
{
  (void)app; (void)y;
  applySlider(id, x);
}

void QuickPanelPage::onDragEnd(UiApp &app, int id, int x, int y)
{
  (void)app; (void)y;
  applySlider(id, x);
  ui_settings_save_deferred();
}

UiEventResult QuickPanelPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id >= ID_WIPE_BASE && id < ID_WIPE_BASE + 5)
  {
    ui_settings().page_wipe = WIPE_PERIODS[id - ID_WIPE_BASE];
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_MODE_BASE && id < ID_MODE_BASE + MODE_COUNT)
  {
    const int period = REFRESH_MODES[id - ID_MODE_BASE].period;
    if (refresh_mode_index() != id - ID_MODE_BASE)
    {
      screen_set_full_refresh_period(period);
      ui_board_epd_set_full_refresh_period(period);
    }
    /* 不额外触发 full 或重排；下一帧按新设置重绘底层阅读页。 */
    m_show_refresh_modes = false;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_BG:
  case ID_CLOSE:
    app.requestPop(1);
    break;
  case ID_MODE_OPEN:
    m_show_refresh_modes = true;
    break;
  case ID_MODE_BACK:
    m_show_refresh_modes = false;
    break;
  case ID_BT:
    bluetooth_pending_toggle = true;
    break;
  case ID_FULL:
    app.requestFullRefresh();
    app.markDirty();
    app.requestPop(1);
    break;
  case ID_SLEEP:
    ui_request_sleep = 1;
    app.requestPop(1);
    break;
  case ID_OFFICIAL:
    ui_settings().official_refresh = ui_settings().official_refresh ? 0 : 1;
    ui_board_epd_set_official_only(ui_settings().official_refresh);
    ui_settings_save_deferred();
    app.markDirty();
    break;
  default:
    return UiEventResult::IGNORED;
  }
  return UiEventResult::HANDLED;
}

UiEventResult QuickPanelPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_RIGHT && m_show_refresh_modes)
  {
    m_show_refresh_modes = false;
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_UP || input.gesture == UiGesture::SWIPE_DOWN)
  {
    if (m_show_refresh_modes) m_show_refresh_modes = false;
    else app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
