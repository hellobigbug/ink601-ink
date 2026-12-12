#include "ui_covers.h"

#include <rtthread.h>
#include <dfs_posix.h>
#include <sys/stat.h>
#include <string>

#include "Renderer/Renderer.h"
#include "Renderer/JPEGHelper.h"
#include "Renderer/PNGHelper.h"
#include "EpubList/Epub.h"
#include "EpubList/EpubList.h"
#include "epub_mem.h"
#include "ui_core.h"

extern EpubListState epub_list_state;

namespace
{
  const int THUMB_W = 120, THUMB_H = 160;
  const int MAX_BOOKS = 64;

  struct CoverSlot
  {
    bool tried = false;
    bool ok = false;
    uint8_t *thumb = nullptr;
    int tw = 0, th = 0;
  };
  CoverSlot s_slots[MAX_BOOKS];

  /* 8x8 Bayer 有序抖动：灰阶 → 纯黑白（快速局刷安全） */
  const uint8_t kBayer8[8][8] = {
      {0, 32, 8, 40, 2, 34, 10, 42},
      {48, 16, 56, 24, 50, 18, 58, 26},
      {12, 44, 4, 36, 14, 46, 6, 38},
      {60, 28, 52, 20, 62, 30, 54, 22},
      {3, 35, 11, 43, 1, 33, 9, 41},
      {51, 19, 59, 27, 49, 17, 57, 25},
      {15, 47, 7, 39, 13, 45, 5, 37},
      {63, 31, 55, 23, 61, 29, 53, 21}};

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
    rt_snprintf(out, out_size, "/sdcard/.cache/cv_%08x.raw", (unsigned)h);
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
    if (hdr[0] != 'C' || hdr[1] != 'V' || hdr[2] != '1')
    {
      close(fd);
      return false;
    }
    int tw = hdr[4] | (hdr[5] << 8);
    int th = hdr[6] | (hdr[7] << 8);
    int len = ((tw + 1) / 2) * th;
    if (tw < 8 || th < 8 || tw > 400 || th > 600 || len > 120000)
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

  void cover_cache_write(const char *path, const CoverSlot &slot)
  {
    if (!slot.ok || !slot.thumb || slot.tw <= 0 || slot.th <= 0) return;
    mkdir("/sdcard/.cache", 0777);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    uint8_t hdr[8] = {'C', 'V', '1', 0,
                      (uint8_t)(slot.tw & 0xff), (uint8_t)(slot.tw >> 8),
                      (uint8_t)(slot.th & 0xff), (uint8_t)(slot.th >> 8)};
    write(fd, hdr, 8);
    int len = ((slot.tw + 1) / 2) * slot.th;
    write(fd, slot.thumb, len);
    close(fd);
  }

