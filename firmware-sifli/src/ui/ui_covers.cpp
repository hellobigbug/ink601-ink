#include "ui_covers.h"
#include <math.h>

#include <rtthread.h>
#include <dfs_posix.h>
#include <sys/stat.h>
#include <string>
#include <string.h>
#include <strings.h>

#include "Renderer/Renderer.h"
#include "Renderer/JPEGHelper.h"
#include "Renderer/PNGHelper.h"
#include "EpubList/Epub.h"
#include "EpubList/EpubList.h"
#include "epd_driver.h"
#include "epub_mem.h"
#include "ui_core.h"
#include "type.h"
#include "kk_ui.h"
#include "cache_root.h"
#include "mem_section.h"


extern EpubListState epub_list_state;
extern AppUIState ui_state;
extern "C" int book_epub_metadata(const char *path, char *title, size_t title_cap,
                                  char *author, size_t author_cap);

namespace
{
  // 书架最大封面约 154x218；保留足够分辨率，又限制 64 本的 PSRAM 占用。
  const int THUMB_W = 160, THUMB_H = 224;
  const int LOCK_THUMB_W = 512, LOCK_THUMB_H = 720;
  const int MAX_BOOKS = 64;

  struct CoverSlot
  {
    bool tried = false;
    bool title_tried = false;
    bool ok = false;
    uint8_t *thumb = nullptr;
    int tw = 0, th = 0;
    bool thumb_gray8 = false;
    /* 最近按目标尺寸缩放好的封面（列格式，与竖屏帧缓冲一致），重绘时直接拷贝。
     * 每个封面保留两种尺寸：同一本书在主推卡片和网格里尺寸不同，避免互相挤掉。 */
    uint8_t *scaled[2] = {nullptr, nullptr};
    int sw[2] = {0, 0}, sh[2] = {0, 0};
    bool scaled_gray[2] = {false, false};
    bool scaled_fill[2] = {false, false};
    bool scaled_lift[2] = {false, false};
    int scaled_next = 0;
  };
  CoverSlot s_slots[MAX_BOOKS];
  /* One currently selected book gets a larger, 8-bit master for prominent covers. */
  CoverSlot s_lock_slot;
  int s_lock_slot_index = -1;
  static volatile int s_lock_job_pending = -1;
  static volatile int s_lock_attempted_index = -1;
  static volatile int s_lock_blit_busy = 0;
  static volatile int s_lock_ready_redraw_pending = 0;

  uint8_t s_lock_lift_lut[256];
  bool s_lock_lift_ready = false;

  int lock_lift_gray(int value)
  {
    if (!s_lock_lift_ready)
    {
      /* Raise shadow detail mildly for the cover-only lock screen. */
      for (int i = 0; i < 256; ++i)
        s_lock_lift_lut[i] = (uint8_t)(powf((float)i / 255.0f, 0.84f) * 255.0f + 0.5f);
      s_lock_lift_ready = true;
    }
    if (value < 0) value = 0;
    if (value > 255) value = 255;
    return s_lock_lift_lut[value];
  }

  /* 捕获式渲染器：解码器经 draw_pixel 输出灰阶，这里先存 8 位中间结果，
   * 量化成 16 级这一步交给 dither_serpentine（硬量化会让封面出现一块块色带）。 */
  class GrayCaptureRenderer : public Renderer
  {
  public:
    GrayCaptureRenderer(uint8_t *buf, int w, int h) : m_buf(buf), m_w(w), m_h(h) {}
    void draw_pixel(int x, int y, uint8_t color) override
    {
      if (x < 0 || x >= m_w || y < 0 || y >= m_h) return;
      m_buf[(size_t)y * m_w + x] = color;
    }
    int get_text_width(const char *, bool, bool) override { return 0; }
    int get_fixed_width_words(const char *, const char **, int, bool, bool) override { return 0; }
    void draw_text(int, int, const char *, bool, bool) override {}
    int draw_text2(int, int, const char *, bool, bool) override { return 0; }
    void draw_rect(int, int, int, int, uint8_t) override {}
    void draw_triangle(int, int, int, int, int, int, uint8_t) override {}
    void draw_circle(int, int, int, uint8_t) override {}
    void fill_triangle(int, int, int, int, int, int, uint8_t) override {}
    void fill_rect(int, int, int, int, uint8_t) override {}
    void fill_circle(int, int, int, uint8_t) override {}
    void needs_gray(uint8_t) override {}
    bool has_gray() override { return false; }
    void show_busy() override {}
    void show_img(int, int, int, int, const uint8_t *) override {}
    void clear_screen() override {}
    int get_page_width() override { return m_w; }
    int get_page_height() override { return m_h; }
    int get_space_width() override { return 0; }
    int get_line_height() override { return 0; }

  private:
    uint8_t *m_buf;
    int m_w, m_h;
  };

  /* 蛇形 Floyd–Steinberg 误差扩散：把 8 位灰阶量化到 16 级，丢掉的误差扩散给邻域，
   * 行内方向逐行交替，避免大面积渐变出现硬色带。
   * get(dx,dy) 取 8 位灰阶，put(dx,dy,level) 写 0..15 的量化结果。
   * err 是 2×(w+2) 的误差缓冲（调用方提供，函数内清零）。
   * 传入标定三表（sel/calb/gam，见 page_album_photo_cal_snapshot）时按实测标定选级，
   * 否则退回均匀 16 级。面板暗端塌陷、亮端压缩，均匀量化下封面同样糊成一片。 */
  template <typename Get, typename Put>
  void dither_serpentine(int w, int h, Get &&get, Put &&put, int *err,
                         const uint8_t *sel = nullptr, const uint8_t *calb = nullptr,
                         const uint8_t *gam = nullptr)
  {
    if (w <= 0 || h <= 0 || !err) return;
    int *cur = err;
    int *next = err + (w + 2);
    memset(err, 0, sizeof(int) * 2 * (size_t)(w + 2));
    for (int dy = 0; dy < h; ++dy)
    {
      const bool rev = (dy & 1) != 0;   /* 蛇形：奇数行从右往左 */
      const int dir = rev ? -1 : 1;
      memset(next, 0, sizeof(int) * (size_t)(w + 2));
      for (int i = 0; i < w; ++i)
      {
        const int dx = rev ? (w - 1 - i) : i;
        const int xi = dx + 1;   /* 缓冲左侧留 1 格，x-1 / x+1 都落在 [0, w+1] */
        int v = get(dx, dy) + cur[xi] / 16;
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        int q, e;
        if (sel && calb && gam)
        {
          /* 标定路径：在感知域里选级，误差按实测亮度反馈 */
          const int gv = gam[v];
          q = sel[gv];
          e = gv - calb[q];
        }
        else
        {
          q = (v + 8) / 17;
          if (q > 15) q = 15;
          e = v - q * 17;
        }
        cur[xi + dir] += e * 7;
        next[xi - dir] += e * 3;
        next[xi] += e * 5;
        next[xi + dir] += e * 1;
        put(dx, dy, q);
      }
      int *t = cur;
      cur = next;
      next = t;
    }
  }

