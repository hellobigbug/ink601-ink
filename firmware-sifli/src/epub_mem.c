

#include <rtthread.h>
#include "mem_section.h"

#ifdef SF32LB57X
#define EPUB_MEMHEAP_POOL_SIZE (4*1024*1024)
#else
/* bc_601 PSRAM 硬件实测 16MB。
 * 布局：代码 0~6MB + 数据 6~16MB(10MB)，数据区含 framebuffer(1.1M)+本池 6M，余量充足。
 * 注意：RAM patch 打印的 "psram size:0x800000" 是刷机工具配置值，与本机硬件无关。 */
#define EPUB_MEMHEAP_POOL_SIZE (6*1024*1024)
#endif

struct rt_memheap epub_psram_memheap;

L2_NON_RET_BSS_SECT_BEGIN(epub_memheap)
L2_NON_RET_BSS_SECT(epub_memheap, ALIGN(4) static uint8_t epub_psram_memheap_pool[EPUB_MEMHEAP_POOL_SIZE]);
L2_NON_RET_BSS_SECT_END
extern rt_uint32_t used_sram_size(void);
extern rt_uint32_t max_sram_size(void);


static int app_cahe_memheap_init(void)
{
    rt_memheap_init(&epub_psram_memheap, "epub_psram_memheap", (void *)epub_psram_memheap_pool, EPUB_MEMHEAP_POOL_SIZE);

    return 0;
}
INIT_PREV_EXPORT(app_cahe_memheap_init);

static int is_memheap_addr(uint8_t *ptr)
{
    if((ptr >= &epub_psram_memheap_pool[0]) &&
        (ptr < &epub_psram_memheap_pool[EPUB_MEMHEAP_POOL_SIZE]))
        return 1;
    else
        return 0;
}

void *epub_mem_malloc(size_t size)
{
    uint8_t *p = NULL;

    p = (uint8_t *)rt_memheap_alloc(&epub_psram_memheap, size);

    if (!p)
    {
        /* 池耗尽只记录并返回 NULL，让调用方判空降级；不在这里断言/复位。 */
        rt_kprintf("epub_mem_alloc: size %d failed, pool free=%d\n",
                   (int)size, (int)epub_psram_memheap.available_size);
        return 0;
    }

    return p;
}

void epub_mem_free(void *p)
{
    if (!p) return;
    /* 只释放本池指针：外部传进来的非本池指针直接记日志并丢弃，
     * 免得 rt_memheap_free 按本池头部去合并而破坏堆结构。 */
    if (!is_memheap_addr((uint8_t *)p))
    {
        rt_kprintf("epub_mem_free: %p not in epub pool, ignored\n", p);
        return;
    }
    rt_memheap_free(p);
}

void *epub_mem_realloc(void *rmem, size_t newsize)
{
    void *p = rt_memheap_realloc(&epub_psram_memheap, rmem, newsize);
    if (!p && newsize != 0)
    {
        rt_kprintf("epub_mem_realloc: size %d failed, pool free=%d\n",
                   (int)newsize, (int)epub_psram_memheap.available_size);
    }
    return p;
}


void *epub_mem_calloc(size_t nelem, size_t elsize)
{
    void *p = rt_memheap_calloc(&epub_psram_memheap, nelem, elsize);
    if (!p)
    {
        rt_kprintf("epub_mem_calloc: %d x %d failed, pool free=%d\n",
                   (int)nelem, (int)elsize, (int)epub_psram_memheap.available_size);
    }
    return p;
}

void *cxx_mem_allocate(size_t size)
{
    /* C++ 的 operator new 走这里（SDK cxx_crt.cpp）。分配失败必须返回 NULL，
     * 由业务侧判空走降级路径；注意 libstdc++/tinyxml2 里未判空的 new 仍会崩，
     * 所以调用方要自己判空。 */
    void *p = epub_mem_malloc(size);
    if (!p)
    {
        rt_kprintf("[cxx] operator new(%d) failed, pool free=%d\n",
                   (int)size, (int)epub_psram_memheap.available_size);
    }
    return p;
}

void cxx_mem_free(void *ptr)
{
    return epub_mem_free(ptr);
}



rt_uint32_t heap_free_size(void)
{
    rt_uint32_t heap_free_size = max_sram_size() - used_sram_size();
    rt_uint32_t psram_heap_free_size = epub_psram_memheap.available_size;
  
    return  heap_free_size + psram_heap_free_size;
}


/*==========================================================================
 * FreeType �ڴ��������
 *========================================================================*/
#ifdef PKG_FREETYPE
#include <string.h>

void *ft_smalloc(size_t nbytes)
{
    return epub_mem_malloc(nbytes);
}

void ft_sfree(void *ptr)
{
    epub_mem_free(ptr);
}

void *ft_srealloc(void *ptr, size_t nbytes)
{
    return epub_mem_realloc(ptr, nbytes);
}

void *ft_scalloc(size_t count, size_t size)
{
    return epub_mem_calloc(count, size);
}
#endif /* PKG_FREETYPE */
