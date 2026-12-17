#pragma once
/* ESP-IDF heap_caps 兼容 shim：统一走 epub_mem 的 PSRAM memheap */
#include <stddef.h>
#include <stdint.h>
#include "epub_mem.h"
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
/* BC-601 没有内部 SRAM 堆：全部容量都在 epub_psram_memheap。 */
#define MALLOC_CAP_INTERNAL 0
static inline void *heap_caps_malloc(size_t s, uint32_t caps){(void)caps;return epub_mem_malloc(s);}
static inline void *heap_caps_calloc(size_t n, size_t s, uint32_t caps){(void)caps;return epub_mem_calloc(n,s);}
static inline void *heap_caps_realloc(void *p, size_t s, uint32_t caps){(void)caps;return epub_mem_realloc(p,s);}
static inline void heap_caps_free(void *p){epub_mem_free(p);}
extern struct rt_memheap epub_psram_memheap;
static inline size_t heap_caps_get_free_size(uint32_t caps){(void)caps;return epub_psram_memheap.available_size;}
/* 最大连续块近似：用 epub_mem 池的可用总量。偏大时 try_map_table 的 malloc 会失败并安全回退。 */
static inline size_t heap_caps_get_largest_free_block(uint32_t caps){(void)caps;return epub_psram_memheap.available_size;}
