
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
    epub_mem_free(pool);   /* 失败分支也要释放，否则每张坏图泄漏 32 KB */
    return false;
  }
  epub_mem_free(pool);
  m_data = nullptr;
  m_data_pos = 0;
  return true;
}

bool JPEGHelper::get_size_src(const ImageSource &src, int *width, int *height)
{
  ImageStream *s = src.open();
  if (!s) return false;
  void *pool = epub_mem_malloc(POOL_SIZE);
  if (!pool) { ImageStream::destroy(s); return false; }
  m_stream = s;
  JDEC dec;
  JRESULT res = jd_prepare(&dec, read_jpeg_stream, pool, POOL_SIZE, this);
  bool ok = false;
  if (res == JDR_OK)
  {
    *width = dec.width;
    *height = dec.height;
    ok = (dec.width > 0 && dec.height > 0);
  }
  else
  {
    ulog_e(TAG, "JPEG stream prepare failed - %d", res);
  }
  m_stream = nullptr;
  epub_mem_free(pool);
  ImageStream::destroy(s);
  return ok;
}

/* GPU 路径的解码回调：像素原样写进转置缓冲，不缩放、不延时 */
int draw_jpeg_raw(JDEC *jdec, void *bitmap, JRECT *rect)
{
  JPEGHelper *context = (JPEGHelper *)jdec->device;
  UiGpuCapture *cap = context->gpu_cap;
  uint8_t *rgb = (uint8_t *)bitmap;
  const int n = rect->right - rect->left + 1;
  for (int y = rect->top; y <= rect->bottom; y++)
  {
    for (int i = 0; i < n; i++)
    {
      uint8_t r = *rgb++;
      uint8_t g = *rgb++;
      uint8_t b = *rgb++;
      cap->draw_pixel(rect->left + i, y, (uint8_t)((r * 38 + g * 75 + b * 15) >> 7));
    }
  }
  return 1;
}

/* GPU 加速：解码成原始灰阶图，缩放和写屏交给加速器。
 * 返回 true 表示已经画好；false 表示没有画（调用方继续走原来的软件画法）。 */
bool JPEGHelper::render_gpu(const uint8_t *data, size_t data_size, Renderer *renderer,
                            int x_pos, int y_pos, int width, int height)
{
  JPEGHelper *self = this;
  uint8_t *fb = renderer->raw_framebuffer();
  if (!ui_gpu_available() || !fb || width <= 0 || height <= 0) return false;
  void *pool = epub_mem_malloc(POOL_SIZE);
  if (!pool) return false;
  bool done = false;
  JDEC dec;
  self->m_data = data;
  self->m_data_pos = 0;
  JRESULT res = jd_prepare(&dec, read_jpeg_data, pool, POOL_SIZE, self);
  if (res == JDR_OK)
  {
    /* 与软件路径相同的解码缩小倍率：解出来的图不小于目标、也不超过目标两倍 */
    float sx = std::min(1.0f, float(width) / float(dec.width));
    float sy = std::min(1.0f, float(height) / float(dec.height));
    int sf = 0;
    while (sx <= 1.0f && sy <= 1.0f && sf <= 3) { sf++; sx *= 2; sy *= 2; }
    sf--;
    const int src_w = (dec.width + (1 << sf) - 1) >> sf;
    const int src_h = (dec.height + (1 << sf) - 1) >> sf;
    /* 默认不放大（与软件画法一致）；照片全屏查看时允许放大 */
    int tw = ui_gpu_target(src_w, width);
    int th = ui_gpu_target(src_h, height);
    const size_t bytes = (size_t)src_w * (size_t)src_h;
    if (bytes && bytes <= 4u * 1024 * 1024 && ui_gpu_rect_ok(x_pos, y_pos, tw, th))
    {
      uint8_t *t = (uint8_t *)epub_mem_malloc(bytes);
      if (t)
      {
        const rt_tick_t t0 = rt_tick_get();
        UiGpuCapture cap(t, src_w, src_h);
        self->gpu_cap = &cap;
        jd_decomp(&dec, draw_jpeg_raw, sf);
        self->gpu_cap = nullptr;
        done = ui_gpu_scale_t(t, src_w, src_h, fb, x_pos, y_pos, tw, th) != 0;
        if (done) rt_kprintf("[gpu] jpeg decode %dx%d -> %dx%d %dms\n", src_w, src_h, tw, th,
                             (int)(rt_tick_get() - t0));
        epub_mem_free(t);
      }
    }
  }
  self->m_data = nullptr;
  self->m_data_pos = 0;
  epub_mem_free(pool);
  return done;
}

