#pragma once
/* ESP-IDF esp_timer 兼容 shim：用 RT-Thread tick 换算微秒（RT_TICK_PER_SECOND=1000）。 */
#include <rtthread.h>
#include <stdint.h>
static inline int64_t esp_timer_get_time(void) {
    return (int64_t)rt_tick_get() * (1000000 / RT_TICK_PER_SECOND);
}