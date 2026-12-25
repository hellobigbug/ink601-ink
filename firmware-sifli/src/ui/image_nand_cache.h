#ifndef IMAGE_NAND_CACHE_H
#define IMAGE_NAND_CACHE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 插图位图 NAND 缓存（2026-12-23）。
 *
 * 把已经抖动好的 4bpp 插图位图用 LZ4 压到 /cache/im，键是
 * （书籍 + 章节 + 图片序号 + 目标尺寸 + 标定代数）。命中时直接解压回 4bpp 缓冲，
 * 跳过整条“解压 ZIP 条目 + 解码 PNG/JPEG + 标定抖动”的链路：一张 228KB 的 PNG
 * 解码加抖动要几百毫秒，LZ4 解 388KB 只要十几毫秒。
 *
 * 整页缓存（page_nand_cache）的键里带全量排版设置，改一个字号就整体作废；
 * 插图缓存只看尺寸和标定代数，改字号后同一张图换个尺寸重解一次，但换回来的
 * 页面里其它图仍然命中。 */
void inc_set_book(const char *path);

/* 命中并解压进 bits 返回 1，否则 0。bytes 必须等于 4bpp 位图字节数。
 * has_gray 写回缓存里记录的“这一幅有没有中间灰阶”，决定刷新走不走灰阶表。 */
int inc_load(int chapter, int image, int width, int height, uint32_t cal_gen,
             uint8_t *bits, size_t bytes, int *has_gray);

/* 存一幅。渲染路径上只做一次 memcpy，真正的 LZ4 压缩和 NAND 写留到界面空闲时：
 * 同步写一次实测要 76~150ms，直接把带插图的页从 50ms 拖到 591ms。 */
void inc_defer_store(int chapter, int image, int width, int height, uint32_t cal_gen,
                     const uint8_t *bits, size_t bytes, int has_gray);

/* 空闲时调一次：把挂起的那一幅压好写盘。只保留一幅，新的顶掉旧的。 */
void inc_flush_pending(void);

/* 删除指定书籍的全部插图缓存。 */
void inc_clear_book(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* IMAGE_NAND_CACHE_H */
