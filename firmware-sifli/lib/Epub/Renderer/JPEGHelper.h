#pragma once

#include <tjpgd.h>
#include <string>
#include "ImageHelper.h"
#include "AreaScale.h"
#include "ui_gpu.h"

size_t read_jpeg_data(
    JDEC *jdec,    /* Pointer to the decompression object */
    uint8_t *buff, /* Pointer to buffer to store the read data */
    size_t ndata   /* Number of bytes to read/remove */
);

size_t read_jpeg_stream(
    JDEC *jdec,
    uint8_t *buff,
    size_t ndata);

int draw_jpeg_function(
    JDEC *jdec,   /* Pointer to the decompression object */
    void *bitmap, /* Bitmap to be output */
    JRECT *rect   /* Rectangular region to output */
);

class JPEGHelper : public ImageHelper
{
private:
  float x_scale;
  float y_scale;
  int scale_factor;
  // temporary vars used for the JPEG callbacks
  const uint8_t *m_data;
  size_t m_data_pos;
  ImageStream *m_stream = nullptr;   /* 流式路径的输入源；内存路径为 nullptr */

  Renderer *renderer;
  int x_pos;
  int y_pos;
  // 面积平均缩放（见 AreaScale.h）；内存不足时 use_scaler=false，回退逐像素直出
  AreaScale scaler;
  uint8_t *gray_row = nullptr;
  int band_bottom = -1;
  bool use_scaler = false;
  UiGpuCapture *gpu_cap = nullptr;   /* 非空时解码结果直接交给 GPU 加速器 */

  /* jd_prepare 已经成功之后的公共部分：算缩放倍率、解码、收尾。 */
  bool decomp_prepared(JDEC *dec, int x_pos, int y_pos, int width, int height);

  friend size_t read_jpeg_data(
      JDEC *jdec,    /* Pointer to the decompression object */
      uint8_t *buff, /* Pointer to buffer to store the read data */
      size_t ndata   /* Number of bytes to read/remove */
  );

  friend size_t read_jpeg_stream(
      JDEC *jdec,
      uint8_t *buff,
      size_t ndata);

  friend int draw_jpeg_function(
      JDEC *jdec,   /* Pointer to the decompression object */
      void *bitmap, /* Bitmap to be output */
      JRECT *rect   /* Rectangular region to output */
  );

public:
  bool get_size(const uint8_t *data, size_t data_size, int *width, int *height);
  bool get_size_src(const ImageSource &src, int *width, int *height) override;
  bool render_src(const ImageSource &src, Renderer *renderer,
                  int x_pos, int y_pos, int width, int height) override;
  /* GPU 加速画法（见 JPEGHelper.cpp）；返回 false 表示没有画，调用方改走软件画法 */
  bool render_gpu(const uint8_t *data, size_t data_size, Renderer *renderer,
                  int x_pos, int y_pos, int width, int height);
private:
  friend int draw_jpeg_raw(JDEC *jdec, void *bitmap, JRECT *rect);
  bool render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height);
};