  bool extract(int idx, CoverSlot &slot)
  {
    slot.tried = true;
    if (idx < 0 || idx >= epub_list_state.num_epubs) return false;
    EpubListItem &it = epub_list_state.epub_list[idx];
    char cache_path[96];
    cover_cache_path(it.path, cache_path, sizeof(cache_path));
    if (cover_cache_read(cache_path, slot))
      return true;
    Epub epub(it.path);
    if (!epub.load()) return false;
    std::string href = epub.get_cover_image_item();
    if (href.empty()) return false;
    size_t size = 0;
    uint8_t *data = epub.get_item_contents(href, &size);
    if (!data || size < 8)
    {
      if (data) epub_mem_free(data);
      return false;
    }
    ImageHelper *helper = nullptr;
    if (data[0] == 0xFF && data[1] == 0xD8) helper = new JPEGHelper();
    else if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') helper = new PNGHelper();
    int iw = 0, ih = 0;
    bool ok = helper && helper->get_size(data, size, &iw, &ih) && iw > 0 && ih > 0;
    if (ok)
    {
      int tw = THUMB_W, th = THUMB_H;
      if (iw * th > ih * tw) th = ih * tw / iw;
      else tw = iw * th / ih;
      if (tw < 8) tw = 8;
      if (th < 8) th = 8;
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
    return ok;
  }
}

bool ui_cover_blit(Renderer *r, int book_index, int x, int y, int w, int h)
{
  if (!r || book_index < 0 || book_index >= MAX_BOOKS || w <= 0 || h <= 0) return false;
  CoverSlot &slot = s_slots[book_index];
  if (!slot.tried) extract(book_index, slot);
  if (!slot.ok || !slot.thumb) return false;

  const int bw = (slot.tw + 1) / 2;
  for (int dy = 0; dy < h; dy++)
  {
    int sy = dy * slot.th / h;
    if (sy >= slot.th) sy = slot.th - 1;
    for (int dx = 0; dx < w; dx++)
    {
      int sx = dx * slot.tw / w;
      if (sx >= slot.tw) sx = slot.tw - 1;
      uint8_t byte = slot.thumb[sy * bw + sx / 2];
      int v = (sx & 1) ? (byte >> 4) : (byte & 0x0F);
      bool on = (v * 4) > kBayer8[(y + dy) & 7][(x + dx) & 7];
      r->draw_pixel(x + dx, y + dy, on ? 255 : 0);
    }
  }
  return true;
}

/* ---------------- 后台封面提取（避免 TF 读卡卡住 UI） ---------------- */
static volatile int s_job_idx = -1;
static volatile unsigned s_cover_epoch = 0;
static rt_thread_t s_cover_thread = RT_NULL;

static void cover_worker(void *param)
{
  (void)param;
  for (;;)
  {
    int idx = s_job_idx;
    if (idx < 0)
    {
      rt_thread_mdelay(100);
      continue;
    }
    s_job_idx = -1;
    if (idx >= MAX_BOOKS) continue;
    if (s_slots[idx].tried) continue;
    unsigned epoch = s_cover_epoch;
    CoverSlot tmp;
    rt_memset(&tmp, 0, sizeof(tmp));
    bool ok = extract(idx, tmp);
    if (epoch != s_cover_epoch)
    {
      if (tmp.thumb) epub_mem_free(tmp.thumb);
      continue;
    }
    if (ok)
    {
      s_slots[idx] = tmp;
    }
    else
    {
      s_slots[idx].tried = true;
      s_slots[idx].ok = false;
    }
    ui_request_redraw = 1;
  }
}

void ui_cover_prefetch(int book_index)
{
  if (book_index < 0 || book_index >= MAX_BOOKS) return;
  if (s_slots[book_index].tried) return;
  s_job_idx = book_index;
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

  const int bw = (slot.tw + 1) / 2;
  for (int dy = 0; dy < h; dy++)
  {
    int sy = dy * slot.th / h;
    if (sy >= slot.th) sy = slot.th - 1;
    for (int dx = 0; dx < w; dx++)
    {
      int sx = dx * slot.tw / w;
      if (sx >= slot.tw) sx = slot.tw - 1;
      uint8_t byte = slot.thumb[sy * bw + sx / 2];
      int v = (sx & 1) ? (byte >> 4) : (byte & 0x0F);
      bool on = (v * 4) > kBayer8[(py + dy) & 7][(px + dx) & 7];
      r->draw_pixel(px + dx, py + dy, on ? 255 : 0);
    }
  }
  return true;
}

void ui_covers_invalidate(void)
{
  /* P1-4：书增删/排序后索引→书映射变化，全部槽失效并释放缩略图 */
  s_cover_epoch++;
  for (int i = 0; i < MAX_BOOKS; i++)
  {
    CoverSlot &s = s_slots[i];
    if (s.thumb) epub_mem_free(s.thumb);
    s.thumb = nullptr;
    s.tried = false;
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

  const int bw = (slot.tw + 1) / 2;
  for (int dy = 0; dy < h; dy++)
  {
    int sy = dy * slot.th / h;
    if (sy >= slot.th) sy = slot.th - 1;
    for (int dx = 0; dx < w; dx++)
    {
      int sx = dx * slot.tw / w;
      if (sx >= slot.tw) sx = slot.tw - 1;
      uint8_t byte = slot.thumb[sy * bw + sx / 2];
      int v = (sx & 1) ? (byte >> 4) : (byte & 0x0F);
      bool on = (v * 4) > kBayer8[(py + dy) & 7][(px + dx) & 7];
      r->draw_pixel(px + dx, py + dy, on ? 255 : 0);
    }
  }
  return true;
}