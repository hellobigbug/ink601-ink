#pragma once
#include <stddef.h>
#include <stdio.h>
struct rt_memheap { size_t available_size; };
int rt_kprintf(const char *format, ...);
typedef unsigned long rt_tick_t;
#define rt_snprintf snprintf
#ifdef __cplusplus
extern "C" {
#endif
rt_tick_t rt_tick_get_millisecond(void);
#ifdef __cplusplus
}
#endif
