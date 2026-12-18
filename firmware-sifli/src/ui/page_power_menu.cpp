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
  const int W = Kk::W;
  ui_gray_begin();
  ui_dither_mask(renderer, 0, 0, W, Kk::H);

  /* 窄一点的圆角弹窗 r20 */
  Kk::fill(renderer, 98, 308, 562, 420, 20, Kk::PAPER);
  Kk::text(renderer, 132, 338, "电源", 34, true, Kk::INK);
  Kk::text(renderer, 132, 384, "继续按住 10 秒将强制重启", 22, false, Kk::G_SUB);

  Kk::fill(renderer, 122, 430, 514, 78, 14, Kk::G_CARD);
  Kk::text(renderer, 150, 456, "关机", 24, true, Kk::INK);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, 606, 469, 22, Kk::INK);
  g_ui_controls.add(122, 430, 514, 78, ID_SHUTDOWN, UI_CTL_TAP);

  Kk::fill(renderer, 122, 524, 514, 78, 14, Kk::G_ACCENT);
  Kk::text(renderer, 150, 550, "重启", 24, true, Kk::PAPER);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, 606, 563, 22, Kk::PAPER);
  g_ui_controls.add(122, 524, 514, 78, ID_REBOOT, UI_CTL_TAP);

  Kk::text_c(renderer, 379, 642, "取消", 22, false, Kk::G_MUTE);
  g_ui_controls.add(122, 610, 514, 66, ID_CANCEL, UI_CTL_TAP);
  ui_gray_end();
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
