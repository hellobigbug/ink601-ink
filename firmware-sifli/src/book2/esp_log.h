#pragma once
#include <rtthread.h>
#define ESP_LOGI(tag, fmt, ...) rt_kprintf(fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) rt_kprintf(fmt, ##__VA_ARGS__)
#define ESP_LOGE(tag, fmt, ...) rt_kprintf(fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) do{}while(0)