  /* 把 8 位灰阶图抖动量化成行主序 4bpp（偶数 x 在低半字节，15=白）。
   * 误差缓冲分配失败时退回硬量化。 */
  void quantize_dithered(const uint8_t *gray, int w, int h, uint8_t *out)
  {
    const int bw = (w + 1) / 2;
    memset(out, 0xFF, (size_t)bw * h);
    auto put = [&](int dx, int dy, int q)
    {
      uint8_t &byte = out[(size_t)dy * bw + dx / 2];
      if (dx & 1) byte = (uint8_t)((byte & 0x0F) | (q << 4));
      else       byte = (uint8_t)((byte & 0xF0) | q);
    };
    int *err = (int *)epub_mem_malloc(sizeof(int) * 2 * (size_t)(w + 2));
    if (err)
    {

      dither_serpentine(w, h,
                        [&](int dx, int dy) { return (int)gray[(size_t)dy * w + dx]; },
                        put, err);
      epub_mem_free(err);
      return;
    }
    for (int dy = 0; dy < h; ++dy)
      for (int dx = 0; dx < w; ++dx)
        put(dx, dy, gray[(size_t)dy * w + dx] >> 4);
  }

  /* 封面缓存：按（路径+文件大小）哈希落盘到 /sdcard/.cache，重启后直接复用，
   * 不再为了缩略图重新解包 EPUB（这是开机书架慢的主因）。 */
  void cover_cache_path(const char *epub_path, char *out, int out_size,
                        const char *cache_id = "cv2")
  {
    struct stat st;
    unsigned long sz = 0;
    if (stat(epub_path, &st) == 0 && st.st_size > 0)
      sz = (unsigned long)st.st_size;
    unsigned h = 2166136261u;
    for (const char *p = epub_path; *p; p++)
    {
      h ^= (unsigned char)*p;
      h *= 16777619u;
    }
    for (int i = 0; i < 4; i++)
    {
      h ^= (unsigned)((sz >> (i * 8)) & 0xff);
      h *= 16777619u;
    }
    // Cache namespaces keep the shelf thumbnail separate from the lock-screen master.
    rt_snprintf(out, out_size, "%s/.cache/%s_%08x.raw", cache_root(), cache_id, (unsigned)h);
  }

  bool cover_cache_read(const char *path, CoverSlot &slot, int max_w, int max_h,
                        const char *cache_id)
  {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    uint8_t hdr[8];
    if (read(fd, hdr, 8) != 8)
    {
      close(fd);
      return false;
    }
    if (hdr[0] != (uint8_t)cache_id[0] || hdr[1] != (uint8_t)cache_id[1] ||
        hdr[2] != (uint8_t)cache_id[2])
    {
      close(fd);
      return false;
    }
    if (hdr[3] == 1)
    {
      /* 负缓存：这本书没有可用封面，下次开机不再重新解包 EPUB。 */
      close(fd);
      slot.tried = true;
      slot.ok = false;
      return true;
    }
    const bool gray8 = hdr[3] == 2;
    if (hdr[3] != 0 && !gray8) { close(fd); return false; }
    int tw = hdr[4] | (hdr[5] << 8);
    int th = hdr[6] | (hdr[7] << 8);
    int len = gray8 ? tw * th : ((tw + 1) / 2) * th;
    if (tw < 1 || th < 1 || tw > max_w || th > max_h ||
        len > (gray8 ? max_w * max_h : ((max_w + 1) / 2) * max_h))
    {
      close(fd);
      return false;
    }
    uint8_t *buf = (uint8_t *)epub_mem_malloc(len);
    if (!buf)
    {
      close(fd);
      return false;
    }
    if (read(fd, buf, len) != len)
    {
      epub_mem_free(buf);
      close(fd);
      return false;
    }
    close(fd);
    slot.thumb = buf;
    slot.tw = tw;
    slot.th = th;
    slot.thumb_gray8 = gray8;
    slot.ok = true;
    slot.tried = true;
    return true;
  }

  void cover_cache_write_none(const char *path, const char *cache_id)
  {
    char dir[64];
    rt_snprintf(dir, sizeof(dir), "%s/.cache", cache_root());
    mkdir(dir, 0777);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    uint8_t hdr[8] = {(uint8_t)cache_id[0], (uint8_t)cache_id[1],
                      (uint8_t)cache_id[2], 1, 0, 0, 0, 0};
    write(fd, hdr, 8);
    close(fd);
  }

  void cover_cache_write(const char *path, const CoverSlot &slot, const char *cache_id)
  {
    if (!slot.ok || !slot.thumb || slot.tw <= 0 || slot.th <= 0) return;
    char dir[64];
    rt_snprintf(dir, sizeof(dir), "%s/.cache", cache_root());
    mkdir(dir, 0777);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    uint8_t hdr[8] = {(uint8_t)cache_id[0], (uint8_t)cache_id[1],
                      (uint8_t)cache_id[2], (uint8_t)(slot.thumb_gray8 ? 2 : 0),
                      (uint8_t)(slot.tw & 0xff), (uint8_t)(slot.tw >> 8),
                      (uint8_t)(slot.th & 0xff), (uint8_t)(slot.th >> 8)};
    write(fd, hdr, 8);
    int len = slot.thumb_gray8 ? slot.tw * slot.th : ((slot.tw + 1) / 2) * slot.th;
    write(fd, slot.thumb, len);
    close(fd);
  }

  struct SampleSpan
  {
    int first, last, start, end;
  };

  // Q8 源像素坐标。缩小时按面积积分；放大时在像素中心之间线性插值。
  SampleSpan sample_span(int pos, int dst, int src)
  {
    SampleSpan span;
    if (dst < src)
    {
      span.start = (int)((int64_t)pos * src * 256 / dst);
      span.end = (int)((int64_t)(pos + 1) * src * 256 / dst);
      span.first = span.start / 256;
      span.last = (span.end - 1) / 256;
    }
    else
    {
      int center = (int)(((int64_t)(2 * pos + 1) * src * 128) / dst) - 128;
      if (center < 0) center = 0;
      if (center > (src - 1) * 256) center = (src - 1) * 256;
      span.first = center / 256;
      span.last = span.first + (center % 256 != 0);
      span.start = center;
      span.end = center; // 放大时是线性插值，不是覆盖区间
    }
    return span;
  }

