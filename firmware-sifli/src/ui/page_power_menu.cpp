#include "page_power_menu.h"

#include <rtthread.h>
#include <rthw.h>

#include "Renderer/Renderer.h"
#include "kk_ui.h"

namespace
{
/* 电源菜单整页（v4 无弹窗）：不透明页只注册自己的控件，
 * 不再需要全屏兜底热区防下层 id 撞号；id 仍用独占段 2949..2952。 */
const int ID_PWR_BACK = 2949;   /* 页眉返回 = 取消 */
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
  Kk::page_background(renderer);   /* 全屏纸白，无 backdrop 暗化 */
  ui_gray_begin();

  const int y0 = Kk::full_page_header(renderer, "电源", ID_PWR_BACK,
                                      "继续按住 10 秒将强制重启");
  Kk::full_page_action(renderer, y0, "关机", ID_SHUTDOWN);
  Kk::full_page_action(renderer, y0 + Kk::ROW_H, "重启", ID_REBOOT, true, true);
  Kk::full_page_action(renderer, y0 + Kk::ROW_H * 2, "取消", ID_CANCEL,
                       false, false, false);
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
  if (id == ID_CANCEL || id == ID_PWR_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult PowerMenuPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
