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
#include <stdlib.h>
#include <finsh.h>

static const char *TAG = "PNG";

/* 跳行点采样的开关（msh: imgskip 0/1）。
 *
 * 默认关。点采样在两倍以上的缩小时会引入混叠，照片上表现为细碎噪点；
 * 面积平均虽然慢，但出来的图是干净的。真机观感要 A/B 确认后才能默认打开。
 * 关掉之后 PNG 的像素结果和改动前逐位一致。 */
static int s_png_row_skip = 0;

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
    /* openRAM 之后必须 close：原来这行写在 return 后面，属于不可达代码，
     * 等于每次读尺寸都漏一次收尾（与 JPEGHelper::get_size 的失败分支同一个问题）。 */
    png.close();
    return true;
  }
  else
  {
    ulog_e(TAG, "failed to open png %d", rc);
    return false;
  }
}

bool PNGHelper::get_size_src(const ImageSource &src, int *width, int *height)
{
  ImageStream *s = src.open();
  if (!s) return false;
  const int rc = png.open((const char *)(void *)s, image_stream_png_open, image_stream_png_close,
                          image_stream_png_read, image_stream_png_seek, nullptr);
  bool ok = false;
  if (rc == PNG_SUCCESS)
  {
    *width = png.getWidth();
    *height = png.getHeight();
    ok = (*width > 0 && *height > 0);
    png.close();
  }
  else
  {
    ulog_e(TAG, "failed to open png stream %d", rc);
  }
  ImageStream::destroy(s);
  return ok;
}

void png_draw_raw(PNGDRAW *draw)
{
  PNGHelper *h = (PNGHelper *)draw->pUser;
  h->png.getLineAsRGB565(draw, h->gpu_line, 0, 0x00FFFFFF);
  const int w = (int)h->png.getWidth();
  for (int x = 0; x < w; x++)
  {
    uint8_t r, g, b;
    convert_rgb_565_to_rgb(h->gpu_line[x], &r, &g, &b);
    h->gpu_cap->draw_pixel(x, draw->y, (uint8_t)((r * 38 + g * 75 + b * 15) >> 7));
  }
}

/* GPU 加速：解码成原始灰阶图，缩放和写屏交给加速器（见 JPEGHelper.cpp 的同名函数） */
bool PNGHelper::render_gpu(const uint8_t *data, size_t data_size, Renderer *renderer,
                           int x_pos, int y_pos, int width, int height)
{
  PNGHelper *self = this;
  uint8_t *fb = renderer->raw_framebuffer();
  if (!ui_gpu_available() || !fb || width <= 0 || height <= 0) return false;
  int iw = 0, ih = 0;
  if (!self->get_size(data, data_size, &iw, &ih) || iw <= 0 || ih <= 0) return false;
  int tw = ui_gpu_target(iw, width);
  int th = ui_gpu_target(ih, height);
  const size_t bytes = (size_t)iw * (size_t)ih;
  if (bytes > 4u * 1024 * 1024 || !ui_gpu_rect_ok(x_pos, y_pos, tw, th)) return false;
  uint8_t *t = (uint8_t *)epub_mem_malloc(bytes);
  uint16_t *line = (uint16_t *)epub_mem_malloc((size_t)iw * 2);
  if (!t || !line) { if (t) epub_mem_free(t); if (line) epub_mem_free(line); return false; }
  const rt_tick_t t0 = rt_tick_get();
  UiGpuCapture cap(t, iw, ih);
  self->gpu_cap = &cap;
  self->gpu_line = line;
  const int rc = self->png.openRAM(const_cast<uint8_t *>(data), data_size, png_draw_raw);
  bool done = false;
  if (rc == PNG_SUCCESS)
  {
    self->png.decode(self, 0);
    done = ui_gpu_scale_t(t, iw, ih, fb, x_pos, y_pos, tw, th) != 0;
    if (done) rt_kprintf("[gpu] png decode %dx%d -> %dx%d %dms\n", iw, ih, tw, th,
                         (int)(rt_tick_get() - t0));
  }
  if (rc == PNG_SUCCESS) self->png.close();
  self->gpu_cap = nullptr;
  self->gpu_line = nullptr;
  epub_mem_free(t);
  epub_mem_free(line);
  return done;
}

