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

  const int PANEL_H = 716;

  int clamp_pct(int v)
  {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
  }
}

int QuickPanelPage::fontBold() const
{
  /* 从阅读页呼出时沿用阅读字重，避免正文在浮层下方回流 */
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 2;
}

int QuickPanelPage::uiFontSize() const
{
  return m_reader_font_size > 0 ? m_reader_font_size : 28;
}

float QuickPanelPage::uiLineSpacing() const
{
  return m_reader_font_size > 0 ? reading_settings_get_spacing() / 10.0f : 1.0f;
}

/* 控制中心样式：上方白色面板（底部两角圆角），下方区域网点压暗，点击关闭 */
void QuickPanelPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  const int W = Kk::W;
  const int M = Kk::MARGIN;
  const int CW = Kk::CONTENT_W;

  ui_dither_mask(renderer, 0, PANEL_H, W, Kk::H - PANEL_H);
  /* 面板：底部两角圆角 + 轮廓，顶部直边 */
  {
    const int top = PANEL_H - Kk::R_SHEET * 2;
    ui_round_fill(renderer, 0, top, W, Kk::R_SHEET * 2, Kk::R_SHEET, Kk::PAPER);
    ui_round_stroke(renderer, 0, top, W, Kk::R_SHEET * 2, Kk::R_SHEET, Kk::HAIR, Kk::INK);
    renderer->fill_rect(0, 0, W, top + Kk::R_SHEET, Kk::PAPER);
  }
  Kk::grabber(renderer, 14);

  /* 只有面板下方区域算「外部」；面板内空白点击不应关闭 */
  g_ui_controls.add(0, PANEL_H, W, Kk::H - PANEL_H, ID_BG, UI_CTL_TAP);

  Kk::text(renderer, M, 38, "快捷面板", Kk::T_TITLE3, true, Kk::INK);
  Kk::icon_button(renderer, W - M - 28, 60, 56, Kk::IC_MINUS, 28);
  g_ui_controls.add(W - M - 56, 32, 56, 56, ID_CLOSE, UI_CTL_TAP);

  /* 前光 */
  {
    const int SY = 100, RH = 112;
    Kk::outline(renderer, M, SY, CW, RH * 2, Kk::R_CARD, Kk::HAIR);
    struct { const char *label; int value; int id; } sl[2] = {
        {"冷光", ui_settings().cold, ID_COLD_SLIDER},
        {"暖光", ui_settings().warm, ID_WARM_SLIDER}};
    for (int i = 0; i < 2; i++)
    {
      const int ry = SY + i * RH;
      Kk::icon(renderer, i == 0 ? Kk::IC_SUN : Kk::IC_IMAGE, M + 56, ry + RH / 2 - 18, 40,
               Kk::INK);
      Kk::text(renderer, M + 96, ry + RH / 2 - Kk::T_BODY / 2 - 18, sl[i].label, Kk::T_BODY,
               false, Kk::INK);
      char vb[16];
      rt_snprintf(vb, sizeof(vb), "%d%%", sl[i].value);
      Kk::text_r(renderer, M + CW - 40, ry + RH / 2 - Kk::T_CALLOUT / 2 - 18, vb, Kk::T_CALLOUT,
                 false, Kk::INK);
      Kk::slider(renderer, M + 80, ry + 84, CW - 160, sl[i].value, sl[i].id);
      if (i == 0) Kk::separator(renderer, M, ry + RH - 2, CW, 40);
    }
  }

  /* 蓝牙 */
  {
    char bt[32];
    rt_snprintf(bt, sizeof(bt), "%s",
                bluetooth_ui_enabled ? (g_bluetooth_connected ? "已联网" : "已开启") : "已关闭");
    const int ry = 348;
    Kk::outline(renderer, M, ry, CW, Kk::ROW_H, Kk::R_CARD, Kk::HAIR);
    Kk::icon_tile(renderer, M + 24, ry + 20, Kk::IC_BT);
    Kk::text(renderer, M + 108, ry + (Kk::ROW_H - Kk::T_BODY) / 2, "蓝牙", Kk::T_BODY, false,
             Kk::INK);
    Kk::toggle(renderer, M + CW - 40, ry + Kk::ROW_H / 2, bluetooth_ui_enabled != 0);
    g_ui_controls.add(M, ry, CW, Kk::ROW_H, ID_BT, UI_CTL_TAP);
  }

  /* 官方刷新：打开后所有刷新（含阅读翻页）一律用官方波形 */
  {
    const int ry = 464;
    Kk::outline(renderer, M, ry, CW, Kk::ROW_H, Kk::R_CARD, Kk::HAIR);
    Kk::icon_tile(renderer, M + 24, ry + 18, Kk::IC_REFRESH);
    Kk::text(renderer, M + 108, ry + (Kk::ROW_H - Kk::T_BODY) / 2, "官方刷新", Kk::T_BODY,
             false, Kk::INK);
    Kk::toggle(renderer, M + CW - 40, ry + Kk::ROW_H / 2, ui_settings().official_refresh != 0);
    g_ui_controls.add(M, ry, CW, Kk::ROW_H, ID_OFFICIAL, UI_CTL_TAP);
  }

  /* 两个操作 */
  {
    const int BY = 592, BH = 76;
    const int bw = (CW - Kk::SP_4) / 2;
    Kk::button(renderer, M, BY, bw, BH, "全刷清屏", false);
    Kk::button(renderer, M + bw + Kk::SP_4, BY, bw, BH, "休眠", true);
    g_ui_controls.add(M, BY, bw, BH, ID_FULL, UI_CTL_TAP);
    g_ui_controls.add(M + bw + Kk::SP_4, BY, bw, BH, ID_SLEEP, UI_CTL_TAP);
  }
}

void QuickPanelPage::applySlider(int id, int x)
{
  const int x0 = Kk::MARGIN + 80;
  const int x1 = Kk::W - Kk::MARGIN - 80;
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
  ui_settings_save();
}

UiEventResult QuickPanelPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  switch (id)
  {
  case ID_BG:
  case ID_CLOSE:
    app.requestPop(1);
    break;
  case ID_BT:
    bluetooth_pending_toggle = true;
    break;
  case ID_FULL:
    ui_board_epd_request_full();
    app.markDirty();
    app.requestPop(1);   /* 收起面板，对底层页面做 GC16 全刷 */
    break;
  case ID_SLEEP:
    ui_request_sleep = 1;
    app.requestPop(1);
    break;
  case ID_OFFICIAL:
    ui_settings().official_refresh = ui_settings().official_refresh ? 0 : 1;
    ui_settings_save();
    app.markDirty();
    break;
  default:
    return UiEventResult::IGNORED;
  }
  return UiEventResult::HANDLED;
}

UiEventResult QuickPanelPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_UP || input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
