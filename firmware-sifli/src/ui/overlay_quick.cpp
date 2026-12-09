#include "overlay_quick.h"

#include <rtthread.h>
#include <stdio.h>

#include "epub_screen.h"
#include "ui_settings.h"
#include "ui_board.h"
#include "reading_settings.h"

namespace
{
  const int ID_BG = 700;
  const int ID_BT = 701;
  const int ID_FULL = 707;
  const int ID_SLEEP = 708;
  const int ID_CLOSE = 709;
  const int ID_COLD_SLIDER = 720;
  const int ID_WARM_SLIDER = 721;
  const int ID_SEG_BASE = 730;   // 730..733 刷新模式分段

  const int PANEL_H = 512;
  const int SLIDER_X0 = 48;
  const int SLIDER_X1 = UiTheme::SCREEN_W - 48;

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

    /* 轨道 G11 → 已选段 G4 → 实心旋钮 + 白心。
     * 与首页进度条、导航栏当前项共用同一套「浅轨道 / 深墨已选」读法。 */
    const int th = 8;
    r->needs_gray(UiTheme::G_HAIR);
    ui_round_fill(r, SLIDER_X0, cy - th / 2, SLIDER_X1 - SLIDER_X0, th, th / 2,
                  UiTheme::G_HAIR);
    if (kx > SLIDER_X0)
    {
      int fw = kx - SLIDER_X0;
      if (fw < th) fw = th;
      r->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(r, SLIDER_X0, cy - th / 2, fw, th, th / 2, UiTheme::G_ACCENT);
    }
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
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 1;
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

  const int W = UiTheme::SCREEN_W;
  const int lh = renderer->get_line_height();

  // 面板以下：细密黑点遮罩压暗背景
  ui_dither_mask(renderer, 0, PANEL_H, W, UiTheme::SCREEN_H - PANEL_H);

  /* 抽屉：上沿贴屏幕边（直角），下沿走 R_LG 圆角。
   * 之前是 24px 固定圆角 + 一条 3px 黑线收口，黑线会把面板切成一个"盒子"。 */
  ui_round_fill(renderer, 0, 0, W, PANEL_H + UiTheme::R_LG, UiTheme::R_LG, 255);
  renderer->fill_rect(0, 0, W, UiTheme::R_LG, 255);

  /* 拖手柄：64×6 胶囊，是「这块可以下拉」的唯一视觉提示 */
  renderer->needs_gray(UiTheme::G_HAIR);
  ui_round_fill(renderer, W / 2 - 32, 16, 64, 6, 3, UiTheme::G_HAIR);

  // 全屏拦截层（点面板外关闭）
  g_ui_controls.add(0, 0, W, UiTheme::SCREEN_H, ID_BG, UI_CTL_TAP);

  ui_text(renderer, UiTheme::MARGIN, 40, "快捷面板", true);
  ui_text_gray(renderer, UiTheme::MARGIN, 40 + lh + 6, "冷暖光可同时调整", false,
               UiTheme::G_AUX);

  ui_ring_button(renderer, W - 52, 58, 22, "×");
  g_ui_controls.add(W - 76, 34, 48, 48, ID_CLOSE, UI_CTL_TAP);

  // 亮度滑条
  draw_slider(renderer, "冷光", ui_settings().cold, 112, 172, ID_COLD_SLIDER);
  draw_slider(renderer, "暖光", ui_settings().warm, 196, 256, ID_WARM_SLIDER);

  // 刷新模式：分段一键直选（浅灰容器 + 深灰实心当前项）
  ui_text(renderer, UiTheme::MARGIN, 300, "刷新模式", true);
  int cur = screen_get_full_refresh_period();
  int seg_x = UiTheme::MARGIN, seg_w = (W - UiTheme::MARGIN * 2) / 4;
  renderer->needs_gray(UiTheme::G_CARD);
  ui_round_fill(renderer, seg_x, 320, seg_w * 4, 56, UiTheme::R_MD, UiTheme::G_CARD);
  for (int i = 0; i < 4; i++)
  {
    int x = seg_x + i * seg_w;
    bool sel = (SEG_VALUES[i] == cur);
    if (sel)
    {
      renderer->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(renderer, x + 4, 324, seg_w - 8, 48, UiTheme::R_MD, UiTheme::G_ACCENT);
    }
    int tw = renderer->get_text_width(SEG_LABELS[i], sel);
    renderer->set_text_fg(sel ? 15 : 0);
    ui_text(renderer, x + (seg_w - tw) / 2, 324 + (48 - lh) / 2, SEG_LABELS[i], sel);
    renderer->set_text_fg(0);
    g_ui_controls.add(x, 320, seg_w, 56, ID_SEG_BASE + i, UI_CTL_TAP);
  }

  // 圆环按钮：蓝牙 / 全刷 / 休眠
  const int cy = 428;
  const int rad = 32;
  const int cxs[3] = {127, 379, 631};
  const char *labels[3] = {"蓝牙", "全刷", "休眠"};
  const int ids[3] = {ID_BT, ID_FULL, ID_SLEEP};
  for (int i = 0; i < 3; i++)
  {
    /* 已开启/按下 = 深灰实心 + 反白图标；可点未激活 = 白面 + G11 发丝环。
     * 上一版未激活是灰实心圆，三个并排是一排沉甸甸的灰饼。 */
    bool on = (i == 0 && bluetooth_ui_enabled);
    if (on)
    {
      renderer->needs_gray(UiTheme::G_ACCENT);
      renderer->fill_circle(cxs[i], cy, rad, UiTheme::G_ACCENT);
    }
    else
    {
      renderer->fill_circle(cxs[i], cy, rad, 255);
      renderer->needs_gray(UiTheme::G_HAIR);
      ui_round_stroke(renderer, cxs[i] - rad, cy - rad, rad * 2, rad * 2, rad, 2,
                      UiTheme::G_HAIR);
    }
    int tw = renderer->get_text_width(labels[i]);
    ui_text(renderer, cxs[i] - tw / 2, cy + rad + 12, labels[i], on);
    g_ui_controls.add(cxs[i] - rad, cy - rad, rad * 2, rad * 2 + 12 + lh,
                      ids[i], UI_CTL_TAP);
  }

  draw_bt_icon(renderer, cxs[0], cy, bluetooth_ui_enabled ? 255 : 0);
  draw_full_icon(renderer, cxs[1], cy);
  draw_sleep_icon(renderer, cxs[2], cy);

  ui_gray_end();
}

void QuickPanelPage::applySlider(int id, int x)
{
  int pct = (x - SLIDER_X0) * 100 / (SLIDER_X1 - SLIDER_X0);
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