/* jd_prepare 已经成功之后的公共部分。内存路径和流式路径都走这里。 */
bool JPEGHelper::decomp_prepared(JDEC *dec, int x_pos, int y_pos, int width, int height)
{
  this->x_pos = x_pos;
  this->y_pos = y_pos;
  this->x_scale = std::min(1.0f, float(width) / float(dec->width));
  this->y_scale = std::min(1.0f, float(height) / float(dec->height));

  scale_factor = 0;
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
  const int src_w = (dec->width + (1 << scale_factor) - 1) >> scale_factor;
  const int src_h = (dec->height + (1 << scale_factor) - 1) >> scale_factor;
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

  ulog_i(TAG, "JPEG Decoded - size %d,%d, scale = %f, %f, %d", dec->width, dec->height, x_scale, y_scale, scale_factor);
  jd_decomp(dec, draw_jpeg_function, scale_factor);
  if (use_scaler)
  {
    scaler.finish();
    scaler.release();
    use_scaler = false;
  }
  if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
  return true;
}

bool JPEGHelper::render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height)
{
  if (render_gpu(data, data_size, renderer, x_pos, y_pos, width, height)) return true;
  this->renderer = renderer;
  void *pool = epub_mem_malloc(POOL_SIZE);
  if (!pool)
  {
    ulog_e(TAG, "Failed to allocate memory for pool");
    return false;
  }
  m_data = data;
  m_data_pos = 0;
  JDEC dec;
  JRESULT res = jd_prepare(&dec, read_jpeg_data, pool, POOL_SIZE, this);
  bool ok = false;
  if (res == JDR_OK) ok = decomp_prepared(&dec, x_pos, y_pos, width, height);
  else ulog_e(TAG, "JPEG Decode failed - %d", res);
  epub_mem_free(pool);
  m_data = nullptr;
  m_data_pos = 0;
  return ok;
}

bool JPEGHelper::render_src(const ImageSource &src, Renderer *renderer,
                            int x_pos, int y_pos, int width, int height)
{
  /* 流式路径不走 GPU：GPU 那条要先解出整幅原尺寸灰阶图，正是我们要省掉的那块内存。 */
  ImageStream *s = src.open();
  if (!s) return false;
  void *pool = epub_mem_malloc(POOL_SIZE);
  if (!pool) { ImageStream::destroy(s); return false; }
  this->renderer = renderer;
  m_stream = s;
  JDEC dec;
  JRESULT res = jd_prepare(&dec, read_jpeg_stream, pool, POOL_SIZE, this);
  bool ok = false;
  if (res == JDR_OK) ok = decomp_prepared(&dec, x_pos, y_pos, width, height);
  else ulog_e(TAG, "JPEG stream decode failed - %d", res);
  m_stream = nullptr;
  epub_mem_free(pool);
  ImageStream::destroy(s);
  return ok;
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

/* 流式输入。buff 为 NULL 表示跳过 ndata 字节，tjpgd 要求原样返回 ndata。 */
size_t read_jpeg_stream(JDEC *jdec, uint8_t *buff, size_t ndata)
{
  JPEGHelper *context = (JPEGHelper *)jdec->device;
  ImageStream *s = context ? context->m_stream : nullptr;
  if (!s) return 0;
  if (!buff)
  {
    if (s->seek(s->pos() + (int)ndata) < 0) return 0;
    return ndata;
  }
  int got = s->read(buff, (int)ndata);
  return got > 0 ? (size_t)got : 0;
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
  /* 每解码 64 行才让出一次处理器。原来每行都延时 1 毫秒：解码一张 1700 行的照片
   * 光延时就要 1.7 秒，是相册和照片打开慢的主要原因。（本机没有硬件看门狗，
   * 系统监控线程的优先级最高，不会被饿死。） */
  if ((rect->top >> 6) != (last_y >> 6))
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
