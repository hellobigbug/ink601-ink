#include "cache_root.h"
#include "nand_extra.h"

const char *cache_root(void)
{
    /* 封面/书名索引/相册缓存放 TF 卡（容量大、掉电不丢、不占 SRAM/NAND）；
     * 渲染页缓存 pg 仍走 NAND（见 page_nand_cache）。 */
    return "/sdcard";
}
