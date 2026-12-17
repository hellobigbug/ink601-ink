#include "SF32_ButtonControls.h"
#include "SF32Paper.h"
#include "button.h"

#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
#include <rtdevice.h>
#include "type.h"
extern rt_mq_t ui_queue;
extern AppUIState ui_state;
extern "C" {
extern volatile int ui_request_sleep;
extern volatile int ui_request_shutdown;
extern volatile int g_pwr_down;
extern volatile rt_tick_t g_pwr_down_ms;
extern volatile int g_pwr_dialog_open;
extern volatile int g_pwr_dialog_done;
}

/* bc_601 实体三键（官方硬件手册）：PA34 电源 / PA30 下翻页 / PA38 上翻页。
 * 电源键：唤醒态单击=睡眠（欢迎页），睡眠态单击=唤醒；长按=关机（休眠，PA34 PMU 唤醒=开机）。 */
/* 电源键：短按=睡眠/唤醒；按住 3 秒由主循环弹电源菜单；
 * 继续按到 10 秒强制重启。长按释放（BUTTON_LONG_PRESSED）不再直接关机。 */
static void bc601_power_key_handler(int32_t pin, button_action_t action)
{
    (void)pin;
    if (action == BUTTON_PRESSED)
    {
        g_pwr_down = 1;
        g_pwr_down_ms = rt_tick_get_millisecond();
        g_pwr_dialog_done = 0;
        /* 唤醒主循环做长按时长判定（不产生按键动作） */
        UIAction wake = UI_TOUCH_EVENT;
        rt_mq_send(ui_queue, &wake, sizeof(UIAction));
    }
    else if (action == BUTTON_CLICKED)
    {
        static rt_tick_t s_last_click = 0;
        rt_tick_t now = rt_tick_get_millisecond();
        g_pwr_down = 0;
        if (now - s_last_click < 800) return;   /* 防抖：连点只认一次 */
        s_last_click = now;
        if (ui_state == WELCOME_PAGE)
        {
            /* 睡眠中单击 = 唤醒；这是睡眠态唯一放行的消息 */
            UIAction wake = MSG_POWER_WAKE;
            rt_mq_send(ui_queue, &wake, sizeof(UIAction));
        }
        else if (!g_pwr_dialog_open)
        {
            /* 唤醒态单击 = 睡眠；用无副作用的唤醒消息让主循环处理 */
            ui_request_sleep = 1;
            UIAction wake = UI_TOUCH_EVENT;
            rt_mq_send(ui_queue, &wake, sizeof(UIAction));
        }
    }
    else if (action == BUTTON_LONG_PRESSED)
    {
        /* 注意：SDK 在按住 1 秒时就回调 LONG_PRESSED（不是释放），
         * 这里不能清 g_pwr_down，否则主循环永远等不到 3 秒弹窗。 */
        /* 睡眠态按住也按电源键处理：按键没有产生“单击”时仍能唤醒。 */
        if (ui_state == WELCOME_PAGE)
        {
            UIAction wake = MSG_POWER_WAKE;
            rt_mq_send(ui_queue, &wake, sizeof(UIAction));
        }
    }
    else if (action == BUTTON_RELEASED)
    {
        g_pwr_down = 0;
    }
}

static void bc601_pgdn_handler(int32_t pin, button_action_t action)
{
    (void)pin;
    if (action == BUTTON_CLICKED)
    {
        UIAction m = DOWN;
        rt_mq_send(ui_queue, &m, sizeof(UIAction));
    }
}

static void bc601_pgup_handler(int32_t pin, button_action_t action)
{
    (void)pin;
    if (action == BUTTON_CLICKED)
    {
        UIAction m = UP;
        rt_mq_send(ui_queue, &m, sizeof(UIAction));
    }
}
#endif /* BSP_USING_BOARD_SF32_OED_EPD_BC601 */


static ActionCallback_t action_cbk ;

#ifdef SF32LB57X

/*
 * 57 板：1 个按键 + 2 个 ADC 按键。
 * 三个按键共用一个 GPIO 引脚（BSP_KEY1_PIN）作为唤醒中断，
 * 按下后通过 ADC channel（ADC_BUTTON_GROUP1_ADC_DEV_CHANNEL）采样电压区分具体按键。
 */
