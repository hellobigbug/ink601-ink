#pragma once
/*
 * 图片流式读取源（2026-12-23）。
 *
 * 原来每张图都先把整份压缩文件读进 PSRAM 再解码。一张 228KB 的插图要占 228KB，
 * 加上 4bpp 目标缓冲，峰值接近 400KB。PSRAM 池只有 6MB，排版缓存再占掉一部分，
 * 图片一多就撞 NO_MEM，界面上表现成这张图不显示。
 *
 * 这里把取字节抽象成回调三件套，解码器（PNGdec 的 read/seek、tjpgd 的 infunc）
 * 直接从流里拉字节，压缩文件不再整份进内存。
 *
 * 难点是 PNGdec 会先读 32 字节解析头，然后 seek 回偏移 8 开始解码，也就是需要
 * 一次向后 seek。ZIP 条目流只能顺序读，所以 ImageStream 在打开时预读一段头部，
 * 落在头部范围内的 seek 走内存，超出部分只允许向前跳。这样顺序源也能喂 PNGdec。
 */
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 一条顺序字节流的回调。seek 可以为 NULL，表示只允许向前跳。 */
typedef struct
{
  void *(*open)(void *ctx, int *size);        /* 新开一条位置在 0 的流，失败返回 NULL */
  int (*read)(void *stream, uint8_t *buf, int len);
  int (*seek)(void *stream, int pos);         /* 可为 NULL */
  void (*close)(void *stream);
  void *ctx;
} image_source_ops_t;

#ifdef __cplusplus
}

/* PNGdec 的结构体只在这里前向声明，免得每个包含者都被拖进 zlib 头。 */
struct png_file_tag;

class ImageStream
{
public:
  /* 头部预读上限。PNGdec 的回跳只落在前 2KB 内，8KB 留足余量。 */
  static const int kHeadCap = 8192;

  ImageStream() {}
  ~ImageStream() { close(); }

  bool open(const image_source_ops_t &ops);
  void close();

  /* 返回实际读到的字节数，0 表示结束或出错。 */
  int read(uint8_t *buf, int len);
  /* 成功返回目标位置，失败返回 -1。 */
  int seek(int pos);

  int size() const { return m_size; }
  int pos() const { return m_pos; }

  /* 流是 epub_mem_malloc 加定位构造出来的，不能用 delete 释放。 */
  static void destroy(ImageStream *s);

private:
  bool skip_to(int pos);

  image_source_ops_t m_ops;
  void *m_stream = nullptr;
  int m_size = 0;
  int m_pos = 0;        /* 逻辑位置 */
  int m_phys = 0;       /* 底层源已经读到的位置，只增不减 */
  int m_head_len = 0;
  uint8_t m_head[kHeadCap];
};

/* 可以反复开流的源。取尺寸和真正解码各开一条，互不干扰。 */
class ImageSource
{
public:
  ImageSource() {}
  explicit ImageSource(const image_source_ops_t &ops) : m_ops(ops), m_valid(true) {}

  bool valid() const { return m_valid; }
  /* 返回堆上分配的流，调用方用完 ImageStream::destroy。失败返回 nullptr。 */
  ImageStream *open() const;

private:
  image_source_ops_t m_ops;
  bool m_valid = false;
};

/* PNGdec 的四个回调。szFilename 位置传的是 ImageStream 指针。 */
void *image_stream_png_open(const char *stream, int32_t *size);
int32_t image_stream_png_read(struct png_file_tag *file, uint8_t *buf, int32_t len);
int32_t image_stream_png_seek(struct png_file_tag *file, int32_t pos);
void image_stream_png_close(void *handle);

#endif /* __cplusplus */
