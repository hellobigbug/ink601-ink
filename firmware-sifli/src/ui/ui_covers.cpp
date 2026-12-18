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
#include "kk_ui.h"

extern EpubListState epub_list_state;
extern "C" int book_epub_metadata(const char *path, char *title, size_t title_cap,
                                  char *author, size_t author_cap);

namespace
{
  // 书架最大封面约 154x218；保留足够分辨率，又限制 64 本的 PSRAM 占用。
  const int THUMB_W = 160, THUMB_H = 224;
  const int MAX_BOOKS = 64;

  struct CoverSlot
  {
    bool tried = false;
    bool title_tried = false;
    bool ok = false;
    uint8_t *thumb = nullptr;
    int tw = 0, th = 0;
    /* 最近按目标尺寸缩放好的封面（列格式，与竖屏帧缓冲一致），重绘时直接拷贝。
     * 每个封面保留两种尺寸：同一本书在主推卡片和网格里尺寸不同，避免互相挤掉。 */
    uint8_t *scaled[2] = {nullptr, nullptr};
    int sw[2] = {0, 0}, sh[2] = {0, 0};
    bool scaled_gray[2] = {false, false};
    bool scaled_fill[2] = {false, false};
    int scaled_next = 0;
  };
  CoverSlot s_slots[MAX_BOOKS];

  /* 捕获式渲染器：解码器经 draw_pixel 输出灰阶，这里存进 4bpp 缩略图 */
  class ThumbnailRenderer : public Renderer
  {
  public:
    ThumbnailRenderer(uint8_t *buf, int w, int h) : m_buf(buf), m_w(w), m_h(h) {}
    void draw_pixel(int x, int y, uint8_t color) override
    {
      if (x < 0 || x >= m_w || y < 0 || y >= m_h) return;
      int bw = (m_w + 1) / 2;
      uint8_t nib = (uint8_t)(color >> 4);
      uint8_t &byte = m_buf[y * bw + x / 2];
      if (x & 1) byte = (uint8_t)((byte & 0x0F) | (nib << 4));
      else       byte = (uint8_t)((byte & 0xF0) | nib);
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

  /* 封面缓存：按（路径+文件大小）哈希落盘到 /sdcard/.cache，重启后直接复用，
   * 不再为了缩略图重新解包 EPUB（这是开机书架慢的主因）。 */
  void cover_cache_path(const char *epub_path, char *out, int out_size)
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
    // CV2 采用较高分辨率；保留旧 CV1 文件，不把低分辨率结果误当作新缓存。
    rt_snprintf(out, out_size, "/sdcard/.cache/cv2_%08x.raw", (unsigned)h);
  }

  bool cover_cache_read(const char *path, CoverSlot &slot)
  {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    uint8_t hdr[8];
    if (read(fd, hdr, 8) != 8)
    {
      close(fd);
      return false;
    }
    if (hdr[0] != 'C' || hdr[1] != 'V' || hdr[2] != '2')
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
    int tw = hdr[4] | (hdr[5] << 8);
    int th = hdr[6] | (hdr[7] << 8);
    int len = ((tw + 1) / 2) * th;
    if (tw < 1 || th < 1 || tw > THUMB_W || th > THUMB_H || len > ((THUMB_W + 1) / 2) * THUMB_H)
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
    slot.ok = true;
    slot.tried = true;
    return true;
  }

  void cover_cache_write_none(const char *path)
  {
    mkdir("/sdcard/.cache", 0777);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    uint8_t hdr[8] = {'C', 'V', '2', 1, 0, 0, 0, 0};
    write(fd, hdr, 8);
    close(fd);
  }

