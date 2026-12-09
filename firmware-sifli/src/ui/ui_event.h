#pragma once

// 新系统 UI 的输入事件。手势在 main 循环里由 UiGestureRecognizer 生成，
// 页面只处理语义化后的手势，不再区分按键/触摸来源。
enum class UiGesture
{
  NONE = 0,
  TAP,
  LONG,
  SWIPE_UP,
  SWIPE_DOWN,
  SWIPE_LEFT,
  SWIPE_RIGHT
};

struct UiInput
{
  UiGesture gesture;
  int x;
  int y;
  int start_x;
  int start_y;
};

// 控件可接受的手势位（TAP/LONG）；滑动交给页面级 onInput 处理；
// DRAG 标记可拖拽控件（滑条），由 UiApp 的拖动管线单独处理。
enum
{
  UI_CTL_TAP = 1,
  UI_CTL_LONG = 2,
  UI_CTL_DRAG = 4
};
