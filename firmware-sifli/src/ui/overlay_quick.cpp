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

  const int PANEL_H = 480;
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
    r->fill_rect(SLIDER_X0, cy - 1, SLIDER_X1 - SLIDER_X0, 3, 0);   // 轨道
    if (kx > SLIDER_X0)
      r->fill_rect(SLIDER_X0, cy - 3, kx - SLIDER_X0, 7, 0);        // 已选段加粗
    r->fill_circle(kx, cy, 15, 0);                                  // 圆环旋钮
    r->fill_circle(kx, cy, 10, 255);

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

  // 白色抽屉（底部圆角）
  ui_round_fill(renderer, 0, 0, W, PANEL_H + 24, 24, 255);
  renderer->fill_rect(0, 0, W, 24, 255);
  renderer->fill_rect(0, PANEL_H - 2, W, 3, 0);

  // 全屏拦截层（点面板外关闭）
  g_ui_controls.add(0, 0, W, UiTheme::SCREEN_H, ID_BG, UI_CTL_TAP);

  ui_text(renderer, 32, 18, "快捷设置", true);
  ui_ring_button(renderer, W - 52, 42, 24, "×");
  g_ui_controls.add(W - 76, 18, 48, 48, ID_CLOSE, UI_CTL_TAP);

  // 亮度滑条
  draw_slider(renderer, "冷光", ui_settings().cold, 84, 124, ID_COLD_SLIDER);
  draw_slider(renderer, "暖光", ui_settings().warm, 164, 204, ID_WARM_SLIDER);

  // 刷新模式：分段一键直选
  ui_text(renderer, 32, 244, "刷新模式", true);
  int cur = screen_get_full_refresh_period();
  int seg_x = 32, seg_w = (W - 64) / 4;
  ui_round_stroke(renderer, seg_x, 276, seg_w * 4, 52, 12, 2);
  for (int i = 0; i < 4; i++)
  {
    int x = seg_x + i * seg_w;
    bool sel = (SEG_VALUES[i] == cur);
    if (sel)
    {
      /* 选中：内缩描边加重 + 加粗黑字，不填实心黑（快刷下实心黑易残影） */
      const int pad = 4;
      ui_round_stroke(renderer, x + pad, 276 + pad, seg_w - 2 * pad, 52 - 2 * pad, 8, 3);
    }
    int tw = renderer->get_text_width(SEG_LABELS[i], sel);
    ui_text(renderer, x + (seg_w - tw) / 2, 276 + (52 - lh) / 2, SEG_LABELS[i], sel);
    if (i > 0) renderer->fill_rect(x, 282, 2, 40, 0);
    g_ui_controls.add(x, 276, seg_w, 52, ID_SEG_BASE + i, UI_CTL_TAP);
  }

  // 圆环按钮：蓝牙 / 全刷 / 休眠，环内特征图标 + 环下标签
  const int cy = 392;
  const int rad = 34;
  const int cxs[3] = {127, 379, 631};
  const char *labels[3] = {"蓝牙", "全刷", "休眠"};
  const int ids[3] = {ID_BT, ID_FULL, ID_SLEEP};
  ui_ring_button(renderer, cxs[0], cy, rad, "", bluetooth_ui_enabled);
  ui_ring_button(renderer, cxs[1], cy, rad, "");
  ui_ring_button(renderer, cxs[2], cy, rad, "");
  draw_bt_icon(renderer, cxs[0], cy, bluetooth_ui_enabled ? 255 : 0);
  draw_full_icon(renderer, cxs[1], cy);
  draw_sleep_icon(renderer, cxs[2], cy);
  for (int i = 0; i < 3; i++)
  {
    int tw = renderer->get_text_width(labels[i]);
    ui_text(renderer, cxs[i] - tw / 2, cy + rad + 10, labels[i]);
    g_ui_controls.add(cxs[i] - rad, cy - rad, rad * 2, rad * 2 + 10 + lh,
                      ids[i], UI_CTL_TAP);
  }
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
