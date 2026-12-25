#ifndef PAGE_NAND_CACHE_H
#define PAGE_NAND_CACHE_H

#include <stddef.h>
#include <stdint.h>

/* 渲染页 NAND 缓存（2026-12-21）。把已渲染的 4bpp 整页 LZ4 压缩落盘到
 * /cache/pg，键为（书籍哈希 + 全量排版设置哈希 + 黑白模式 + 页号）。
 * 设置哈希覆盖所有排版项，宁可多失效也不复用错误版面。翻页/冷启动命中
 * 时直接解压进帧缓冲，跳过重新排版。由 KIIKO_PAGE_CACHE_NAND 开关控制。 */

#ifdef __cplusplus
extern "C" {
#endif

/* 开书时设定书籍键（按路径+大小+修改时间哈希）。 */
void pnc_set_book(const char *path);

/* 换章时设定章节号。页号在每章里都从 0 开始，不带章节号会把不同章节的同一页
 * 落到同一个文件上，回翻时可能读到别的章节的页。 */
void pnc_set_chapter(int chapter);

/* 命中并解压整页到 fb 返回 1，否则 0。fb_size 必须等于整页字节数。 */
int pnc_load(size_t index, int bw, uint8_t *fb, size_t fb_size);

/* 存储已渲染整页（best-effort，空间不足/压缩失败静默跳过）。 */
void pnc_store(size_t index, int bw, const uint8_t *fb, size_t fb_size);

/* 删除指定书籍的全部整页缓存。 */
void pnc_clear_book(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* PAGE_NAND_CACHE_H */
