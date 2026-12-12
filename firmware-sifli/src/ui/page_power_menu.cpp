#include "page_power_menu.h"

#include <rtthread.h>
#include <rthw.h>

#include "Renderer/Renderer.h"
#include "kk_ui.h"

namespace
{
const int ID_SHUTDOWN = 2700;
const int ID_REBOOT = 2701;
const int ID_CANCEL = 2702;
}

void PowerMenuPage::enter(UiApp &app)
{
  (void)app;
  g_pwr_dialog_open = 1;
}

void PowerMenuPage::leave(UiApp &app)
{
  (void)app;
  g_pwr_dialog_open = 0;
}

void PowerMenuPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  const int saved = epd_font_ft_get_size();
  const int W = Kk::W;
  const int M = Kk::MARGIN;
  const int CW = W - M * 2;

  /* 压暗背景（纯黑白网点，快速局刷安全） */
  ui_dither_mask(renderer, 0, 0, W, Kk::H);

  const int CY = 330, CH = 400;
  ui_round_fill(renderer, M, CY, CW, CH, 28, Kk::PAPER);
  ui_round_stroke(renderer, M, CY, CW, CH, 28, 3, Kk::INK);
  Kk::text_c(renderer, W / 2, CY + 36, "电源", 30, true, Kk::INK);
  Kk::text_c(renderer, W / 2, CY + 86, "继续按住 10 秒将强制重启", 20, false, Kk::SUBTLE);

  /* 关机（描边）/ 重启（实心） */
  const int BH = 76;
  int bx = M + 28, bw = CW - 56;
  int y1 = CY + 140;
  ui_round_fill(renderer, bx, y1, bw, BH, 20, Kk::PAPER);
  ui_round_stroke(renderer, bx, y1, bw, BH, 20, 2, Kk::INK);
  Kk::text_c(renderer, W / 2, y1 + (BH - 24) / 2 - 2, "关机", 24, false, Kk::INK);
  g_ui_controls.add(bx, y1, bw, BH, ID_SHUTDOWN, UI_CTL_TAP);

  int y2 = y1 + BH + 16;
  ui_round_fill(renderer, bx, y2, bw, BH, 20, Kk::INK);
  Kk::text_c(renderer, W / 2, y2 + (BH - 24) / 2 - 2, "重启", 24, false, Kk::PAPER);
  g_ui_controls.add(bx, y2, bw, BH, ID_REBOOT, UI_CTL_TAP);

  Kk::text_c(renderer, W / 2, y2 + BH + 40, "取消", 22, false, Kk::SUBTLE);
  g_ui_controls.add(W / 2 - 80, y2 + BH + 22, 160, 52, ID_CANCEL, UI_CTL_TAP);

  epd_font_ft_set_size(saved);
}

UiEventResult PowerMenuPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_SHUTDOWN)
  {
    ui_request_shutdown = 1;
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_REBOOT)
  {
    rt_kprintf("[power] reboot by menu\n");
    rt_hw_cpu_reset();
    return UiEventResult::HANDLED;
  }
  if (id == ID_CANCEL)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult PowerMenuPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
