#ifndef UNIT_TEST
#include <rtdbg.h>
#include <rtthread.h>
#include <rtthread.h>
#else
#define rt_thread_delay(t)
#define LOG_E(args...)
#define LOG_I(args...)
#endif
#include <PNGdec.h>
#include "PNGHelper.h"
#include "Renderer.h"
#include "epub_mem.h"

static const char *TAG = "PNG";

void convert_rgb_565_to_rgb(uint16_t rgb565, uint8_t *r, uint8_t *g, uint8_t *b)
{
  *r = ((rgb565 >> 11) & 0x1F) << 3;
  *g = ((rgb565 >> 5) & 0x3F) << 2;
  *b = (rgb565 & 0x1F) << 3;
}

bool PNGHelper::get_size(const uint8_t *data, size_t data_size, int *width, int *height)
{
  int rc = png.openRAM(const_cast<uint8_t *>(data), data_size, NULL);
  if (rc == PNG_SUCCESS)
  {
    ulog_i(TAG, "image specs: (%d x %d), %d bpp, pixel type: %d", png.getWidth(), png.getHeight(), png.getBpp(), png.getPixelType());
    *width = png.getWidth();
    *height = png.getHeight();
    return true;
    png.close();
  }
  else
  {
    ulog_e(TAG, "failed to open png %d", rc);
    return false;
  }
}
bool PNGHelper::render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height)
{
  this->renderer = renderer;
  this->y_pos = y_pos;
  this->x_pos = x_pos;
  int rc = png.openRAM(const_cast<uint8_t *>(data), data_size, png_draw_callback);
  if (rc == PNG_SUCCESS)
  {
    this->x_scale = std::min(1.0f, float(width) / float(png.getWidth()));
    this->y_scale = std::min(1.0f, float(height) / float(png.getHeight()));
    const int src_w = (int)png.getWidth();
    const int src_h = (int)png.getHeight();
    int dst_w = (int)(src_w * x_scale + 0.999f);
    int dst_h = (int)(src_h * y_scale + 0.999f);
    if (dst_w > width) dst_w = width;
    if (dst_h > height) dst_h = height;
    this->last_y = -1;
    this->tmp_rgb565_buffer = (uint16_t *)epub_mem_malloc(src_w * 2);
    if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
    gray_row = (uint8_t *)epub_mem_malloc(src_w > 0 ? src_w : 1);
    /* 隔行（Adam7）PNG 的行不是顺序到达的，面积平均不适用，走旧的逐行最近邻。 */
    use_scaler = tmp_rgb565_buffer && gray_row && !png.isInterlaced() && dst_w > 0 && dst_h > 0 &&
                 scaler.begin(renderer, x_pos, y_pos, dst_w, dst_h, x_scale, y_scale, 2);

    png.decode(this, PNG_FAST_PALETTE);
    if (use_scaler)
    {
      scaler.finish();
      scaler.release();
      use_scaler = false;
    }
    png.close();
    epub_mem_free(this->tmp_rgb565_buffer);
    this->tmp_rgb565_buffer = nullptr;
    if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
    return true;
  }
  else
  {
    ulog_e(TAG, "failed to parse png %d", rc);
    return false;
  }
}
void PNGHelper::draw_callback(PNGDRAW *draw)
{
  if (use_scaler)
  {
    // 源行按覆盖面积累加进目标行；每输出至少一行目标行就喂一次看门狗
    png.getLineAsRGB565(draw, tmp_rgb565_buffer, 0, 0x00FFFFFF);
    const int w = (int)png.getWidth();
    for (int x = 0; x < w; x++)
    {
      uint8_t r, g, b;
      convert_rgb_565_to_rgb(tmp_rgb565_buffer[x], &r, &g, &b);
      gray_row[x] = (uint8_t)((r * 38 + g * 75 + b * 15) >> 7);
    }
    scaler.add(draw->y, 0, gray_row, w);
    const int before = scaler.next_row();
    scaler.row_done(draw->y);
    if (scaler.next_row() != before) rt_thread_delay(1);
    return;
  }
  // work out where we should be drawing this line
  int y = y_pos + draw->y * y_scale;
  // only bother to draw if we haven't already drawn to this destination line
  if (y != last_y)
  {
    // feed the watchdog
    rt_thread_delay(1);
    // get the rgb 565 pixel values                 BKG is in form of 00BBGGRR
    png.getLineAsRGB565(draw, tmp_rgb565_buffer, 0, 0x00FFFFFF);
    for (int x = 0; x < png.getWidth() * x_scale; x++)
    {
      uint8_t r, g, b;
      convert_rgb_565_to_rgb(tmp_rgb565_buffer[int(x / x_scale)], &r, &g, &b);
      uint32_t gray = (r * 38 + g * 75 + b * 15) >> 7;
      renderer->draw_pixel(x_pos + x, y, gray);
    }
    last_y = y;
  }
};

void png_draw_callback(PNGDRAW *draw)
{
  PNGHelper *helper = (PNGHelper *)draw->pUser;
  helper->draw_callback(draw);
}