  SampleSpan sample_span_off(int pos, int dst, int off, int src)
  {
    SampleSpan span = sample_span(pos, dst, src);
    span.first += off;
    span.last += off;
    span.start += off * 256;
    span.end += off * 256;
    return span;
  }

  /* 居中裁剪源缩略图，使宽高比与目标 w×h 完全一致（填满不拉伸）。 */
  void cover_src_rect(const CoverSlot &slot, int w, int h,
                      int *x0, int *y0, int *sw, int *sh)
  {
    int ox = 0, oy = 0, cw = slot.tw, ch = slot.th;
    if ((int64_t)cw * h > (int64_t)ch * w)
    {
      int nw = (int)((int64_t)ch * w / h);
      if (nw < 1) nw = 1;
      if (nw > cw) nw = cw;
      ox = (cw - nw) / 2;
      cw = nw;
    }
    else
    {
      int nh = (int)((int64_t)cw * h / w);
      if (nh < 1) nh = 1;
      if (nh > ch) nh = ch;
      oy = (ch - nh) / 2;
      ch = nh;
    }
    *x0 = ox;
    *y0 = oy;
    *sw = cw;
    *sh = ch;
  }

  int sample_weight(const SampleSpan &span, int i)
  {
    if (span.start == span.end)
    {
      if (span.first == span.last) return 256;
      const int frac = span.start % 256;
      return i == span.first ? 256 - frac : frac;
    }
    const int left = span.start > i * 256 ? span.start : i * 256;
    const int right = span.end < (i + 1) * 256 ? span.end : (i + 1) * 256;
    return right - left;
  }

  // 先横向、再纵向平均，保留 8 位中间精度，最后才量化成面板灰阶。
  int thumb_gray(const CoverSlot &slot, int bw, const SampleSpan &xs, const SampleSpan &ys)
  {
    int sum_y = 0, weights_y = 0;
    for (int sy = ys.first; sy <= ys.last; ++sy)
    {
      const int row_stride = slot.thumb_gray8 ? slot.tw : bw;
      const uint8_t *row = slot.thumb + sy * row_stride;
      int sum_x = 0, weights_x = 0;
      for (int sx = xs.first; sx <= xs.last; ++sx)
      {
        int gray;
        if (slot.thumb_gray8) gray = row[sx];
        else
        {
          const uint8_t byte = row[sx / 2];
          gray = ((sx & 1) ? (byte >> 4) : (byte & 0x0F)) * 17;
        }
        const int weight = sample_weight(xs, sx);
        sum_x += gray * weight;
        weights_x += weight;
      }
      const int weight = sample_weight(ys, sy);
      sum_y += ((sum_x + weights_x / 2) / weights_x) * weight;
      weights_y += weight;
    }
    return (sum_y + weights_y / 2) / weights_y;
  }

  void free_scaled(CoverSlot &slot)
  {
    for (int i = 0; i < 2; i++)
    {
      if (slot.scaled[i]) { epub_mem_free(slot.scaled[i]); slot.scaled[i] = nullptr; }
      slot.sw[i] = 0;
      slot.sh[i] = 0;
      slot.scaled_gray[i] = false;
      slot.scaled_fill[i] = false;
      slot.scaled_lift[i] = false;
    }
    slot.scaled_next = 0;
  }

  /* 临界区里只把指针摘出来，退出之后再释放。
   * epub_mem_free 内部要取信号量，调度器锁着的时候一旦阻塞就是全局死锁，
   * 表现为用几小时后整机卡住、只能断电。 */
  struct DeadBuffers
  {
    uint8_t *thumb = nullptr;
    uint8_t *scaled[2] = {nullptr, nullptr};
  };

  void take_buffers(CoverSlot &slot, DeadBuffers &dead, bool with_thumb)
  {
    if (with_thumb)
    {
      dead.thumb = slot.thumb;
      slot.thumb = nullptr;
      slot.thumb_gray8 = false;
    }
    for (int i = 0; i < 2; i++)
    {
      dead.scaled[i] = slot.scaled[i];
      slot.scaled[i] = nullptr;
      slot.sw[i] = 0;
      slot.sh[i] = 0;
      slot.scaled_gray[i] = false;
      slot.scaled_fill[i] = false;
      slot.scaled_lift[i] = false;
    }
    slot.scaled_next = 0;
  }

  void free_buffers(DeadBuffers &dead)
  {
    if (dead.thumb) { epub_mem_free(dead.thumb); dead.thumb = nullptr; }
    for (int i = 0; i < 2; i++)
      if (dead.scaled[i]) { epub_mem_free(dead.scaled[i]); dead.scaled[i] = nullptr; }
  }