static void dummy_button_event_handler(int32_t pin, button_action_t action)
{
    // 57 的按键全部走 ADC 按键路径，此 GPIO 回调仅作占位，不会真正被调用。
    (void)pin;
    (void)action;
}

#ifdef USING_ADC_BUTTON
static void adc_button_handler(uint8_t group_idx, int32_t btn_idx, button_action_t button_action)
{
    (void)group_idx;

    if (button_action == BUTTON_CLICKED)
    {
        if (0 == btn_idx)        action_cbk(UIAction::UP);
        else if (1 == btn_idx)   action_cbk(UIAction::SELECT);
        else if (2 == btn_idx)   action_cbk(UIAction::DOWN);
    }
    else if (button_action == BUTTON_LONG_PRESSED)
    {
        if (0 == btn_idx)        action_cbk(UIAction::UPGLIDE);
    }
}
#endif /* USING_ADC_BUTTON */

#else /* !SF32LB57X */

void button_event_handler(int32_t pin, button_action_t action)
{
#if defined (BSP_USING_BOARD_SF32_OED_EPD_V11) || defined(BSP_USING_BOARD_SF32_OED_EPD_V12_SPI) || defined(BSP_USING_BOARD_SF32_OED_EPD_V12) || defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
  {
      if (action == BUTTON_CLICKED)
      {
          action_cbk(UIAction::UP); 
      }
      else if (action == BUTTON_LONG_PRESSED)
      {
          rt_kprintf("长按   1");
          action_cbk(UIAction::UPGLIDE);
      }
  }
#else
  if (pin == EPD_KEY1)
  {
      if (action == BUTTON_CLICKED)
      {
          action_cbk(UIAction::DOWN); 
      }
  }

    else if (pin == EPD_KEY2)
    {
        if (action == BUTTON_CLICKED)
        {
            action_cbk(UIAction::SELECT); 
        }
        else if (action == BUTTON_LONG_PRESSED)
        {
            action_cbk(UIAction::UPGLIDE);
        }
    }
    else if (pin == EPD_KEY3)
    {
        if (action == BUTTON_CLICKED)
        {
            action_cbk(UIAction::UP); 
        }
    }
#endif
  
}

#ifdef EPD_KEY_GPADC
static void dummy_button_event_handler(int32_t pin, button_action_t action)
{
    // This function is a placeholder for buttons that do not require action handling.
    // It can be used to prevent assertion errors if no action is needed.
    (void)pin;
    (void)action;
}


#ifdef USING_ADC_BUTTON
static void adc_button_handler(uint8_t group_idx, int32_t pin, button_action_t button_action)
{
  rt_kprintf("adc_button_handler:%d,%d,%d\n", group_idx, pin, button_action);
  if (button_action == BUTTON_CLICKED)
  {
    if (0 == pin)        action_cbk(UIAction::SELECT);
    else if (1 == pin)   action_cbk(UIAction::DOWN);
  }
  else if (button_action == BUTTON_LONG_PRESSED)
  {
    if (0 == pin)        action_cbk(UIAction::UPGLIDE);
  }
}

#endif /* USING_ADC_BUTTON */
#endif /* EPD_KEY_GPADC */

#endif /* !SF32LB57X */

SF32_ButtonControls::SF32_ButtonControls(
    ActionCallback_t on_action)
    : on_action(on_action)
{
  int32_t id;
  button_cfg_t cfg;

#ifdef SF32LB57X
  cfg.pin = BSP_KEY1_PIN;

#ifdef BSP_KEY1_ACTIVE_HIGH
  cfg.active_state = BUTTON_ACTIVE_HIGH;
#else
  cfg.active_state = BUTTON_ACTIVE_LOW;
#endif

  cfg.mode = PIN_MODE_INPUT;
  cfg.button_handler = dummy_button_event_handler;
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);

