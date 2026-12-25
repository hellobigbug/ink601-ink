#pragma once

#include <stdint.h>

class Renderer;

// 书架封面缓存：从 EPUB 提取 4bpp 灰阶缩略图（PSRAM + 磁盘），保持亮度绘制。
// 含灰阶时通知 Renderer 请求 GL16；调用方必须正常 flush，不能强制黑白快刷。
// BC-601 在显式 GL16 请求时保留小面积灰阶；更新速度与残影仍需真机验证。
// 返回 false = 无封面/提取失败，调用方画首字占位块。
// 非阻塞版本：仅在缩略图已缓存时绘制，否则返回 false（调用方画占位）。
bool ui_cover_blit_fit_cached(Renderer *r, int book_index, int x, int y,
                              int box_w, int box_h,
                              int *out_x, int *out_y, int *out_w, int *out_h);
// 非阻塞、固定矩形：居中裁剪源图填满 x,y,w,h（不拉伸），用于统一书架封面尺寸。
bool ui_cover_blit_cover_cached(Renderer *r, int book_index, int x, int y, int w, int h);
// 息屏书封：居中裁切铺满目标区域，并轻提暗部保留深色层次。
bool ui_cover_blit_lock_cached(Renderer *r, int book_index, int x, int y, int w, int h);
// 请求后台提取封面（同一时间只处理一个，完成后触发重绘）
void ui_cover_prefetch(int book_index);
// High-resolution source for prominent home and lock-screen covers.
void ui_cover_prefetch_lock(int book_index);
bool ui_cover_lock_ready(int book_index);
/* Load an existing high-resolution cover cache without decoding the EPUB. This lets
 * the first lock/home frame use the final artwork and avoids a second refresh later. */
bool ui_cover_load_lock_cache(int book_index);
/* 删除这本书的封面磁盘缓存并清空内存槽，下次绘制时重新生成。 */
void ui_cover_clear_cache(int book_index);

// P1-4：清空全部封面槽并释放缩略图。USB 退出/书架重载（索引→书映射
// 可能变化）时调用，避免旧封面贴到新书上。
void ui_covers_invalidate(void);

/* USB 卸载前暂停后台封面提取：请求已生效且线程停在任务边界时返回 1。
 * 线程尚未创建时也返回 1。配合全局 ui_storage_pause_req 使用。 */
int ui_covers_worker_parked(void);

// 无封面时生成一张随机风格的占位封面（按 seed 固定选一种版式，内嵌书名）。
// 书名太长时自动折行/截断；调用方负责 flush。
void ui_cover_draw_generated(Renderer *r, int x, int y, int w, int h,
                             const char *title, const char *seed);
// 封面黑灰描边（向外扩 2px）：白底封面也能看清边界。
void ui_cover_border(Renderer *r, int x, int y, int w, int h);
/* 5px 小圆角：用背景色裁掉尖角并重画浅灰 1px 圆角边 */
void ui_cover_round_corners(Renderer *r, int x, int y, int w, int h, int radius, uint8_t bg,
                            int corners = 0);
