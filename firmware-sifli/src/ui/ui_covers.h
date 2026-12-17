#pragma once

#include <stdint.h>

class Renderer;

// 书架封面缓存：从 EPUB 提取 4bpp 灰阶缩略图（PSRAM + 磁盘），保持亮度绘制。
// 含灰阶时通知 Renderer 请求 GL16；调用方必须正常 flush，不能强制黑白快刷。
// BC-601 在显式 GL16 请求时保留小面积灰阶；更新速度与残影仍需真机验证。
// 返回 false = 无封面/提取失败，调用方画首字占位块。
bool ui_cover_blit(Renderer *r, int book_index, int x, int y, int w, int h);

// 等比自适应：把封面放进 box 内居中，保持原始宽高比（避免横纵独立缩放失真）。
// 通过 out_* 返回实际绘制矩形；返回 false = 无封面/提取失败。
bool ui_cover_blit_fit(Renderer *r, int book_index, int x, int y,
                       int box_w, int box_h,
                       int *out_x, int *out_y, int *out_w, int *out_h);

// 非阻塞版本：仅在缩略图已缓存时绘制，否则返回 false（调用方画占位）。
bool ui_cover_blit_fit_cached(Renderer *r, int book_index, int x, int y,
                              int box_w, int box_h,
                              int *out_x, int *out_y, int *out_w, int *out_h);
// 请求后台提取封面（同一时间只处理一个，完成后触发重绘）
void ui_cover_prefetch(int book_index);

// P1-4：清空全部封面槽并释放缩略图。USB 退出/书架重载（索引→书映射
// 可能变化）时调用，避免旧封面贴到新书上。
void ui_covers_invalidate(void);