#ifdef USING_ADC_BUTTON
  {
    adc_button_handler_t handlers[ADC_BUTTON_GROUP1_MAX_NUM];
    for (uint8_t i = 0; i < ADC_BUTTON_GROUP1_MAX_NUM; i++)
    {
      handlers[i] = adc_button_handler;
    }
    rt_err_t err = button_bind_adc_button(id, 0, ADC_BUTTON_GROUP1_MAX_NUM, handlers);
    RT_ASSERT(0 == err);
  }
#endif /* USING_ADC_BUTTON */

  if (SF_EOK != button_enable(id))
  {
      RT_ASSERT(0);
  }
#else /* !SF32LB57X */
  /* bc_601 实体三键：PA34 电源 / PA30 下翻页 / PA38 上翻页（官方硬件手册）。
   * 注意 EPD_KEY_GPADC=33 与 LM3630A HWEN(PA33) 冲突，不注册 ADC 键。 */
#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
  cfg.pin = 34;   /* PA34 电源键，按下为高 */
  cfg.active_state = BUTTON_ACTIVE_HIGH;
  cfg.mode = PIN_MODE_INPUT_PULLDOWN;
  cfg.button_handler = bc601_power_key_handler;
  cfg.debounce_time = 30;
  cfg.name = "pwr";
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
  RT_ASSERT(SF_EOK == button_enable(id));

  cfg.pin = 30;   /* PA30 下翻页 */
  cfg.button_handler = bc601_pgdn_handler;
  cfg.name = "pgdn";
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
  RT_ASSERT(SF_EOK == button_enable(id));

  cfg.pin = 38;   /* PA38 上翻页 */
  cfg.button_handler = bc601_pgup_handler;
  cfg.name = "pgup";
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
  RT_ASSERT(SF_EOK == button_enable(id));
#else
  cfg.pin = EPD_KEY1;

  cfg.active_state = BUTTON_ACTIVE_HIGH;
  cfg.mode = PIN_MODE_INPUT;
  cfg.button_handler = button_event_handler;
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
  if (SF_EOK != button_enable(id))
  {
      RT_ASSERT(0);
  }
 
#if !defined(BSP_USING_BOARD_SF32_OED_EPD_V12_SPI) && !defined(BSP_USING_BOARD_SF32_OED_EPD_V11) && !defined(BSP_USING_BOARD_SF32_OED_EPD_V12) && !defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
  cfg.pin = EPD_KEY2;
  cfg.active_state = BUTTON_ACTIVE_HIGH;
  cfg.mode = PIN_MODE_INPUT;
  cfg.button_handler = button_event_handler;
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
  if (SF_EOK != button_enable(id))
  {
      RT_ASSERT(0);
  }
  cfg.pin = EPD_KEY3;
  cfg.active_state = BUTTON_ACTIVE_HIGH;
  cfg.mode = PIN_MODE_INPUT;
  cfg.button_handler = button_event_handler;
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
  if (SF_EOK != button_enable(id))
  {
      RT_ASSERT(0);
  }
#endif /*!BSP_USING_BOARD_SF32_OED_EPD_V11*/
#ifdef EPD_KEY_GPADC
  cfg.pin = EPD_KEY_GPADC;
  cfg.active_state = BUTTON_ACTIVE_HIGH;
  cfg.mode = PIN_MODE_INPUT;
  cfg.button_handler = dummy_button_event_handler;
  id = button_init(&cfg);
  RT_ASSERT(id >= 0);
#ifdef USING_ADC_BUTTON
    adc_button_handler_t handler[2] = {adc_button_handler, adc_button_handler};
    rt_err_t err = button_bind_adc_button(id, 0, sizeof(handler)/sizeof(handler[0]), &handler[0]);
    RT_ASSERT(0 == err);
#endif
  if (SF_EOK != button_enable(id))
  {
      RT_ASSERT(0);
  }
#endif /* EPD_KEY_GPADC */
#endif /* !BSP_USING_BOARD_SF32_OED_EPD_BC601 */
#endif /* !SF32LB57X */

  action_cbk = on_action;
}


bool SF32_ButtonControls::did_wake_from_deep_sleep()
{

  return false;
}

UIAction SF32_ButtonControls::get_deep_sleep_action()
{
  return UIAction::NONE;
}
