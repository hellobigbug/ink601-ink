#include "SF32_TouchControls.h"
#include <Renderer/Renderer.h>
#include "Actions.h"
#include "epd_driver.h"
#include "ui/ui_core.h"

#include "drv_touch.h"

extern "C" int epd_display_scan_busy(void);

/* bc_601 触摸链路诊断：由 msh tpstat 读取 */
extern "C" {
volatile unsigned bc601_ui_calls, bc601_ui_downs, bc601_ui_ups, bc601_ui_hits;
volatile int bc601_ui_last_x, bc601_ui_last_y, bc601_ui_last_evt, bc601_ui_last_action;
}

rt_err_t SF32_TouchControls::tp_rx_indicate(rt_device_t dev, rt_size_t size)
{
    SF32_TouchControls *instance = static_cast<SF32_TouchControls*> (dev->user_data);
    struct touch_message touch_data;
    rt_uint16_t x,y;

    /*Read touch point data*/
    rt_device_read(dev, 0, &touch_data, 1);

    //Rotate anti-clockwise 90 degree
    x = LCD_VER_RES_MAX - touch_data.y - 1;
    y = touch_data.x;

    bc601_ui_calls++;
    bc601_ui_last_evt = touch_data.event;
    bc601_ui_last_x = x;
    bc601_ui_last_y = y;
    if (TOUCH_EVENT_DOWN == touch_data.event)
        bc601_ui_downs++;
    else if (TOUCH_EVENT_UP == touch_data.event)
        bc601_ui_ups++;

    /* 新系统 UI：只把原始坐标入队，手势识别与命中测试在主循环完成。
     * 驱动回调可能运行在中断/驱动线程，不在这里绘制。
     * GT6972 按住期间约 100Hz 连续上报 DOWN：全部入队会冲垮队列、丢掉 UP，
     * 表现为"按下两秒才有反应"。这里做去重合并（官方同款策略）：
     * 每次按压只发一个 DOWN，按住不动不发，移动≥3px 且间隔≥30ms 才发 MOVE，
     * UP 必发。 */
    if (ui_new_input_enabled && ui_touch_queue != RT_NULL)
    {
        static bool s_pressed = false;
        static rt_tick_t s_last_send = 0;
        static int s_last_x = 0, s_last_y = 0;
        /* 刷屏期间 GT967 会被 EPD 驱动噪声误报：以前整批丢弃，连点翻页
         * 必须等刷完再点。现在照常入队但打 UI_TP_SCAN_BUSY 标记，主循环
         * 只把通过完整手势校验的翻页意图预排队，噪声/菜单触摸仍丢弃。
         * 去重合并照常生效，噪声突发不会冲垮队列。 */
        const bool scan_busy = epd_display_scan_busy() != 0;
        /* 睡眠态只认电源键：触摸既不入队也不唤醒主循环。
         * 同时清掉按压状态，唤醒后第一下触摸仍按 DOWN 处理。 */
        if (ui_touch_sleeping)
        {
            s_pressed = false;
            return RT_EOK;
        }
        UiTouchEvent evt;
        bool send = false;
        rt_tick_t now = rt_tick_get();

        if (TOUCH_EVENT_UP == touch_data.event)
        {
            s_pressed = false;
            evt.evt = UI_TP_UP;
            send = true;
        }
        else if (!s_pressed)
        {
            evt.evt = UI_TP_DOWN;
            send = true;
        }
        else
        {
            int dx = (int)x - s_last_x;
            int dy = (int)y - s_last_y;
            if (dx * dx + dy * dy >= 9 &&
                (now - s_last_send) >= rt_tick_from_millisecond(30))
            {
                evt.evt = UI_TP_MOVE;
                send = true;
            }
        }

        if (send)
        {
            if (scan_busy) evt.evt |= UI_TP_SCAN_BUSY;
            evt.x = x;
            evt.y = y;
            evt.ms = (uint32_t)rt_tick_get_millisecond();
            if (rt_mq_send(ui_touch_queue, &evt, sizeof(evt)) == RT_EOK)
            {
                if (evt.evt == UI_TP_DOWN)
                {
                    s_pressed = true;
                }
                s_last_x = x;
                s_last_y = y;
                s_last_send = now;
                instance->on_action(UI_TOUCH_EVENT);
            }
        }
    }
    return RT_EOK;
}

SF32_TouchControls::SF32_TouchControls(Renderer *renderer, ActionCallback_t on_action)
  : on_action(on_action), renderer(renderer)
{
    tp_device = rt_device_find("touch");
    if (!tp_device)
    {
        /* bc_601 触摸驱动未启用时为无触摸模式，仅按键操作 */
        rt_kprintf("no touch device found, touch disabled\n");
        return;
    }
      if (RT_EOK == rt_device_open(tp_device, RT_DEVICE_FLAG_RDONLY))
      {
          /*Setup rx indicate callback*/
          tp_device->user_data = (void *)this;
          rt_device_set_rx_indicate(tp_device, tp_rx_indicate);
      }
}


void SF32_TouchControls::powerOffTouch()
{
   if (tp_device)
    {
      rt_device_control(tp_device, RTGRAPHIC_CTRL_POWEROFF, NULL);
      rt_kprintf("touch close\n");
    } else {
        rt_kprintf("no touch device found\n");
    }
}
void SF32_TouchControls::powerOnTouch()
{
   if (tp_device) {
      rt_device_control(tp_device, RTGRAPHIC_CTRL_POWERON, NULL);
      rt_kprintf("touch open\n");
    } else {
        rt_kprintf("no touch device found\n");
    }
}