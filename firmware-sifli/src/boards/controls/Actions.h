#pragma once

#include <functional>

typedef enum
{
  NONE,
  UP,
  DOWN,
  SELECT,
  UPGLIDE, // 长按（部分板级按键路径仍发送；新 UI 手势走 UiGesture）
  MSG_DRAW_LOW_POWER_PAGE,
  MSG_DRAW_CHARGE_PAGE,
  MSG_DRAW_WELCOME_PAGE,
  MSG_UPDATE_CHARGE_STATUS,
  MSG_BATTERY_CHECK,
  UI_TOUCH_EVENT, // 新 UI：原始触摸已入 ui_touch_queue，仅用于唤醒主循环
  MSG_POWER_WAKE  // 电源键单击：睡眠态下唯一允许唤醒主循环的消息
} UIAction;

typedef std::function<void(UIAction)> ActionCallback_t;