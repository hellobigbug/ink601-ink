#pragma once
#include <stddef.h>
struct rt_memheap { size_t available_size; };
int rt_kprintf(const char *format, ...);