  void cover_cache_write(const char *path, const CoverSlot &slot)
  {
    if (!slot.ok || !slot.thumb || slot.tw <= 0 || slot.th <= 0) return;
    mkdir("/sdcard/.cache", 0777);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    uint8_t hdr[8] = {'C', 'V', '2', 0,
                      (uint8_t)(slot.tw & 0xff), (uint8_t)(slot.tw >> 8),
                      (uint8_t)(slot.th & 0xff), (uint8_t)(slot.th >> 8)};
    write(fd, hdr, 8);
    int len = ((slot.tw + 1) / 2) * slot.th;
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
      const uint8_t *row = slot.thumb + sy * bw;
      int sum_x = 0, weights_x = 0;
      for (int sx = xs.first; sx <= xs.last; ++sx)
      {
        const uint8_t byte = row[sx / 2];
        const int gray = (sx & 1) ? (byte >> 4) : (byte & 0x0F);
        const int weight = sample_weight(xs, sx);
        sum_x += gray * 17 * weight;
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
    }
    slot.scaled_next = 0;
  }

  /* 预缩放成“每列 h 个 4bit 像素”的列格式（竖屏下一列就是帧缓冲的一行）。
   * fill=true 时居中裁剪源图填满 w×h（统一书封矩形），否则整图等比适应。
   * 命中缓存返回 true 并带出槽位下标；未命中则生成并返回 true；内存不足返回 false。 */
  bool ensure_scaled(CoverSlot &slot, int w, int h, bool fill, int *out_idx)
  {
    for (int i = 0; i < 2; i++)
    {
      if (slot.scaled[i] && slot.sw[i] == w && slot.sh[i] == h &&
          slot.scaled_fill[i] == fill)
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
    const bool identity = !fill && w == slot.tw && h == slot.th;
    int sx0 = 0, sy0 = 0, sw = slot.tw, sh = slot.th;
    if (fill) cover_src_rect(slot, w, h, &sx0, &sy0, &sw, &sh);
    bool gray = false;
    SampleSpan *ys_map = nullptr;
    if (!identity)
    {
      ys_map = (SampleSpan *)epub_mem_malloc((size_t)h * sizeof(SampleSpan));
      if (ys_map)
        for (int dy = 0; dy < h; ++dy) ys_map[dy] = sample_span_off(dy, h, sy0, sh);
    }
    for (int dx = 0; dx < w; ++dx)
    {
      const SampleSpan xs = identity ? SampleSpan{} : sample_span_off(dx, w, sx0, sw);
      uint8_t *col = buf + (size_t)dx * colb;
      memset(col, 0, colb);
      for (int dy = 0; dy < h; ++dy)
      {
        int v;
        if (identity)
        {
          const uint8_t byte = slot.thumb[dy * bw + dx / 2];
          v = (dx & 1) ? (byte >> 4) : (byte & 0x0F);
        }
        else
        {
          const SampleSpan ys = ys_map ? ys_map[dy] : sample_span_off(dy, h, sy0, sh);
          v = (thumb_gray(slot, bw, xs, ys) + 8) / 17;
        }
        if (v > 0 && v < 15) gray = true;
        if (dy & 1) col[dy / 2] |= (uint8_t)(v << 4);
        else col[dy / 2] |= (uint8_t)v;
      }
    }
    if (ys_map) epub_mem_free(ys_map);
    slot.scaled[idx] = buf;
    slot.sw[idx] = w;
    slot.sh[idx] = h;
    slot.scaled_gray[idx] = gray;
    slot.scaled_fill[idx] = fill;
    if (out_idx) *out_idx = idx;
    return true;
  }

  /* 竖屏时 UI 列是连续的原生缓冲行；其它情况用同色游程写入。
   * 原生格式：0=黑、15=白，偶数物理 x 在低半字节。两条路径都覆盖背景。
   * 直接写帧缓冲会绕过 Renderer 的灰阶检测，因此必须显式声明。 */
  void blit_gray(Renderer *r, CoverSlot &slot, int px, int py, int w, int h, bool fill = false)
  {
    const int bw = (slot.tw + 1) / 2;
    uint8_t *fb = r->raw_framebuffer();
    bool has_gray = false;
    /* 单像素覆盖无需两轮加权除法：原样取值，结果与通用路径一致。 */
    const bool identity = !fill && w == slot.tw && h == slot.th;
    int sx0 = 0, sy0 = 0, sw = slot.tw, sh = slot.th;
    if (fill) cover_src_rect(slot, w, h, &sx0, &sy0, &sw, &sh);
    if (fb && epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT)
    {
      /* 命中缩放缓存：每列直接整字节拷贝进帧缓冲，重绘书库时每个封面几毫秒。 */
      int scaled_idx = -1;
      if (ensure_scaled(slot, w, h, fill, &scaled_idx))
      {
        const int colb = (h + 1) / 2;
        const int fy = py + r->get_margin_top();
        int c0 = fy < 0 ? 0 : fy;
        int c1 = fy + h - 1;
        if (c1 >= EPD_WIDTH) c1 = EPD_WIDTH - 1;
        const int fx = px + r->get_margin_left();
        for (int dx = 0; dx < w; ++dx)
        {
          const int by = EPD_HEIGHT - 1 - (fx + dx);
          if (by < 0 || by >= EPD_HEIGHT || c1 < c0) continue;
          const uint8_t *col = slot.scaled[scaled_idx] + (size_t)dx * colb;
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
        if (slot.scaled_gray[scaled_idx]) r->needs_gray(0x88);
        return;
      }
      // 即使封面高于屏幕，也只存屏幕可见的部分。
      uint8_t pat[EPD_WIDTH];
      /* y 方向映射与列无关，预计算一次，避免每个像素做 64 位除法。
       * 分配失败时回退原路径，不影响显示和缩放结果。 */
      const int fy = py + r->get_margin_top();
      int c0 = fy < 0 ? 0 : fy;
      int c1 = fy + h - 1;
      if (c1 >= EPD_WIDTH) c1 = EPD_WIDTH - 1;
      const int visible_h = c1 >= c0 ? c1 - c0 + 1 : 0;
      SampleSpan *ys_map = nullptr;
      if (!identity && visible_h > 0)
      {
        ys_map = (SampleSpan *)epub_mem_malloc((size_t)visible_h * sizeof(SampleSpan));
        if (ys_map)
          for (int i = 0; i < visible_h; ++i)
            ys_map[i] = sample_span_off(c0 + i - fy, h, sy0, sh);
      }
      const int fx = px + r->get_margin_left();
      for (int dx = 0; dx < w; ++dx)
      {
        const int by = EPD_HEIGHT - 1 - (fx + dx);
        if (by < 0 || by >= EPD_HEIGHT || visible_h <= 0) continue;
        const SampleSpan xs = identity ? SampleSpan{} : sample_span_off(dx, w, sx0, sw);
        for (int c = c0; c <= c1; ++c)
        {
          int v;
          if (identity)
          {
            const int sy = c - fy;
            const uint8_t byte = slot.thumb[sy * bw + dx / 2];
            v = (dx & 1) ? (byte >> 4) : (byte & 0x0F);
          }
          else
          {
            const SampleSpan ys = ys_map ? ys_map[c - c0] : sample_span_off(c - fy, h, sy0, sh);
            v = (thumb_gray(slot, bw, xs, ys) + 8) / 17;
          }
          pat[c - c0] = (uint8_t)v;
          if (v > 0 && v < 15) has_gray = true;
        }
        uint8_t *row = fb + (size_t)by * (EPD_WIDTH / 2);
        int c = c0, i = 0;
        if (c & 1) { row[c / 2] = (uint8_t)((row[c / 2] & 0x0F) | (pat[i] << 4)); c++; i++; }
        while (c + 1 <= c1) { row[c / 2] = (uint8_t)(pat[i] | (pat[i + 1] << 4)); c += 2; i += 2; }
        if (c <= c1) row[c / 2] = (uint8_t)((row[c / 2] & 0xF0) | pat[i]);
      }
      if (ys_map) epub_mem_free(ys_map);
    }
    else
    {
      for (int dy = 0; dy < h; ++dy)
      {
        const SampleSpan ys = sample_span_off(dy, h, sy0, sh);
        int run0 = 0, last = -1;
        for (int dx = 0; dx <= w; ++dx)
        {
          int v = -1;
          if (dx < w)
          {
            const SampleSpan xs = sample_span_off(dx, w, sx0, sw);
            v = (thumb_gray(slot, bw, xs, ys) + 8) / 17;
            if (v > 0 && v < 15) has_gray = true;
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

  bool extract(int idx, CoverSlot &slot)
  {
    slot.tried = true;
    if (idx < 0 || idx >= epub_list_state.num_epubs) return false;
    EpubListItem &it = epub_list_state.epub_list[idx];
    const char *ext = strrchr(it.path, '.');
    if (!ext || strcasecmp(ext, ".epub") != 0) return false;
    char cache_path[96];
    cover_cache_path(it.path, cache_path, sizeof(cache_path));
    if (cover_cache_read(cache_path, slot))
      return true;
    Epub epub(it.path);
    if (!epub.load()) { cover_cache_write_none(cache_path); return false; }
    std::string href = epub.get_cover_image_item();
    if (href.empty()) { cover_cache_write_none(cache_path); return false; }
    size_t size = 0;
    uint8_t *data = epub.get_item_contents(href, &size);
    if (!data || size < 8)
    {
      if (data) epub_mem_free(data);
      cover_cache_write_none(cache_path);
      return false;
    }
    ImageHelper *helper = nullptr;
    if (data[0] == 0xFF && data[1] == 0xD8) helper = new JPEGHelper();
    else if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') helper = new PNGHelper();
    int iw = 0, ih = 0;
    bool ok = helper && helper->get_size(data, size, &iw, &ih) && iw > 0 && ih > 0;
    if (ok)
    {
      int tw = iw, th = ih;
      if (iw > THUMB_W || ih > THUMB_H)
      {
        if ((int64_t)iw * THUMB_H > (int64_t)ih * THUMB_W)
        {
          tw = THUMB_W;
          th = (int)((int64_t)ih * THUMB_W / iw);
        }
        else
        {
          th = THUMB_H;
          tw = (int)((int64_t)iw * THUMB_H / ih);
        }
      }
      if (tw < 1) tw = 1;
      if (th < 1) th = 1;
      uint8_t *buf = (uint8_t *)epub_mem_malloc(((tw + 1) / 2) * th);
      if (buf)
      {
        rt_memset(buf, 0xFF, ((tw + 1) / 2) * th);
        ThumbnailRenderer tr(buf, tw, th);
        ok = helper->render(data, size, &tr, 0, 0, tw, th);
        if (ok)
        {
          slot.thumb = buf;
          slot.tw = tw;
          slot.th = th;
          slot.ok = true;
          cover_cache_write(cache_path, slot);
        }
        else
        {
          epub_mem_free(buf);
        }
      }
      else
      {
        ok = false;
      }
    }
    delete helper;
    epub_mem_free(data);
    if (!ok) cover_cache_write_none(cache_path);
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

void ui_cover_border(Renderer *r, int x, int y, int w, int h)
{
  if (!r || w <= 0 || h <= 0) return;
  /* 细浅描边：向外 1px 浅灰，不压封面本身 */
  const uint8_t col = 102;
  r->fill_rect(x - 1, y - 1, w + 2, 1, col);
  r->fill_rect(x - 1, y + h, w + 2, 1, col);
  r->fill_rect(x - 1, y, 1, h, col);
  r->fill_rect(x + w, y, 1, h, col);
}

void ui_cover_round_corners(Renderer *r, int x, int y, int w, int h, int radius, uint8_t bg)
{
  if (!r || radius <= 0 || w <= radius * 2 || h <= radius * 2) return;
  const uint8_t border = 102;
  for (int pass = 0; pass < 4; pass++)
  {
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

bool ui_cover_blit(Renderer *r, int book_index, int x, int y, int w, int h)
{
  if (!r || book_index < 0 || book_index >= MAX_BOOKS || w <= 0 || h <= 0) return false;
  CoverSlot &slot = s_slots[book_index];
  if (!slot.tried) extract(book_index, slot);
  if (!slot.ok || !slot.thumb) return false;

  blit_gray(r, slot, x, y, w, h);
  ui_cover_border(r, x, y, w, h);
  return true;
}

/* ---------------- 后台封面/书名提取（批量队列，整页只重绘一次） ---------------- */
static volatile uint8_t s_job_pending[MAX_BOOKS];
static volatile unsigned s_cover_epoch = 0;
static rt_thread_t s_cover_thread = RT_NULL;

static void cover_worker(void *param)
{
  (void)param;
  bool batch_changed = false;
  for (;;)
  {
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
        ui_request_redraw = 2;   /* 2 = 封面/书名就绪：只在主页/书架时需要重绘 */
        batch_changed = false;
      }
      rt_thread_mdelay(50);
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
    if (ok)
    {
      tmp.title_tried = true;
      free_scaled(s_slots[idx]);
      if (s_slots[idx].thumb) epub_mem_free(s_slots[idx].thumb);
      s_slots[idx] = tmp;
    }
    else
    {
      free_scaled(s_slots[idx]);
      s_slots[idx].tried = true;
      s_slots[idx].ok = false;
    }
    batch_changed = true;
  }
}

void ui_cover_prefetch(int book_index)
{
  if (book_index < 0 || book_index >= MAX_BOOKS) return;
  if (s_slots[book_index].tried && s_slots[book_index].title_tried) return;
  s_job_pending[book_index] = 1;
  if (!s_cover_thread)
  {
    /* 封面提取链：Epub::load → tinyxml2 解析 → Zip 解压 → PNGdec/JPEGdec 渲染。
     * 8KB 栈在真机 PVG 封面解码时触发 STKOF（usage fault thread=cvr），
     * 2026-12-13 实测。放宽到 32KB；创建失败退回 16KB。 */
    s_cover_thread = rt_thread_create("cvr", cover_worker, RT_NULL, 32768, 25, 20);
    if (!s_cover_thread)
      s_cover_thread = rt_thread_create("cvr", cover_worker, RT_NULL, 16384, 25, 20);
    if (s_cover_thread) rt_thread_startup(s_cover_thread);
  }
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
  CoverSlot &slot = s_slots[book_index];
  if (!slot.ok || !slot.thumb) return false;
  blit_gray(r, slot, x, y, w, h, true);
  ui_cover_border(r, x, y, w, h);
  return true;
}

void ui_covers_invalidate(void)
{
  /* P1-4：书增删/排序后索引→书映射变化，全部槽失效并释放缩略图 */
  s_cover_epoch++;
  for (int i = 0; i < MAX_BOOKS; i++)
  {
    CoverSlot &s = s_slots[i];
    free_scaled(s);
    if (s.thumb) epub_mem_free(s.thumb);
    s.thumb = nullptr;
    s.tried = false;
    s.title_tried = false;
    s.ok = false;
    s.tw = 0;
    s.th = 0;
  }
}

bool ui_cover_blit_fit(Renderer *r, int book_index, int x, int y,
                       int box_w, int box_h,
                       int *out_x, int *out_y, int *out_w, int *out_h)
{
  if (!r || book_index < 0 || book_index >= MAX_BOOKS || box_w <= 0 || box_h <= 0) return false;
  CoverSlot &slot = s_slots[book_index];
  if (!slot.tried) extract(book_index, slot);
  if (!slot.ok || !slot.thumb) return false;

  /* 等比缩放到 box 内：宽受限则贴宽、高受限则贴高，另一维按原比例 */
  int w = box_w, h = box_h;
  if (slot.tw * box_h > slot.th * box_w)
  {
    h = slot.th * box_w / slot.tw;   /* 源更宽 → 宽度受限 */
  }
  else
  {
    w = slot.tw * box_h / slot.th;   /* 源更高 → 高度受限 */
  }
  if (w < 1) w = 1;
  if (h < 1) h = 1;

  const int px = x + (box_w - w) / 2;
  const int py = y + (box_h - h) / 2;
  if (out_x) *out_x = px;
  if (out_y) *out_y = py;
  if (out_w) *out_w = w;
  if (out_h) *out_h = h;

  blit_gray(r, slot, px, py, w, h);
  ui_cover_border(r, px, py, w, h);
  return true;
}