  /* 预缩放成“每列 h 个 4bit 像素”的列格式（竖屏下一列就是帧缓冲的一行）。
   * fill=true 时居中裁剪源图填满 w×h（统一书封矩形），否则整图等比适应。
   * 取样出 8 位亮度后做蛇形误差扩散再量化，避免封面出现硬色带；
   * 结果缓存进 scaled[]，重绘时不再重复抖动（代价只付一次）。
   * 命中缓存返回 true 并带出槽位下标；未命中则生成并返回 true；内存不足返回 false。 */
  bool ensure_scaled(CoverSlot &slot, int w, int h, bool fill, bool lift, int *out_idx)
  {
    for (int i = 0; i < 2; i++)
    {
      if (slot.scaled[i] && slot.sw[i] == w && slot.sh[i] == h &&
          slot.scaled_fill[i] == fill && slot.scaled_lift[i] == lift)
      {
        if (out_idx) *out_idx = i;
        return true;
      }
    }
    int idx = -1;
    if (!slot.scaled[0]) idx = 0;
    else if (!slot.scaled[1]) idx = 1;
    else idx = slot.scaled_next & 1;
    if (slot.scaled[idx]) { epub_mem_free(slot.scaled[idx]); slot.scaled[idx] = nullptr; }
    slot.scaled_next = idx + 1;
    const int bw = (slot.tw + 1) / 2;
    const int colb = (h + 1) / 2;
    uint8_t *buf = (uint8_t *)epub_mem_malloc((size_t)w * colb);
    if (!buf) return false;
    const bool identity = !fill && !slot.thumb_gray8 && w == slot.tw && h == slot.th;
    int sx0 = 0, sy0 = 0, sw = slot.tw, sh = slot.th;
    if (fill) cover_src_rect(slot, w, h, &sx0, &sy0, &sw, &sh);
    bool gray = false;
    SampleSpan *ys_map = nullptr;
    SampleSpan *xs_map = nullptr;
    if (!identity)
    {
      ys_map = (SampleSpan *)epub_mem_malloc((size_t)h * sizeof(SampleSpan));
      if (ys_map)
        for (int dy = 0; dy < h; ++dy) ys_map[dy] = sample_span_off(dy, h, sy0, sh);
      /* 行主序抖动下每个像素都要取一次横向映射，先按列算好，省掉 h 倍的 64 位除法 */
      xs_map = (SampleSpan *)epub_mem_malloc((size_t)w * sizeof(SampleSpan));
      if (xs_map)
        for (int dx = 0; dx < w; ++dx) xs_map[dx] = sample_span_off(dx, w, sx0, sw);
    }
    memset(buf, 0, (size_t)w * colb);
    /* 取样：8 位亮度（0..255），逐行按蛇形顺序交给抖动器 */
    auto get = [&](int dx, int dy) -> int
    {
      if (identity)
      {
        const uint8_t byte = slot.thumb[(size_t)dy * bw + dx / 2];
        return ((dx & 1) ? (byte >> 4) : (byte & 0x0F)) * 17;
      }
      const SampleSpan xs = xs_map ? xs_map[dx] : sample_span_off(dx, w, sx0, sw);
      const SampleSpan ys = ys_map ? ys_map[dy] : sample_span_off(dy, h, sy0, sh);
      int gray = thumb_gray(slot, bw, xs, ys);
      return lift ? lock_lift_gray(gray) : gray;
    };
    auto put = [&](int dx, int dy, int q)
    {
      if (q > 0 && q < 15) gray = true;
      uint8_t &byte = buf[(size_t)dx * colb + dy / 2];
      if (dy & 1) byte = (uint8_t)((byte & 0x0F) | (q << 4));
      else       byte = (uint8_t)((byte & 0xF0) | q);
    };
    int *err = (int *)epub_mem_malloc(sizeof(int) * 2 * (size_t)(w + 2));
    if (err)
    {
      dither_serpentine(w, h, get, put, err);
      epub_mem_free(err);
    }
    else
    {
      /* 误差缓冲分配失败：退回不带抖动的量化，封面仍然能画出来 */
      for (int dy = 0; dy < h; ++dy)
        for (int dx = 0; dx < w; ++dx)
        {
          int q = (get(dx, dy) + 8) / 17;
          if (q > 15) q = 15;
          put(dx, dy, q);
        }
    }
    if (ys_map) epub_mem_free(ys_map);
    if (xs_map) epub_mem_free(xs_map);
    slot.scaled[idx] = buf;
    slot.sw[idx] = w;
    slot.sh[idx] = h;
    slot.scaled_gray[idx] = gray;
    slot.scaled_fill[idx] = fill;
    slot.scaled_lift[idx] = lift;
    if (out_idx) *out_idx = idx;
    return true;
  }

  /* 竖屏时 UI 列是连续的原生缓冲行；其它情况用同色游程写入。
   * 原生格式：0=黑、15=白，偶数物理 x 在低半字节。两条路径都覆盖背景。
   * 缩放与抖动都已经在 ensure_scaled 里做完并缓存，这里只负责搬运。
   * 直接写帧缓冲会绕过 Renderer 的灰阶检测，因此必须显式声明。 */
  void blit_gray(Renderer *r, CoverSlot &slot, int px, int py, int w, int h,
                 bool fill = false, bool lift = false)
  {
    int scaled_idx = -1;
    if (!ensure_scaled(slot, w, h, fill, lift, &scaled_idx))
    {
      /* 缩放缓冲分配失败（内存吃紧）：画一块白底，不留上一帧的残影 */
      r->fill_rect(px, py, w, h, 255);
      return;
    }
    const int colb = (h + 1) / 2;
    const uint8_t *cols = slot.scaled[scaled_idx];
    const bool has_gray = slot.scaled_gray[scaled_idx];
    uint8_t *fb = r->raw_framebuffer();
    if (fb && epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT)
    {
      /* 每列直接整字节拷贝进帧缓冲，重绘书库时每个封面几毫秒。 */
      const int fy = py + r->get_margin_top();
      int c0 = fy < 0 ? 0 : fy;
      int c1 = fy + h - 1;
      if (c1 >= EPD_WIDTH) c1 = EPD_WIDTH - 1;
      const int fx = px + r->get_margin_left();
      for (int dx = 0; dx < w; ++dx)
      {
        const int by = EPD_HEIGHT - 1 - (fx + dx);
        if (by < 0 || by >= EPD_HEIGHT || c1 < c0) continue;
        const uint8_t *col = cols + (size_t)dx * colb;
        uint8_t *row = fb + (size_t)by * (EPD_WIDTH / 2);
        /* 缓存列从本封面顶部(y=0)开始存，屏幕位置 c 对应缓存行 c - fy。 */
        int c = c0;
        while (c <= c1)
        {
          const int dy = c - fy;
          const uint8_t nib = (dy & 1) ? (col[dy / 2] >> 4) : (col[dy / 2] & 0x0F);
          if (c & 1)
          {
            row[c / 2] = (uint8_t)((row[c / 2] & 0x0F) | (nib << 4));
            c++;
            continue;
          }
          if (c + 1 > c1)
          {
            row[c / 2] = (uint8_t)((row[c / 2] & 0xF0) | nib);
            c++;
            continue;
          }
          const int dy1 = dy + 1;
          const uint8_t nib1 = (dy1 & 1) ? (col[dy1 / 2] >> 4) : (col[dy1 / 2] & 0x0F);
          row[c / 2] = (uint8_t)(nib | (nib1 << 4));
          c += 2;
        }
      }
    }
    else
    {
      for (int dy = 0; dy < h; ++dy)
      {
        int run0 = 0, last = -1;
        for (int dx = 0; dx <= w; ++dx)
        {
          int v = -1;
          if (dx < w)
          {
            const uint8_t byte = cols[(size_t)dx * colb + dy / 2];
            v = (dy & 1) ? (byte >> 4) : (byte & 0x0F);
          }
          if (v != last)
          {
            if (last >= 0) r->fill_rect(px + run0, py + dy, dx - run0, 1, (uint8_t)(last * 17));
            run0 = dx;
            last = v;
          }
        }
      }
    }
    if (has_gray) r->needs_gray(0x88);
  }

