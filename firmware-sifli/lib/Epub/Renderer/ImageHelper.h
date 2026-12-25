#pragma once

#include <string>
#include "ImageStream.h"

class Renderer;

class ImageHelper
{
public:
  virtual ~ImageHelper(){};
  virtual bool get_size(const uint8_t *data, size_t data_size, int *width, int *height) = 0;
  virtual bool render(const uint8_t *data, size_t data_size, Renderer *renderer, int x_pos, int y_pos, int width, int height) = 0;

  /* 流式版本：压缩数据不整份进内存，直接从流里拉。
   * 内存吃紧时（相册大图、书里的大插图）走这条路；默认不支持，由子类覆盖。 */
  virtual bool get_size_src(const ImageSource &src, int *width, int *height)
  {
    (void)src; (void)width; (void)height;
    return false;
  }
  virtual bool render_src(const ImageSource &src, Renderer *renderer,
                          int x_pos, int y_pos, int width, int height)
  {
    (void)src; (void)renderer; (void)x_pos; (void)y_pos; (void)width; (void)height;
    return false;
  }
};

/* 读流的头几个字节挑解码器；返回的对象由调用方 delete。
 * 单独放在 ImageHelperFactory.cpp 里：PNGdec 的 zlib 头会把 local 定义成宏，
 * 调用方（比如包含 book_source.h 的 reader_session.cpp）不能直接包含 PNGHelper.h。 */
ImageHelper *image_helper_for_src(const ImageSource &src);
