#include "ImageStream.h"

#include <string.h>
#include <new>

#include "epub_mem.h"
#include <PNGdec.h>

bool ImageStream::open(const image_source_ops_t &ops)
{
  close();
  m_ops = ops;
  int size = 0;
  m_stream = ops.open ? ops.open(ops.ctx, &size) : nullptr;
  if (!m_stream)
  {
    memset(&m_ops, 0, sizeof(m_ops));
    return false;
  }
  m_size = size > 0 ? size : 0;
  m_pos = 0;
  m_phys = 0;
  m_head_len = 0;
  /* 预读头部。PNGdec 解码前要 seek 回偏移 8，这一段必须留在内存里。 */
  int want = m_size < kHeadCap ? m_size : kHeadCap;
  if (want > 0)
  {
    int got = m_ops.read(m_stream, m_head, want);
    m_head_len = got > 0 ? got : 0;
    m_phys = m_head_len;
  }
  return true;
}

void ImageStream::close()
{
  if (m_stream && m_ops.close) m_ops.close(m_stream);
  m_stream = nullptr;
  m_size = m_pos = m_phys = m_head_len = 0;
}

void ImageStream::destroy(ImageStream *s)
{
  if (!s) return;
  s->~ImageStream();
  epub_mem_free(s);
}

bool ImageStream::skip_to(int pos)
{
  if (pos < m_phys) return false;
  uint8_t sink[256];
  while (m_phys < pos)
  {
    int want = pos - m_phys;
    if (want > (int)sizeof(sink)) want = (int)sizeof(sink);
    int got = m_ops.read(m_stream, sink, want);
    if (got <= 0) return false;
    m_phys += got;
  }
  return true;
}

int ImageStream::read(uint8_t *buf, int len)
{
  if (!m_stream || !buf || len <= 0) return 0;
  int done = 0;
  if (m_pos < m_head_len)
  {
    int n = m_head_len - m_pos;
    if (n > len) n = len;
    memcpy(buf, m_head + m_pos, (size_t)n);
    m_pos += n;
    buf += n;
    len -= n;
    done += n;
    if (len == 0) return done;
  }
  if (m_pos >= m_size) return done;
  /* 头部之外的回跳我们做不到。宁可短读让解码器报错，也不要读错位置把图画花。 */
  if (m_pos < m_phys) return done;
  if (m_pos > m_phys && !skip_to(m_pos)) return done;
  if (len > m_size - m_pos) len = m_size - m_pos;
  if (len <= 0) return done;
  int got = m_ops.read(m_stream, buf, len);
  if (got < 0) got = 0;
  m_pos += got;
  m_phys = m_pos;
  return done + got;
}

int ImageStream::seek(int pos)
{
  if (!m_stream) return -1;
  if (pos < 0 || pos > m_size) return -1;
  if (pos <= m_head_len)
  {
    m_pos = pos;
    return pos;
  }
  if (m_ops.seek)
  {
    if (m_ops.seek(m_stream, pos) < 0) return -1;
    m_phys = pos;
    m_pos = pos;
    return pos;
  }
  if (pos < m_phys) return -1;
  m_pos = pos;   /* 真正的跳过推迟到 read()，连续小步 seek 不会各跳一次 */
  return pos;
}

ImageStream *ImageSource::open() const
{
  if (!m_valid) return nullptr;
  void *mem = epub_mem_malloc(sizeof(ImageStream));
  if (!mem) return nullptr;
  ImageStream *s = new (mem) ImageStream();
  if (!s->open(m_ops))
  {
    ImageStream::destroy(s);
    return nullptr;
  }
  return s;
}

/* ---- PNGdec ---- */
void *image_stream_png_open(const char *stream, int32_t *size)
{
  ImageStream *s = (ImageStream *)(void *)stream;
  if (!s) return nullptr;
  if (size) *size = s->size();
  return s;
}

int32_t image_stream_png_read(struct png_file_tag *file, uint8_t *buf, int32_t len)
{
  ImageStream *s = file ? (ImageStream *)file->fHandle : nullptr;
  if (!s) return 0;
  return (int32_t)s->read(buf, (int)len);
}

int32_t image_stream_png_seek(struct png_file_tag *file, int32_t pos)
{
  ImageStream *s = file ? (ImageStream *)file->fHandle : nullptr;
  if (!s) return -1;
  return (int32_t)s->seek((int)pos);
}

/* 流归调用方所有，PNG 关闭时不能替它关。 */
void image_stream_png_close(void *handle)
{
  (void)handle;
}