  bool extract(int idx, CoverSlot &slot, int max_w = THUMB_W, int max_h = THUMB_H,
               const char *cache_id = "cv2")
  {
    slot.tried = true;
    if (idx < 0 || idx >= epub_list_state.num_epubs) return false;
    EpubListItem &it = epub_list_state.epub_list[idx];
    const char *ext = strrchr(it.path, '.');
    if (!ext || strcasecmp(ext, ".epub") != 0) return false;

    char cache_path[96];
    cover_cache_path(it.path, cache_path, sizeof(cache_path), cache_id);
    if (cover_cache_read(cache_path, slot, max_w, max_h, cache_id))
      return slot.ok;

    Epub epub(it.path);
    if (!epub.load()) { cover_cache_write_none(cache_path, cache_id); return false; }
    std::string href = epub.get_cover_image_item();
    if (href.empty()) { cover_cache_write_none(cache_path, cache_id); return false; }
    size_t size = 0;
    uint8_t *data = epub.get_item_contents(href, &size);
    if (!data || size < 8)
    {
      if (data) epub_mem_free(data);
      cover_cache_write_none(cache_path, cache_id);
      return false;
    }

    ImageHelper *helper = nullptr;
    if (data[0] == 0xFF && data[1] == 0xD8) helper = new JPEGHelper();
    else if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
      helper = new PNGHelper();

    int iw = 0, ih = 0;
    bool ok = helper && helper->get_size(data, size, &iw, &ih) && iw > 0 && ih > 0;
    if (ok)
    {
      int tw = iw, th = ih;
      if (iw > max_w || ih > max_h)
      {
        if ((int64_t)iw * max_h > (int64_t)ih * max_w)
        {
          tw = max_w;
          th = (int)((int64_t)ih * max_w / iw);
        }
        else
        {
          th = max_h;
          tw = (int)((int64_t)iw * max_h / ih);
        }
      }
      if (tw < 1) tw = 1;
      if (th < 1) th = 1;

      const bool keep_gray8 = !strcmp(cache_id, "cl2");
      const size_t pixel_count = (size_t)tw * th;
      const size_t packed_size = (size_t)((tw + 1) / 2) * th;
      uint8_t *buf = (uint8_t *)epub_mem_malloc(keep_gray8 ? pixel_count : packed_size);
      uint8_t *gray = keep_gray8 ? buf : (uint8_t *)epub_mem_malloc(pixel_count);
      ok = false;
      if (buf && gray)
      {
        rt_memset(gray, 0xFF, pixel_count);
        GrayCaptureRenderer gr(gray, tw, th);
        if (helper->render(data, size, &gr, 0, 0, tw, th))
        {
          if (!keep_gray8) quantize_dithered(gray, tw, th, buf);
          slot.thumb = buf;
          slot.tw = tw;
          slot.th = th;
          slot.thumb_gray8 = keep_gray8;
          slot.ok = true;
          ok = true;
          buf = nullptr;  /* slot owns the result now */
          if (keep_gray8) gray = nullptr;
          cover_cache_write(cache_path, slot, cache_id);
        }
      }
      if (buf) epub_mem_free(buf);
      if (gray && gray != buf) epub_mem_free(gray);
    }
    delete helper;
    epub_mem_free(data);
    if (!ok) cover_cache_write_none(cache_path, cache_id);
    return ok;
  }
}

/* ---------------- 无封面：按书名/路径固定生成一种版式 ---------------- */
static void generated_title(Renderer *r, int x, int y, int w, int h, const char *title,
                            int px, uint8_t color, bool center)
{
  int starts[6], lens[6];
  int li = Kk::wrap_lines(r, title, w, px, true, starts, 6, lens);
  if (li <= 0) return;
  int lh = r->get_line_height();
  int total = li * lh;
  int ty = y + (h - total) / 2;
  if (ty < y) ty = y;
  char buf[192];
  for (int i = 0; i < li; i++)
  {
    int len = lens[i];
    if (len < 0) len = 0;
    if (len >= (int)sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, title + starts[i], len);
    buf[len] = 0;
    if (!buf[0]) continue;
    int tx = x;
    if (center)
    {
      int tw = Kk::text_width(r, buf, px, true);
      tx = x + (w - tw) / 2;
    }
    Kk::text(r, tx, ty + i * lh, buf, px, true, color);
  }
}

void ui_cover_draw_generated(Renderer *r, int x, int y, int w, int h,
                             const char *title, const char *seed)
{
  if (!r || w < 6 || h < 6) return;
  if (!title || !title[0]) title = "书";
  uint32_t hs = 2166136261u;
  const char *p = (seed && seed[0]) ? seed : title;
  for (; *p; ++p) { hs ^= (uint8_t)*p; hs *= 16777619u; }
  const int style = (int)((hs >> 8) % 6u);
  const int px = w >= 220 ? 30 : w >= 160 ? 26 : w >= 110 ? 22 : w >= 70 ? 18 : 16;
  const int m = w > 90 ? 10 : (w > 50 ? 6 : 3);
  r->needs_gray(0x88);
  switch (style)
  {
  case 0: /* 纸面双线 */
    r->fill_rect(x, y, w, h, 255);
    {
      int sq = w / 7; if (sq < 7) sq = 7;
      r->fill_rect(x + (w - sq) / 2, y + h / 10, sq, sq, 0xCC);
      generated_title(r, x + m, y + h * 34 / 100, w - 2 * m, h * 48 / 100, title, px, 0, true);
    }
    break;
  case 1: /* 墨块标题带 */
    r->fill_rect(x, y, w, h, 0xEE);
    {
      int r0 = w / 5; if (r0 < 6) r0 = 6;
      r->fill_circle(x + w * 3 / 4, y + h / 4, r0, 0xCC);
      r->fill_circle(x + w / 5, y + h / 3, r0 / 2, 0xDD);
      int band = h * 42 / 100;
      r->fill_rect(x, y + h - band, w, band, 0x66);
      generated_title(r, x + m, y + h - band + m / 2, w - 2 * m, band - m, title, px, 255, true);
    }
    break;
  case 2: /* 横纹标签 */
    r->fill_rect(x, y, w, h, 0xEE);
    {
      int st = h / 16; if (st < 3) st = 3;
      for (int sy = y + 5; sy < y + h; sy += st * 2)
        r->fill_rect(x, sy, w, st, 0xDD);
      int bh = h * 54 / 100;
      int by = y + (h - bh) / 2;
      r->fill_rect(x + m, by, w - 2 * m, bh, 255);
      generated_title(r, x + m + 6, by + 4, w - 2 * m - 10, bh - 8, title, px, 0, true);
    }
    break;
  case 3: /* 山月 */
    r->fill_rect(x, y, w, h, 0xEE);
    {
      int r0 = w / 4; if (r0 < 6) r0 = 6;
      r->fill_circle(x + w / 2, y + h * 28 / 100, r0, 0xCC);
      int band = h * 38 / 100;
      r->fill_rect(x, y + h - band, w, band, 0x55);
      r->fill_triangle(x, y + h, x + w / 2, y + h - band, x + w, y + h, 0x88);
      r->fill_triangle(x + w / 2, y + h, x + w * 3 / 4, y + h - band * 3 / 5, x + w, y + h, 0x66);
      generated_title(r, x + m, y + h - band + 2, w - 2 * m, band - 4, title, px, 255, true);
    }
    break;
  case 4: /* 竖幅条签 */
    r->fill_rect(x, y, w, h, 0xDD);
    {
      int vx = x + w / 6, vw = w - 2 * (w / 6);
      int vy = y + h / 10, vh = h - h / 5;
      r->fill_rect(vx, vy, vw, vh, 255);
      generated_title(r, vx + 5, vy + 4, vw - 10, vh - 8, title, px, 0, true);
    }
    break;
  default: /* 顶栏 + 角标 */
    r->fill_rect(x, y, w, h, 255);
    {
      int th = h / 6; if (th < 8) th = 8;
      r->fill_rect(x, y, w, th, 0xDD);
      int sq = w / 9; if (sq < 6) sq = 6;
      r->fill_rect(x + m, y + h - m - sq, sq, sq, 0x55);
      r->fill_rect(x + w - m - sq, y + th + m, sq / 2 > 3 ? sq / 2 : 3,
                   sq / 2 > 3 ? sq / 2 : 3, 0x99);
      generated_title(r, x + m, y + th + m, w - 2 * m, h - th - 2 * m, title, px, 0, true);
    }
    break;
  }
  ui_cover_border(r, x, y, w, h);
}

