#ifndef CACHE_ROOT_H
#define CACHE_ROOT_H

/* 缓存根目录解析（2026-12-21）。NAND cache 卷就绪时返回 "/cache"，
 * 否则回退 "/sdcard"。书籍本身仍在 TF 卡，这里只决定缓存放哪。
 * 调用方在其后追加自己的子目录（.kiikoread / .cache / .obook_photo_cache）。 */

#ifdef __cplusplus
extern "C" {
#endif

const char *cache_root(void);

#ifdef __cplusplus
}
#endif

#endif /* CACHE_ROOT_H */
