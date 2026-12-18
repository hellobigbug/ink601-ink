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
  const int ID_LIGHT = 710;
  const int ID_FULL = 707;
  const int ID_SLEEP = 708;
  const int ID_CLOSE = 709;
  const int ID_COLD_MINUS = 750, ID_COLD_PLUS = 751, ID_COLD_BAR = 752;
  const int ID_WARM_MINUS = 753, ID_WARM_PLUS = 754, ID_WARM_BAR = 755;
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
  const int LIGHT_RY[2] = {128, 227};
  const int ROW_Y[2] = {336, 413};
  const int BUTTON_Y = 608;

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
    ui_rule_bar(r, M, 96, CW, Kk::INK);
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
      if (i == selected) ui_round_fill(r, M, y + 15, 4, 50, 2, Kk::INK);
      Kk::text(r, M + 18, y + 8, REFRESH_MODES[i].name, Kk::T_TITLE3,
               i == selected, Kk::INK);
      Kk::text_fit(r, M + 18, y + 43, CW - 64, REFRESH_MODES[i].detail,
                   Kk::T_FOOTNOTE, false, Kk::INK);
      if (i == selected) Kk::icon(r, Kk::IC_CHECK, Kk::W - M - 15, y + 28, 24, Kk::INK);
      ui_rule_bar(r, M + 18, y + 86, CW - 18, Kk::INK);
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

/* 新版下拉快捷面板：浅灰圆角浮层，下层页面保留在四周。 */
void QuickPanelPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  Renderer *r = renderer;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  ui_gray_begin();
  /* 面板以外全部盖灰色遮罩 */
  r->fill_rect(0, 0, Kk::W, Kk::H, 187);
  g_ui_controls.add(0, 0, Kk::W, 54, ID_BG, UI_CTL_TAP);

  Kk::panel(r, 64, 54, 630, 708, 20, Kk::G_CARD);
  Kk::text(r, 92, 80, "快捷面板", 34, true, Kk::INK);
  Kk::text_r(r, 656, 86, "收起", 20, true, Kk::INK);
  Kk::icon(r, Kk::IC_CHEVRON_U, 674, 101, 18, Kk::INK);
  g_ui_controls.add(580, 70, 120, 56, ID_CLOSE, UI_CTL_TAP);

  UiSettingsData &s = ui_settings();
  const bool light_on = s.light_on != 0;
  /* 灯光总开关 */
  Kk::fill(r, 84, 138, 590, 108, 14, Kk::PAPER);
  Kk::text(r, 108, 158, "灯光开关", 24, true, Kk::INK);
  Kk::text(r, 108, 202, "关闭后背光与暖色同时熄灭", 20, false, Kk::G_SUB);
  Kk::text_r(r, 566, 180, light_on ? "已开启" : "已关闭", 20, false, Kk::G_SUB);
  Kk::toggle(r, 650, 192, light_on);
  g_ui_controls.add(84, 138, 590, 108, ID_LIGHT, UI_CTL_TAP);

  /* 背光 / 暖色：标签在左，进度条在右 */
  Kk::fill(r, 84, 262, 590, 240, 14, Kk::PAPER);
  struct LightRow { const char *label; int value; int minus; int plus; int bar; };
  const LightRow lights[2] = {
      {"背光", s.cold, ID_COLD_MINUS, ID_COLD_PLUS, ID_COLD_BAR},
      {"暖色", s.warm, ID_WARM_MINUS, ID_WARM_PLUS, ID_WARM_BAR}};
  for (int i = 0; i < 2; i++)
  {
    const int cy = 322 + i * 120;
    Kk::text(r, 108, cy - 28, lights[i].label, 24, true, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d%%", clamp_pct(lights[i].value));
    Kk::text(r, 108, cy + 8, vb, 22, true, Kk::G_MUTE);
    Kk::level_bar(r, 212, cy, 438, lights[i].value, lights[i].minus, lights[i].plus,
                  lights[i].bar);
    if (i == 0) Kk::rule_full(r, 84, 382, 590, Kk::G_RULE);
    else
    {
      Kk::text(r, 264, 454, "冷", 20, false, Kk::G_SUB);
      Kk::text_r(r, 598, 454, "暖", 20, false, Kk::G_SUB);
    }
  }

  /* 水波纹清屏间隔（刷新模式固定为官方全局） */
  Kk::fill(r, 84, 518, 590, 124, 14, Kk::PAPER);
  Kk::text(r, 108, 538, "水波纹清屏", 24, true, Kk::INK);
  Kk::text_r(r, 650, 542, "到期自动全刷", 20, false, Kk::G_SUB);
  static const char *kWipeLabels[5] = {"5 页", "10 页", "20 页", "30 页", "永不"};
  const int wipe = s.page_wipe;
  int wipe_sel = 4;
  for (int i = 0; i < 5; i++) if (WIPE_PERIODS[i] == wipe) wipe_sel = i;
  Kk::segmented(r, 108, 574, 542, 48, kWipeLabels, 5, wipe_sel, ID_WIPE_BASE);

  /* 快捷操作 */
  const int by = 670, bh = 64;
  Kk::fill(r, 84, by, 287, bh, 12, Kk::PAPER);
  Kk::text_c(r, 84 + 287 / 2, by + 18, "清除残影", 22, true, Kk::INK);
  Kk::fill(r, 387, by, 287, bh, 12, Kk::G_ACCENT);
  Kk::text_c(r, 387 + 287 / 2, by + 18, "休眠", 22, true, Kk::PAPER);
  g_ui_controls.add(84, by, 287, bh, ID_FULL, UI_CTL_TAP);
  g_ui_controls.add(387, by, 287, bh, ID_SLEEP, UI_CTL_TAP);
  /* 面板外区域点击收起 */
  g_ui_controls.add(0, 0, 64, Kk::H, ID_BG, UI_CTL_TAP);
  g_ui_controls.add(694, 0, 64, Kk::H, ID_BG, UI_CTL_TAP);
  g_ui_controls.add(0, 762, Kk::W, Kk::H - 762, ID_BG, UI_CTL_TAP);
  ui_gray_end();
}

UiEventResult QuickPanelPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)y;
  if (id >= ID_COLD_MINUS && id <= ID_WARM_BAR)
  {
    /* 档位条：加减每次 1%，点方框直接跳到对应档位。 */
    int *value = (id <= ID_COLD_BAR) ? &ui_settings().cold : &ui_settings().warm;
    if (id == ID_COLD_MINUS || id == ID_WARM_MINUS) *value = clamp_pct(*value - 1);
    else if (id == ID_COLD_PLUS || id == ID_WARM_PLUS) *value = clamp_pct(*value + 1);
    else
    {
      const int pct = Kk::level_bar_value_at(212, 438, x);
      if (pct < 0) return UiEventResult::IGNORED;
      *value = pct;
    }
    if (ui_settings().light_on) ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
    else ui_board_frontlight_apply(0, 0);
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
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
  case ID_LIGHT:
    ui_settings().light_on = ui_settings().light_on ? 0 : 1;
    if (ui_settings().light_on) ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
    else ui_board_frontlight_apply(0, 0);
    ui_settings_save_deferred();
    app.markDirty();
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