static inline uint8_t cover_border_color(void)
{
  /* 纯黑白主题用纯黑；灰阶主题从 102 加深到 68，避免白封面和浅底融在一起 */
  return Kk::themeBw() ? Kk::INK : Kk::G_COVER_EDGE;
}

void ui_cover_border(Renderer *r, int x, int y, int w, int h)
{
  if (!r || w <= 0 || h <= 0) return;
  /* 细描边：向外 1px，比封面底色更深 */
  const uint8_t col = cover_border_color();
  r->fill_rect(x - 1, y - 1, w + 2, 1, col);
  r->fill_rect(x - 1, y + h, w + 2, 1, col);
  r->fill_rect(x - 1, y, 1, h, col);
  r->fill_rect(x + w, y, 1, h, col);
}

void ui_cover_round_corners(Renderer *r, int x, int y, int w, int h, int radius, uint8_t bg,
                            int corners)
{
  if (!r || radius <= 0 || w <= radius * 2 || h <= radius * 2) return;
  const uint8_t border = cover_border_color();
  for (int pass = 0; pass < 4; pass++)
  {
    if (corners && !(corners & (1 << pass))) continue;   /* corners：位 0..3 = 左上 右上 左下 右下，0 = 全部 */
    const bool left = (pass & 1) == 0;
    const bool top = (pass & 2) == 0;
    for (int iy = -1; iy <= radius; iy++)
    {
      for (int ix = -1; ix <= radius; ix++)
      {
        const int px = left ? x + ix : x + w - 1 - ix;
        const int py = top ? y + iy : y + h - 1 - iy;
        const float cxp = (left ? x + radius - 0.5f : x + w - 1 - radius + 0.5f) - px;
        const float cyp = (top ? y + radius - 0.5f : y + h - 1 - radius + 0.5f) - py;
        const float dist = sqrtf(cxp * cxp + cyp * cyp);
        if (dist > radius + 0.3f)
          r->fill_rect(px, py, 1, 1, bg);
        else if (dist >= radius - 0.8f)
          r->fill_rect(px, py, 1, 1, border);
      }
    }
  }
}

/* ---------------- 后台封面/书名提取（批量队列，整页只重绘一次） ---------------- */
static volatile uint8_t s_job_pending[MAX_BOOKS];
static volatile unsigned s_cover_epoch = 0;
static rt_thread_t s_cover_thread = RT_NULL;
/* 封面提取链栈放 PSRAM：SRAM 堆紧张时 32KB 动态栈创建失败会导致封面永不提取。 */
static struct rt_thread s_cover_thread_obj;
L2_NON_RET_BSS_SECT_BEGIN(cover_stack)
L2_NON_RET_BSS_SECT(cover_stack, ALIGN(8) static uint8_t s_cover_stack[32768]);
L2_NON_RET_BSS_SECT_END
static volatile int s_cover_parked = 0;
/* 空闲/暂停等待信号量：入队与存储暂停广播 release，不再 50ms 轮询。
 * take 带 1s 超时兜底，漏唤醒最多迟到 1s，不会睡死。 */
static struct rt_semaphore s_cover_wake;
static volatile int s_cover_wake_ready = 0;
static void cover_wake_init()
{
  if (s_cover_wake_ready) return;
  rt_sem_init(&s_cover_wake, "cvwake", 0, RT_IPC_FLAG_FIFO);
  ui_worker_wake_register(&s_cover_wake);
  s_cover_wake_ready = 1;
}
static void cover_wake()
{
  if (s_cover_wake_ready) rt_sem_release(&s_cover_wake);
}
static void cover_wait()
{
  rt_sem_take(&s_cover_wake, rt_tick_from_millisecond(1000));
}

