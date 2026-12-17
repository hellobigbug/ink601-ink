
#ifndef UNIT_TEST
#include <rtthread.h>
#include <rtthread.h>
#include <rtdbg.h>
#else
#define rt_thread_delay(t)
#define LOG_E(args...)
#define LOG_I(args...)
#endif
#include "JPEGHelper.h"
#include "Renderer.h"
#include "epub_mem.h"

static const char *TAG = "JPG";

#define POOL_SIZE 32768

bool JPEGHelper::get_size(const uint8_t *data, size_t data_size, int *width, int *height)
{
  void *pool = epub_mem_malloc(POOL_SIZE);
  if (!pool)
  {
    ulog_e(TAG, "Failed to allocate memory for pool");
    return false;
  }
  m_data = data;
  m_data_pos = 0;
  // decode the jpeg and get its size
  JDEC dec;
  JRESULT res = jd_prepare(&dec, read_jpeg_data, pool, POOL_SIZE, this);
  if (res == JDR_OK)
  {
    ulog_i(TAG, "JPEG Decoded - size %d,%d", dec.width, dec.height);
    *width = dec.width;
    *height = dec.height;
  }
  else
  {
    ulog_e(TAG, "JPEG Decode failed - %d", res);
    return false;
  }
  epub_mem_free(pool);
  m_data = nullptr;
  m_data_pos = 0;
  return true;
}
bool JPEGHelper::render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height)
{
  this->renderer = renderer;
  this->y_pos = y_pos;
  this->x_pos = x_pos;
  void *pool = epub_mem_malloc(POOL_SIZE);
  if (!pool)
  {
    ulog_e(TAG, "Failed to allocate memory for pool");
    return false;
  }
  m_data = data;
  m_data_pos = 0;
  // decode the jpeg and get its size
  JDEC dec;
  JRESULT res = jd_prepare(&dec, read_jpeg_data, pool, POOL_SIZE, this);
  if (res == JDR_OK)
  {
    this->x_scale = std::min(1.0f, float(width) / float(dec.width));
    this->y_scale = std::min(1.0f, float(height) / float(dec.height));

    scale_factor = 0;
    // this doesn't seem to work very well...
    while (x_scale <= 1.0f && y_scale <= 1.0f && scale_factor <= 3)
    {
      scale_factor++;
      x_scale *= 2;
      y_scale *= 2;
    }
    scale_factor--;
    x_scale /= 2;
    y_scale /= 2;

    /* 解码后的尺寸（TJPGD 按 1/2^n 缩小、向上取整）与目标尺寸；输出交给面积平均缩放，
     * 不再按 int(x * scale) 直投（缩小时会丢行、留白线）。 */
    const int src_w = (dec.width + (1 << scale_factor) - 1) >> scale_factor;
    const int src_h = (dec.height + (1 << scale_factor) - 1) >> scale_factor;
    int dst_w = (int)(src_w * x_scale + 0.999f);
    int dst_h = (int)(src_h * y_scale + 0.999f);
    if (dst_w > width) dst_w = width;
    if (dst_h > height) dst_h = height;
    use_scaler = false;
    if (dst_w > 0 && dst_h > 0)
    {
      if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
      gray_row = (uint8_t *)epub_mem_malloc(src_w > 0 ? src_w : 1);
      if (gray_row)
      {
        band_bottom = -1;
        use_scaler = scaler.begin(renderer, x_pos, y_pos, dst_w, dst_h, x_scale, y_scale, 16);
      }
    }

    ulog_i(TAG, "JPEG Decoded - size %d,%d, scale = %f, %f, %d", dec.width, dec.height, x_scale, y_scale, scale_factor);
    jd_decomp(&dec, draw_jpeg_function, scale_factor);
    if (use_scaler)
    {
      scaler.finish();
      scaler.release();
      use_scaler = false;
    }
    if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
  }
  else
  {
    ulog_e(TAG, "JPEG Decode failed - %d", res);
  }
  epub_mem_free(pool);
  m_data = nullptr;
  m_data_pos = 0;
  return res == JDR_OK;
}

size_t read_jpeg_data(
    JDEC *jdec,    /* Pointer to the decompression object */
    uint8_t *buff, /* Pointer to buffer to store the read data */
    size_t ndata   /* Number of bytes to read/remove */
)
{
  JPEGHelper *context = (JPEGHelper *)jdec->device;
  if (context->m_data == nullptr)
  {
    ulog_e(TAG, "No image data");
    return 0;
  }
  if (buff)
  {
    memcpy(buff, context->m_data + context->m_data_pos, ndata);
  }
  context->m_data_pos += ndata;
  return ndata;
}

static int last_y = 0;

// this is not a very efficient way of doing this - could be improved considerably
int draw_jpeg_function(
    JDEC *jdec,   /* Pointer to the decompression object */
    void *bitmap, /* Bitmap to be output */
    JRECT *rect   /* Rectangular region to output */
)
{
  JPEGHelper *context = (JPEGHelper *)jdec->device;
  Renderer *renderer = (Renderer *)context->renderer;
  uint8_t *rgb = (uint8_t *)bitmap;
  // this is a bit of dirty hack to only delay every line to feed the watchdog
  if (rect->top != last_y)
  {
    last_y = rect->top;
    rt_thread_delay(1);
  }

  if (context->use_scaler)
  {
    /* 一个 MCU 行带的所有块到齐后，才能输出这一带覆盖的目标行。 */
    if (rect->top > context->band_bottom)
    {
      if (context->band_bottom >= 0) context->scaler.row_done(context->band_bottom);
      context->band_bottom = rect->bottom;
    }
    else if (rect->bottom > context->band_bottom)
    {
      context->band_bottom = rect->bottom;
    }
    const int n = rect->right - rect->left + 1;
    uint8_t *gray = context->gray_row;
    for (int y = rect->top; y <= rect->bottom; y++)
    {
      for (int i = 0; i < n; i++)
      {
        uint8_t r = *rgb++;
        uint8_t g = *rgb++;
        uint8_t b = *rgb++;
        gray[i] = (uint8_t)((r * 38 + g * 75 + b * 15) >> 7);
      }
      context->scaler.add(y, rect->left, gray, n);
    }
    return 1;
  }

  for (int y = rect->top; y <= rect->bottom; y++)
  {
    for (int x = rect->left; x <= rect->right; x++)
    {
      uint8_t r = *rgb++;
      uint8_t g = *rgb++;
      uint8_t b = *rgb++;
      uint32_t gray = (r * 38 + g * 75 + b * 15) >> 7;
      renderer->draw_pixel(context->x_pos + x * context->x_scale, context->y_pos + y * context->y_scale, gray);
    }
  }
  return 1;
}