/* png 已经 open 好之后的公共部分。openRAM 与流式两条路都走这里。 */
bool PNGHelper::render_opened(Renderer *renderer, int x_pos, int y_pos, int width, int height)
{
  this->renderer = renderer;
  this->y_pos = y_pos;
  this->x_pos = x_pos;
  this->x_scale = std::min(1.0f, float(width) / float(png.getWidth()));
  this->y_scale = std::min(1.0f, float(height) / float(png.getHeight()));
  src_w = (int)png.getWidth();
  src_h = (int)png.getHeight();
  dst_w = (int)(src_w * x_scale + 0.999f);
  dst_h = (int)(src_h * y_scale + 0.999f);
  if (dst_w > width) dst_w = width;
  if (dst_h > height) dst_h = height;

  /* 源图比目标大两倍以上时改成跳行点采样（默认关，见 s_png_row_skip）。
   * PNG 没有 JPEG 那种解码缩放，原来只能把整幅解码出来再面积平均，
   * 一张 1200×1600 的图要处理 192 万像素，而屏幕只要 78 万。
   * 跳行之后只转换真正用得上的像素，inflate 省不掉，
   * 但 RGB565 转换和面积平均这两块能省掉大半。 */
  m_step = (s_png_row_skip && dst_h > 0 && src_h > 0) ? (src_h / dst_h) : 1;
  if (m_step < 2) m_step = 1;

  this->last_y = -1;
  this->tmp_rgb565_buffer = (uint16_t *)epub_mem_malloc(src_w * 2);
  if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
  /* 跳行路径不需要灰阶行缓冲 */
  if (m_step == 1) gray_row = (uint8_t *)epub_mem_malloc(src_w > 0 ? src_w : 1);
  /* 隔行（Adam7）PNG 的行不是顺序到达的，面积平均不适用，走旧的逐行最近邻。 */
  use_scaler = m_step == 1 && tmp_rgb565_buffer && gray_row && !png.isInterlaced() &&
               dst_w > 0 && dst_h > 0 &&
               scaler.begin(renderer, x_pos, y_pos, dst_w, dst_h, x_scale, y_scale, 2);

  png.decode(this, PNG_FAST_PALETTE);
  if (use_scaler)
  {
    scaler.finish();
    scaler.release();
    use_scaler = false;
  }
  png.close();
  if (tmp_rgb565_buffer) { epub_mem_free(tmp_rgb565_buffer); tmp_rgb565_buffer = nullptr; }
  if (gray_row) { epub_mem_free(gray_row); gray_row = nullptr; }
  return true;
}

bool PNGHelper::render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height)
{
  if (render_gpu(data, data_size, renderer, x_pos, y_pos, width, height)) return true;
  int rc = png.openRAM(const_cast<uint8_t *>(data), data_size, png_draw_callback);
  if (rc != PNG_SUCCESS)
  {
    ulog_e(TAG, "failed to parse png %d", rc);
    return false;
  }
  return render_opened(renderer, x_pos, y_pos, width, height);
}

bool PNGHelper::render_src(const ImageSource &src, Renderer *renderer,
                           int x_pos, int y_pos, int width, int height)
{
  /* 流式路径不走 GPU：GPU 那条要先解出整幅原尺寸灰阶图，正是我们要省掉的那块内存。 */
  ImageStream *s = src.open();
  if (!s) return false;
  const int rc = png.open((const char *)(void *)s, image_stream_png_open, image_stream_png_close,
                          image_stream_png_read, image_stream_png_seek, png_draw_callback);
  bool ok = false;
  if (rc == PNG_SUCCESS) ok = render_opened(renderer, x_pos, y_pos, width, height);
  else ulog_e(TAG, "failed to parse png stream %d", rc);
  ImageStream::destroy(s);
  return ok;
}

void PNGHelper::draw_callback(PNGDRAW *draw)
{
  if ((draw->y & 63) == 0) rt_thread_delay(1);   /* 每 64 行让出一次 */
  if (m_step > 1)
  {
    /* 跳行点采样：只留下要用的行，每行只转换目标宽那么多像素。 */
    if ((draw->y % m_step) != 0) return;
    const int dy = draw->y / m_step;
    if (dy >= dst_h || dy == last_y) return;
    png.getLineAsRGB565(draw, tmp_rgb565_buffer, 0, 0x00FFFFFF);
    for (int dx = 0; dx < dst_w; dx++)
    {
      const int sx = (int)((int64_t)dx * (int64_t)src_w / (int64_t)dst_w);
      uint8_t r, g, b;
      convert_rgb_565_to_rgb(tmp_rgb565_buffer[sx], &r, &g, &b);
      renderer->draw_pixel(x_pos + dx, y_pos + dy, (uint8_t)((r * 38 + g * 75 + b * 15) >> 7));
    }
    last_y = dy;
    return;
  }
  if (use_scaler)
  {
    // 源行按覆盖面积累加进目标行
    png.getLineAsRGB565(draw, tmp_rgb565_buffer, 0, 0x00FFFFFF);
    const int w = (int)png.getWidth();
    for (int x = 0; x < w; x++)
    {
      uint8_t r, g, b;
      convert_rgb_565_to_rgb(tmp_rgb565_buffer[x], &r, &g, &b);
      gray_row[x] = (uint8_t)((r * 38 + g * 75 + b * 15) >> 7);
    }
    scaler.add(draw->y, 0, gray_row, w);
    scaler.row_done(draw->y);
    return;
  }
  // work out where we should be drawing this line
  int y = y_pos + draw->y * y_scale;
  // only bother to draw if we haven't already drawn to this destination line
  if (y != last_y)
  {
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

static int imgskip_cmd(int argc, char **argv)
{
  if (argc < 2)
  {
    rt_kprintf("imgskip=%d (0=面积平均，默认；1=跳行点采样，省 CPU 但有混叠)\n", s_png_row_skip);
    return 0;
  }
  s_png_row_skip = atoi(argv[1]) ? 1 : 0;
  rt_kprintf("imgskip=%d\n", s_png_row_skip);
  return 0;
}
MSH_CMD_EXPORT(imgskip_cmd, imgskip 0|1 - PNG 解码缩小时的跳行点采样开关);