static void cover_worker(void *param)
{
  (void)param;
  bool batch_changed = false;
  for (;;)
  {
    /* 存储暂停：停在任务边界，等主循环卸载/重挂载完成。 */
    if (ui_storage_pause_req)
    {
      s_cover_parked = 1;
      while (ui_storage_pause_req) cover_wait();
      s_cover_parked = 0;
    }
    const int lock_idx = s_lock_job_pending;
    if (lock_idx >= 0)
    {
      s_lock_job_pending = -1;
      const unsigned epoch = s_cover_epoch;
      CoverSlot tmp;
      rt_memset(&tmp, 0, sizeof(tmp));
      const rt_tick_t started = rt_tick_get_millisecond();
      const bool ok = extract(lock_idx, tmp, LOCK_THUMB_W, LOCK_THUMB_H, "cl2");
      const rt_tick_t elapsed = rt_tick_get_millisecond() - started;
      if (elapsed >= 100)
        rt_kprintf("[cover] large master idx=%d %dx%d %ums ok=%d\n", lock_idx,
                   tmp.tw, tmp.th, (unsigned)elapsed, ok ? 1 : 0);
      if (epoch == s_cover_epoch)
      {
        s_lock_attempted_index = lock_idx;
        if (ok && tmp.thumb_gray8)
        {
          DeadBuffers dead;
          for (;;)
          {
            rt_enter_critical();
            if (!s_lock_blit_busy)
            {
              take_buffers(s_lock_slot, dead, true);
              tmp.title_tried = true;
              s_lock_slot = tmp;
              s_lock_slot_index = lock_idx;
              rt_exit_critical();
              break;
            }
            rt_exit_critical();
            rt_thread_mdelay(1);
          }
          free_buffers(dead);
          /* Keep the decoded master for the next natural page draw. Redrawing the current
           * lock/home frame here adds a weak gray differential pass that visibly blurs
           * artwork and text which were already landed by the first full refresh. */
        }
      }
      else if (tmp.thumb)
      {
        epub_mem_free(tmp.thumb);
      }
      continue;
    }
    int idx = -1;
    for (int i = 0; i < MAX_BOOKS; i++)
    {
      if (s_job_pending[i])
      {
        idx = i;
        s_job_pending[i] = 0;
        break;
      }
    }
    if (idx < 0)
    {
      if (batch_changed)
      {
        /* Cover completion never forces an extra frame. The next page draw consumes the
         * cached artwork with its normal clean refresh. */
        s_lock_ready_redraw_pending = 0;
        batch_changed = false;
      }
      cover_wait();   /* 无任务：阻塞等入队唤醒 */
      continue;
    }
    if (idx >= epub_list_state.num_epubs) continue;
    CoverSlot &slot = s_slots[idx];
    if (slot.tried && slot.title_tried) continue;
    bool title_changed = false;
    if (!slot.title_tried)
    {
      slot.title_tried = true;
      EpubListItem &it = epub_list_state.epub_list[idx];
      const char *ext = strrchr(it.path, '.');
      if (ext && !strcasecmp(ext, ".epub"))
      {
        char mt[MAX_TITLE_SIZE] = {0};
        char au[64];
        if (book_epub_metadata(it.path, mt, sizeof(mt), au, sizeof(au)) == 0 && mt[0] &&
            strcmp(mt, it.title) != 0)
        {
          strncpy(it.title, mt, MAX_TITLE_SIZE - 1);
          it.title[MAX_TITLE_SIZE - 1] = 0;
          title_changed = true;
        }
      }
    }
    if (slot.tried)
    {
      if (title_changed) batch_changed = true;
      continue;
    }
    unsigned epoch = s_cover_epoch;
    CoverSlot tmp;
    rt_memset(&tmp, 0, sizeof(tmp));
    const rt_tick_t started = rt_tick_get_millisecond();
    bool ok = extract(idx, tmp);
    const rt_tick_t elapsed = rt_tick_get_millisecond() - started;
    if (elapsed >= 100)
      rt_kprintf("[cover] load idx=%d %ums ok=%d\n", idx, (unsigned)elapsed, ok ? 1 : 0);
    if (epoch != s_cover_epoch)
    {
      if (tmp.thumb) epub_mem_free(tmp.thumb);
      if (title_changed) batch_changed = true;
      continue;
    }
    /* 槽位提交与 ui_covers_invalidate 互斥：两者都短暂关调度器。 */
    DeadBuffers dead;
    rt_enter_critical();
    if (ok)
    {
      tmp.title_tried = true;
      take_buffers(s_slots[idx], dead, true);
      s_slots[idx] = tmp;
    }
    else
    {
      /* 提取失败：保留槽位里原来的缩略图，只丢缩放缓冲 */
      take_buffers(s_slots[idx], dead, false);
      s_slots[idx].tried = true;
      s_slots[idx].ok = false;
    }
    rt_exit_critical();
    free_buffers(dead);   /* 释放放到临界区之外 */
    batch_changed = true;
  }
}

static void ensure_cover_worker()
{
  cover_wake_init();
  if (!s_cover_thread &&
      rt_thread_init(&s_cover_thread_obj, "cvr", cover_worker, RT_NULL,
                     s_cover_stack, sizeof(s_cover_stack), 25, 20) == RT_EOK)
  {
    s_cover_thread = &s_cover_thread_obj;
    rt_thread_startup(&s_cover_thread_obj);
  }
}

bool ui_cover_lock_ready(int book_index)
{
  rt_enter_critical();
  const bool ready = s_lock_slot_index == book_index && s_lock_slot.ok &&
                     s_lock_slot.thumb_gray8;
  rt_exit_critical();
  return ready;
}

bool ui_cover_load_lock_cache(int book_index)
{
  if (book_index < 0 || book_index >= epub_list_state.num_epubs) return false;
  if (ui_cover_lock_ready(book_index)) return true;

  EpubListItem &it = epub_list_state.epub_list[book_index];
  char cache_path[96];
  cover_cache_path(it.path, cache_path, sizeof(cache_path), "cl2");

  CoverSlot tmp;
  rt_memset(&tmp, 0, sizeof(tmp));
  const bool cache_found = cover_cache_read(cache_path, tmp, LOCK_THUMB_W, LOCK_THUMB_H, "cl2");
  if (!cache_found || !tmp.ok || !tmp.thumb || !tmp.thumb_gray8)
  {
    if (tmp.thumb) epub_mem_free(tmp.thumb);
    if (cache_found) s_lock_attempted_index = book_index;
    return false;
  }

  DeadBuffers dead;
  rt_enter_critical();
  take_buffers(s_lock_slot, dead, true);
  tmp.title_tried = true;
  s_lock_slot = tmp;
  s_lock_slot_index = book_index;
  s_lock_attempted_index = book_index;
  rt_exit_critical();
  free_buffers(dead);
  rt_kprintf("[cover] lock cache idx=%d %dx%d\n", book_index, tmp.tw, tmp.th);
  return true;
}

static bool lock_slot_pin(int book_index)
{
  rt_enter_critical();
  const bool ready = s_lock_slot_index == book_index && s_lock_slot.ok &&
                     s_lock_slot.thumb_gray8;
  if (ready) s_lock_blit_busy = 1;
  rt_exit_critical();
  return ready;
}

static void lock_slot_unpin()
{
  rt_enter_critical();
  s_lock_blit_busy = 0;
  rt_exit_critical();
}

