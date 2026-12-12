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
  const int ID_LOCK = 710;
  const int ID_COLD_SLIDER = 720;
  const int ID_WARM_SLIDER = 721;
  const int ID_SEG_BASE = 730;   // 730..733 刷新模式分段

  const int PANEL_H = 660;
  const int SLIDER_X0 = 40;
  const int SLIDER_X1 = UiTheme::SCREEN_W - 40;

  const int SEG_VALUES[4] = {-1, 5, 10, 0};
  const char *SEG_LABELS[4] = {"极速", "每5次", "每10次", "每次"};

  int clamp_pct(int v)
  {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
  }

  /* 蓝牙符文 16x16 位图（x0=bit15），2x 放大绘制 */
  const uint16_t kIconBt[16] = {
      0x0080, 0x00C0, 0x00A0, 0x0090, 0x0088, 0x1084, 0x0888, 0x0490,
      0x0490, 0x0888, 0x1084, 0x0088, 0x0090, 0x00A0, 0x00C0, 0x0080};

  void draw_bt_icon(Renderer *r, int cx, int cy, uint8_t color)
  {
    for (int y = 0; y < 16; y++)
    {
      for (int x = 0; x < 16; x++)
      {
        if (kIconBt[y] & (0x8000u >> x))
        {
          r->fill_rect(cx - 16 + x * 2, cy - 16 + y * 2, 2, 2, color);
        }
      }
    }
  }

  /* 全刷：屏幕外框 + 斜向箭头 */
  void draw_full_icon(Renderer *r, int cx, int cy)
  {
    ui_round_stroke(r, cx - 15, cy - 12, 30, 24, 4, 2);
    for (int i = 0; i < 5; i++)
    {
      r->fill_rect(cx - 8 + i * 3, cy + 5 - i * 3, 3, 3, 0);
    }
    r->fill_rect(cx + 4, cy - 8, 6, 3, 0);   // 箭头横
    r->fill_rect(cx + 7, cy - 8, 3, 6, 0);   // 箭头竖
  }

  /* 休眠：月牙 */
  void draw_sleep_icon(Renderer *r, int cx, int cy)
  {
    r->fill_circle(cx - 2, cy, 13, 0);
    r->fill_circle(cx + 5, cy - 4, 11, 255);
  }

  void draw_slider(Renderer *r, const char *label, int value, int label_y, int cy, int drag_id)
  {
    const int W = UiTheme::SCREEN_W;
    ui_text(r, 32, label_y, label, true);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d", value);
    int vw = r->get_text_width(vb);
    ui_text(r, W - 32 - vw, label_y, vb);

    int kx = SLIDER_X0 + (SLIDER_X1 - SLIDER_X0) * value / 100;

    /* 线框轨道：白底黑描边，已选段深墨实心。 */
    const int th = 8;
    ui_round_fill(r, SLIDER_X0, cy - th / 2, SLIDER_X1 - SLIDER_X0, th, th / 2, Kk::PAPER);
    if (kx > SLIDER_X0)
    {
      int fw = kx - SLIDER_X0;
      if (fw < th) fw = th;
      r->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(r, SLIDER_X0, cy - th / 2, fw, th, th / 2, UiTheme::G_ACCENT);
    }
    ui_round_stroke(r, SLIDER_X0, cy - th / 2, SLIDER_X1 - SLIDER_X0, th, th / 2, 2,
                    Kk::INK);
    r->needs_gray(UiTheme::G_ACCENT);
    r->fill_circle(kx, cy, 14, UiTheme::G_ACCENT);
    r->fill_circle(kx, cy, 5, 255);

    g_ui_controls.add(SLIDER_X0 - 24, cy - 30, (SLIDER_X1 - SLIDER_X0) + 48, 60,
                      drag_id, UI_CTL_DRAG);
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

void QuickPanelPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  const int W = Kk::W;
  const int M = Kk::MARGIN;
  const int CW = W - M * 2;

  ui_dither_mask(renderer, 0, PANEL_H, W, Kk::H - PANEL_H);
  ui_round_fill(renderer, 0, 0, W, PANEL_H + 32, 32, Kk::PAPER);
  renderer->fill_rect(0, 0, W, 32, Kk::PAPER);
  ui_round_fill(renderer, W / 2 - 32, 16, 64, 6, 3, Kk::INK);

  /* 只有面板下方区域算「外部」；面板内空白点击不应关闭 */
  g_ui_controls.add(0, PANEL_H, W, Kk::H - PANEL_H, ID_BG, UI_CTL_TAP);

  Kk::text(renderer, M, 36, "快捷面板", 30, true, Kk::INK);
  Kk::icon_button(renderer, W - M - 24, 56, 48, Kk::IC_MINUS, Kk::IC_SM, true, Kk::INK);
  g_ui_controls.add(W - M - 48, 32, 48, 48, ID_CLOSE, UI_CTL_TAP);

  /* 前光：两张独立卡片 */
  struct S { const char *label; int value; int id; int y; };
  S sl[2] = {{"冷光", ui_settings().cold, ID_COLD_SLIDER, 100},
             {"暖光", ui_settings().warm, ID_WARM_SLIDER, 252}};
  for (int i = 0; i < 2; i++)
  {
    ui_round_fill(renderer, M, sl[i].y, CW, 140, Kk::R_CARD, Kk::PAPER);
    ui_round_stroke(renderer, M, sl[i].y, CW, 140, Kk::R_CARD, 2, Kk::INK);
    Kk::text(renderer, M + 24, sl[i].y + 20, sl[i].label, 24, false, Kk::INK);
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d%%", sl[i].value);
    Kk::text_r(renderer, W - M - 24, sl[i].y + 20, vb, 24, false, Kk::SUBTLE);
    int cy = sl[i].y + 86;
    ui_round_fill(renderer, M + 24, cy - 2, CW - 48, 4, 2, Kk::INK);
    if (sl[i].value > 0)
      ui_round_fill(renderer, M + 24, cy - 5, (CW - 48) * sl[i].value / 100, 10, 5, Kk::INK);
    int kx = M + 24 + (CW - 48) * sl[i].value / 100;
    renderer->fill_circle(kx, cy, 15, Kk::INK);
    renderer->fill_circle(kx, cy, 6, Kk::PAPER);
    g_ui_controls.add(M + 4, cy - 28, CW - 8, 56, sl[i].id, UI_CTL_DRAG);
  }

  /* 刷新模式 */
  Kk::text(renderer, M, 416, "刷新模式", 24, false, Kk::INK);
  int cur = screen_get_full_refresh_period();
  const int seg_x = M, seg_w = CW / 4;
  ui_round_fill(renderer, seg_x, 450, seg_w * 4, 64, 32, Kk::PAPER);
  ui_round_stroke(renderer, seg_x, 450, seg_w * 4, 64, 32, 2, Kk::INK);
  static const int SEG_VALUES[4] = {-1, 5, 10, 0};
  static const char *SEG_LABELS[4] = {"极速", "每5页", "每10页", "每次"};
  for (int i = 0; i < 4; i++)
  {
    int x = seg_x + i * seg_w;
    bool sel = (SEG_VALUES[i] == cur);
    if (sel)
      ui_round_fill(renderer, x + 4, 454, seg_w - 8, 56, 28, Kk::INK);
    Kk::text_c(renderer, x + seg_w / 2, 450 + (64 - 24) / 2 - 2,
               SEG_LABELS[i], 24, false, sel ? Kk::PAPER : Kk::INK);
    g_ui_controls.add(x, 450, seg_w, 64, ID_SEG_BASE + i, UI_CTL_TAP);
  }

  /* 蓝牙 / 全刷 / 锁屏 */
  const int cy = 580;
  const int rad = 34;
  const int cxs[3] = {M + CW / 6, M + CW / 2, M + CW * 5 / 6};
  char bt_label[12];
  rt_snprintf(bt_label, sizeof(bt_label), "%s",
              bluetooth_ui_enabled ? (g_bluetooth_connected ? "已联网" : "已开启")
                                   : "蓝牙");
  const char *labels[3] = {bt_label, "全刷", "锁屏"};
  static const int ids[3] = {ID_BT, ID_FULL, ID_SLEEP};
  static const Kk::Icon icons[3] = {Kk::IC_BT, Kk::IC_SETTINGS, Kk::IC_BOOKMARK};
  for (int i = 0; i < 3; i++)
  {
    bool on = (i == 0 && bluetooth_ui_enabled);
    renderer->fill_circle(cxs[i], cy, rad, Kk::PAPER);
    ui_round_stroke(renderer, cxs[i] - rad, cy - rad, rad * 2, rad * 2, rad, 2, Kk::INK);
    if (on) renderer->fill_circle(cxs[i], cy, rad - 3, Kk::INK);
    Kk::icon(renderer, icons[i], cxs[i], cy, 32, on ? Kk::PAPER : Kk::INK);
    Kk::text_c(renderer, cxs[i], cy + rad + 12, labels[i], 20, false, Kk::INK);
    g_ui_controls.add(cxs[i] - rad, cy - rad, rad * 2, rad * 2 + 40, ids[i], UI_CTL_TAP);
  }

}

void QuickPanelPage::applySlider(int id, int x)
{
  const int x0 = UiTheme::MARGIN + 24;
  const int x1 = UiTheme::SCREEN_W - UiTheme::MARGIN - 24;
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
  case ID_LOCK:
    ui_request_sleep = 1;
    app.requestPop(1);
    break;
  default:
    if (id >= ID_SEG_BASE && id < ID_SEG_BASE + 4)
    {
      screen_set_full_refresh_period(SEG_VALUES[id - ID_SEG_BASE]);
      ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
      app.markDirty();
      break;
    }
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
