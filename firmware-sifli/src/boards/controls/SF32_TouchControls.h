#pragma once

#include "TouchControls.h"
#include <rtthread.h>

class Renderer;

class SF32_TouchControls : public TouchControls
{
private:
  ActionCallback_t on_action;
  Renderer *renderer = nullptr;
  rt_device_t tp_device = nullptr;

public:
  static rt_err_t tp_rx_indicate(rt_device_t dev, rt_size_t size);
  SF32_TouchControls(Renderer *renderer, ActionCallback_t on_action);
  void powerOnTouch() override;   
  void powerOffTouch() override;
};
