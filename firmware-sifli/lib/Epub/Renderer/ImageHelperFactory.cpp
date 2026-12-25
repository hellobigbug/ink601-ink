#include "ImageHelper.h"

#include "JPEGHelper.h"
#include "PNGHelper.h"

/* 见 ImageHelper.h 里的说明：工厂必须单独一个编译单元，
 * 免得 PNGdec 的 zlib 头把 local 宏漏进调用方。 */
ImageHelper *image_helper_for_src(const ImageSource &src)
{
  ImageStream *s = src.open();
  if (!s) return nullptr;
  uint8_t head[8] = {0};
  const int n = s->read(head, sizeof(head));
  ImageStream::destroy(s);
  if (n >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF) return new JPEGHelper();
  if (n >= 4 && head[0] == 0x89 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G')
    return new PNGHelper();
  return nullptr;
}
