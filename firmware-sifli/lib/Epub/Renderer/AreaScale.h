#pragma once

#include <stdint.h>
#include "Renderer.h"
#include "epub_mem.h"

/* 面积平均缩放（只缩小，0 < scale <= 1）。
 *
 * 解码器是“推”数据的（TJPGD 逐块、PNGdec 逐行），没法按目标像素反查源像素；
 * 直接把源像素投到 int(x * scale) 上，缩小时会丢行、重复采样，灰阶也不是真实平均。
 * 这里把每个源像素按它覆盖的目标面积（权重 ×16 定点）累加进目标像素，
 * 目标行凑齐后按顺序输出：scale == 1 时等价于逐像素直出。
 *
 * 权重和与加权和用 uint16 / uint32：scale 下限 0.1 时一个目标像素最多盖住约
 * 10×10 个源像素，权重和 <= 100×256，灰阶和 <= 100×256×255。 */
class AreaScale
{
public:
  AreaScale()
      : m_sum(nullptr), m_wsum(nullptr), m_r(nullptr), m_ring(0), m_dw(0), m_dh(0),
        m_next(0), m_x(0), m_y(0), m_sx(1.0f), m_sy(1.0f) {}
  ~AreaScale() { release(); }

  void release()
  {
    if (m_sum) { epub_mem_free(m_sum); m_sum = nullptr; }
    if (m_wsum) { epub_mem_free(m_wsum); m_wsum = nullptr; }
    m_ring = 0;
    m_next = 0;
  }

  /* band_rows：解码器一次回调覆盖的源行数上限，决定同时未输出的目标行数。 */
  bool begin(Renderer *renderer, int x_pos, int y_pos, int dst_w, int dst_h,
             float x_scale, float y_scale, int band_rows)
  {
    release();
    if (!renderer || dst_w <= 0 || dst_h <= 0 || !(x_scale > 0.0f) || !(y_scale > 0.0f))
      return false;
    if (x_scale > 1.0f) x_scale = 1.0f;
    if (y_scale > 1.0f) y_scale = 1.0f;
    if (x_scale < 0.1f) x_scale = 0.1f;
    if (y_scale < 0.1f) y_scale = 0.1f;
    if (band_rows < 1) band_rows = 1;
    int rows = (int)(band_rows / y_scale) + 4;
    if (rows > dst_h) rows = dst_h;
    if (rows > 200) rows = 200;
    if (rows < 4) rows = 4;
    m_sum = (uint32_t *)epub_mem_calloc((size_t)rows * (size_t)dst_w, sizeof(uint32_t));
    m_wsum = (uint16_t *)epub_mem_calloc((size_t)rows * (size_t)dst_w, sizeof(uint16_t));
    if (!m_sum || !m_wsum)
    {
      release();
      return false;
    }
    m_r = renderer;
    m_x = x_pos;
    m_y = y_pos;
    m_dw = dst_w;
    m_dh = dst_h;
    m_ring = rows;
    m_next = 0;
    m_sx = x_scale;
    m_sy = y_scale;
    return true;
  }

  bool active() const { return m_sum != nullptr; }
  int next_row() const { return m_next; }

  /* 源图第 src_y 行、从 src_x 起的 n 个灰阶像素（0..255）。同一源行可以分多次调用。 */
  void add(int src_y, int src_x, const uint8_t *gray, int n)
  {
    if (!m_sum || !gray || n <= 0) return;
    const float fy0 = src_y * m_sy;
    const float fy1 = fy0 + m_sy;
    const int e0 = (int)fy0;
    if (e0 >= m_dh) return;
    int er[2], wv[2], rows = 1;
    er[0] = e0;
    wv[0] = weight16((fy1 <= e0 + 1) ? (fy1 - fy0) : (1.0f - (fy0 - e0)));
    if (fy1 > e0 + 1 && e0 + 1 < m_dh)
    {
      er[1] = e0 + 1;
      wv[1] = weight16(fy1 - (e0 + 1));
      rows = 2;
    }
    /* 环形缓冲快满：把早已定稿的行提前输出，避免回绕覆盖 */
    if (er[0] - m_next >= m_ring) flush(er[0] - m_ring + 1);
    for (int i = 0; i < n; i++)
    {
      const float fx0 = (src_x + i) * m_sx;
      const float fx1 = fx0 + m_sx;
      const int d0 = (int)fx0;
      if (d0 >= m_dw) break;
      int dc[2], wh[2], cols = 1;
      dc[0] = d0;
      wh[0] = weight16((fx1 <= d0 + 1) ? (fx1 - fx0) : (1.0f - (fx0 - d0)));
      if (fx1 > d0 + 1 && d0 + 1 < m_dw)
      {
        dc[1] = d0 + 1;
        wh[1] = weight16(fx1 - (d0 + 1));
        cols = 2;
      }
      const uint32_t g = gray[i];
      for (int a = 0; a < rows; a++)
      {
        for (int b = 0; b < cols; b++)
        {
          const int w = (wv[a] * wh[b] + 15) >> 4;   /* 向上取整：只要有覆盖就算数 */
          if (w <= 0) continue;
          const size_t slot = (size_t)(er[a] % m_ring) * (size_t)m_dw + (size_t)dc[b];
          m_sum[slot] += (uint32_t)w * g;
          m_wsum[slot] += (uint16_t)w;
        }
      }
    }
  }

  /* 源图第 src_y 行已经处理完：row < (src_y + 1) * scale 的目标行不会再有贡献，可以输出。 */
  void row_done(int src_y) { flush((int)((src_y + 1) * m_sy)); }

  /* 全部源行处理完：输出剩余目标行。 */
  void finish() { flush(m_dh); }

private:
  static int weight16(float overlap)
  {
    int w = (int)(overlap * 16.0f + 0.5f);
    if (w < 1 && overlap > 0.0f) w = 1;
    return w;
  }

  void flush(int up_to)
  {
    if (!m_sum) return;
    if (up_to > m_dh) up_to = m_dh;
    for (int row = m_next; row < up_to; row++)
    {
      const size_t base = (size_t)(row % m_ring) * (size_t)m_dw;
      for (int d = 0; d < m_dw; d++)
      {
        const uint16_t w = m_wsum[base + d];
        if (!w) continue;
        const uint32_t g = (m_sum[base + d] + (w >> 1)) / w;
        m_r->draw_pixel(m_x + d, m_y + row, (uint8_t)(g > 255 ? 255 : g));
        m_sum[base + d] = 0;
        m_wsum[base + d] = 0;
      }
    }
    m_next = up_to;
  }

  uint32_t *m_sum;
  uint16_t *m_wsum;
  Renderer *m_r;
  int m_ring;
  int m_dw;
  int m_dh;
  int m_next;
  int m_x;
  int m_y;
  float m_sx;
  float m_sy;
};
