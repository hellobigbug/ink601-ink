#include "page_power_menu.h"

#include <rtthread.h>
#include <rthw.h>

#include "Renderer/Renderer.h"
#include "kk_ui.h"

namespace
{
/* 电源菜单是非不透明浮层：下面那一页的控件仍然在命中表里，点到弹窗外会把
 * 下层控件的 id 交给本页处理。以前这里用 2700..2702，和“日期与时间”页的
 * 返回/自动同步/时区撞号，在那一页长按电源键后点返回箭头会直接关机、
 * 点“自动同步时间”会重启。换成独占的一段，并加一个全屏兜底热区。 */
const int ID_PWR_BG = 2949;
const int ID_SHUTDOWN = 2950;
const int ID_REBOOT = 2951;
const int ID_CANCEL = 2952;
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
  /* 先登记全屏兜底：弹窗以外的点击一律吞掉，不把下层控件的 id 交给本页。 */
  g_ui_controls.add(0, 0, W, Kk::H, ID_PWR_BG, UI_CTL_TAP);

  /* 窄一点的圆角弹窗 r16 */
  Kk::fill(renderer, 98, 308, 562, 420, 16, Kk::PAPER);
  if (Kk::themeBw()) ui_round_stroke(renderer, 98, 308, 562, 420, 16, 2, Kk::INK);
  Kk::text(renderer, 132, 338, "电源", 34, true, Kk::INK);
  Kk::text(renderer, 132, 384, "继续按住 10 秒将强制重启", 22, false, Kk::G_SUB);

  /* 关机 / 重启两行同尺寸同圆角（原来 30 / 16） */
  Kk::fill(renderer, 122, 430, 514, 78, Kk::R_CONTROL, Kk::G_CARD);
  Kk::text(renderer, 150, 456, "关机", 24, true, Kk::INK);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, 606, 469, Kk::CHEVRON_SIZE, Kk::INK);
  g_ui_controls.add(122, 430, 514, 78, ID_SHUTDOWN, UI_CTL_TAP);

  Kk::fill(renderer, 122, 524, 514, 78, Kk::R_CONTROL, Kk::G_ACCENT);
  Kk::text_crisp(renderer, 150, 550, "重启", 24, true, Kk::PAPER);
  Kk::icon(renderer, Kk::IC_CHEVRON_R, 606, 563, Kk::CHEVRON_SIZE, Kk::PAPER);
  g_ui_controls.add(122, 524, 514, 78, ID_REBOOT, UI_CTL_TAP);

  Kk::text_c(renderer, 379, 642, "取消", 22, false, Kk::G_MUTE);
  g_ui_controls.add(122, 610, 514, 66, ID_CANCEL, UI_CTL_TAP);
  ui_gray_end();
}

UiEventResult PowerMenuPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_PWR_BG) return UiEventResult::HANDLED;   /* 弹窗外：只吞掉，不误触 */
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
