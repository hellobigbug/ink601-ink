#pragma once

#include <string>
#include <PNGdec.h>
#include "ImageHelper.h"
#include "AreaScale.h"
#include "ui_gpu.h"

class Renderer;

void png_draw_callback(PNGDRAW *draw);

class PNGHelper : public ImageHelper
{
private:
  // temporary vars used for the PNG callbacks
  Renderer *renderer;
  int x_pos;
  int y_pos;
  int last_y;
  float x_scale;
  float y_scale;
  uint16_t *tmp_rgb565_buffer;
  // 面积平均缩放（见 AreaScale.h）；隔行 PNG 或内存不足时 use_scaler=false，回退旧路径
  AreaScale scaler;
  uint8_t *gray_row = nullptr;
  bool use_scaler = false;
  UiGpuCapture *gpu_cap = nullptr;   /* 非空时解码结果直接交给 GPU 加速器 */
  uint16_t *gpu_line = nullptr;
  /* 跳行/跳列点采样：源图至少比目标大 m_step 倍时启用，只转换真正要用的像素 */
  int src_w = 0, src_h = 0, dst_w = 0, dst_h = 0;
  int m_step = 1;

  PNG png;

  friend void png_draw_callback(PNGDRAW *draw);

  /* png 已经 open 成功之后的公共部分：算缩放、分配行缓冲、解码、收尾。 */
  bool render_opened(Renderer *renderer, int x_pos, int y_pos, int width, int height);

public:
  bool get_size(const uint8_t *data, size_t data_size, int *width, int *height);
  bool render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height);
  bool get_size_src(const ImageSource &src, int *width, int *height) override;
  bool render_src(const ImageSource &src, Renderer *renderer,
                  int x_pos, int y_pos, int width, int height) override;
  /* GPU 加速画法（见 PNGHelper.cpp）；返回 false 表示没有画，调用方改走软件画法 */
  bool render_gpu(const uint8_t *data, size_t data_size, Renderer *renderer,
                  int x_pos, int y_pos, int width, int height);
  void draw_callback(PNGDRAW *draw);
private:
  friend void png_draw_raw(PNGDRAW *draw);
};