int ui_covers_worker_parked(void)
{
  if (!s_cover_thread) return 1;
  return s_cover_parked ? 1 : 0;
}

void ui_cover_prefetch(int book_index)
{
  if (book_index < 0 || book_index >= MAX_BOOKS) return;
  if (s_slots[book_index].tried && s_slots[book_index].title_tried) return;
  s_job_pending[book_index] = 1;
  ensure_cover_worker();
  cover_wake();
}

void ui_cover_prefetch_lock(int book_index)
{
  if (book_index < 0 || book_index >= MAX_BOOKS) return;
  if (s_lock_slot_index == book_index && s_lock_slot.ok && s_lock_slot.thumb_gray8) return;
  if (s_lock_attempted_index == book_index || s_lock_job_pending == book_index) return;
  s_lock_job_pending = book_index;
  ensure_cover_worker();
  cover_wake();
}

bool ui_cover_blit_fit_cached(Renderer *r, int book_index, int x, int y,
                              int box_w, int box_h,
                              int *out_x, int *out_y, int *out_w, int *out_h)
{
  if (!r || book_index < 0 || book_index >= MAX_BOOKS || box_w <= 0 || box_h <= 0) return false;
  CoverSlot &slot = s_slots[book_index];
  if (!slot.ok || !slot.thumb) return false;

  int w = box_w, h = box_h;
  if (slot.tw * box_h > slot.th * box_w)
    h = slot.th * box_w / slot.tw;
  else
    w = slot.tw * box_h / slot.th;
  if (w < 1) w = 1;
  if (h < 1) h = 1;
  const int px = x + (box_w - w) / 2;
  const int py = y + (box_h - h) / 2;
  if (out_x) *out_x = px;
  if (out_y) *out_y = py;
  if (out_w) *out_w = w;
  if (out_h) *out_h = h;

  rt_tick_t t0 = rt_tick_get_millisecond();
  blit_gray(r, slot, px, py, w, h);
  ui_cover_border(r, px, py, w, h);
  const rt_tick_t elapsed = rt_tick_get_millisecond() - t0;
  if (elapsed >= 30)
    rt_kprintf("[cover] blit idx=%d %dx%d %ums\n", book_index, w, h, (unsigned)elapsed);
  return true;
}

bool ui_cover_blit_cover_cached(Renderer *r, int book_index, int x, int y, int w, int h)
{
  if (!r || book_index < 0 || book_index >= MAX_BOOKS || w <= 0 || h <= 0) return false;
  if (w >= 170 && h >= 210)
  {
    ui_cover_load_lock_cache(book_index);
    ui_cover_prefetch_lock(book_index);
    if (lock_slot_pin(book_index))
    {
      blit_gray(r, s_lock_slot, x, y, w, h, true);
      lock_slot_unpin();
    }
    else
    {
      CoverSlot &slot = s_slots[book_index];
      if (!slot.ok || !slot.thumb) return false;
      blit_gray(r, slot, x, y, w, h, true);
    }
  }
  else
  {
    CoverSlot &slot = s_slots[book_index];
    if (!slot.ok || !slot.thumb) return false;
    blit_gray(r, slot, x, y, w, h, true);
  }
  ui_cover_border(r, x, y, w, h);
  return true;
}

bool ui_cover_blit_lock_cached(Renderer *r, int book_index, int x, int y, int w, int h)
{
  if (!r || book_index < 0 || book_index >= MAX_BOOKS || w <= 0 || h <= 0) return false;
  ui_cover_load_lock_cache(book_index);
  ui_cover_prefetch_lock(book_index);
  if (lock_slot_pin(book_index))
  {
    /* Resample original grayscale at screen size before converting to 16 levels. */
    blit_gray(r, s_lock_slot, x, y, w, h, true, true);
    lock_slot_unpin();
    return true;
  }
  CoverSlot &slot = s_slots[book_index];
  if (!slot.ok || !slot.thumb) return false;
  blit_gray(r, slot, x, y, w, h, true, true);
  return true;
}

void ui_covers_invalidate(void)
{
  /* P1-4：书增删/排序后索引→书映射变化，全部槽失效并释放缩略图 */
  s_cover_epoch++;
  s_lock_job_pending = -1;
  s_lock_attempted_index = -1;
  s_lock_ready_redraw_pending = 0;
  static DeadBuffers dead[MAX_BOOKS];
  rt_enter_critical();
  for (int i = 0; i < MAX_BOOKS; i++)
  {
    CoverSlot &s = s_slots[i];
    take_buffers(s, dead[i], true);
    s.tried = false;
    s.title_tried = false;
    s.ok = false;
    s.tw = 0;
    s.th = 0;
  }
  rt_exit_critical();
  /* 释放必须在临界区之外：epub_mem_free 会取信号量，锁着调度器时阻塞就是全局死锁 */
  for (int i = 0; i < MAX_BOOKS; i++) free_buffers(dead[i]);
  DeadBuffers lock_dead;
  take_buffers(s_lock_slot, lock_dead, true);
  free_buffers(lock_dead);
  s_lock_slot.ok = false;
  s_lock_slot.tried = false;
  s_lock_slot.thumb_gray8 = false;
  s_lock_slot_index = -1;
}

void ui_cover_clear_cache(int book_index)
{
  if (book_index < 0 || book_index >= epub_list_state.num_epubs) return;
  const EpubListItem &it = epub_list_state.epub_list[book_index];
  char cache_path[96];
  cover_cache_path(it.path, cache_path, sizeof(cache_path), "cv2");
  unlink(cache_path);
  cover_cache_path(it.path, cache_path, sizeof(cache_path), "cl2");
  unlink(cache_path);

  DeadBuffers shelf_dead;
  DeadBuffers lock_dead;
  rt_enter_critical();
  take_buffers(s_slots[book_index], shelf_dead, true);
  s_slots[book_index].tried = false;
  s_slots[book_index].title_tried = false;
  s_slots[book_index].ok = false;
  s_slots[book_index].tw = 0;
  s_slots[book_index].th = 0;
  if (s_lock_slot_index == book_index)
  {
    take_buffers(s_lock_slot, lock_dead, true);
    s_lock_slot.tried = false;
    s_lock_slot.ok = false;
    s_lock_slot.tw = 0;
    s_lock_slot.th = 0;
    s_lock_slot_index = -1;
  }
  rt_exit_critical();
  free_buffers(shelf_dead);
  free_buffers(lock_dead);
  if (s_lock_attempted_index == book_index) s_lock_attempted_index = -1;
  if (s_lock_job_pending == book_index) s_lock_job_pending = -1;
}

