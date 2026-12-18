#include "page_album.h"

#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ui_core.h"
#include "Renderer/JPEGHelper.h"
#include "Renderer/PNGHelper.h"
#include "epub_mem.h"

#include <dfs_posix.h>

extern "C" void ui_request_redraw_set(void);

namespace
{
  const char *kPhotoDir = "/sdcard/Photos";

  const int ID_BACK = 40;
  const int ID_GRID_BASE = 60;
  const int ID_TOGGLE_TOOLS = 80;
  const int ID_VIEW_PREV = 83;
  const int ID_VIEW_NEXT = 84;

  const int COLS = 3;
  const int GRID_GAP = 14;
  const int THUMB_W = 120;
  const int THUMB_H = 160;
  const size_t MAX_PHOTO_BYTES = 8 * 1024 * 1024;

  const uint8_t kBayer8[8][8] = {
      {0, 32, 8, 40, 2, 34, 10, 42},
      {48, 16, 56, 24, 50, 18, 58, 26},
      {12, 44, 4, 36, 14, 46, 6, 38},
      {60, 28, 52, 20, 62, 30, 54, 22},
      {3, 35, 11, 43, 1, 33, 9, 41},
      {51, 19, 59, 27, 49, 17, 57, 25},
      {15, 47, 7, 39, 13, 45, 5, 37},
      {63, 31, 55, 23, 61, 29, 53, 21}};

  bool is_image_file(const char *name)
  {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
           strcasecmp(dot, ".png") == 0;
  }

  /* 读整个文件到 PSRAM；返回缓冲与长度（调用方 epub_mem_free） */
  uint8_t *load_file(const char *path, size_t *out_len)
  {
    *out_len = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return nullptr;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > MAX_PHOTO_BYTES)
    {
      close(fd);
      return nullptr;
    }
    uint8_t *buf = (uint8_t *)epub_mem_malloc(st.st_size);
    if (!buf)
    {
      close(fd);
      return nullptr;
    }
    int got = read(fd, buf, st.st_size);
    close(fd);
    if (got != st.st_size)
    {
      epub_mem_free(buf);
      return nullptr;
    }
    *out_len = (size_t)st.st_size;
    return buf;
  }

  /* 按文件头选择解码器；返回是否需要调用方 delete */
  ImageHelper *helper_for(const uint8_t *data, size_t len)
  {
    if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8) return new JPEGHelper();
    if (len >= 4 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
      return new PNGHelper();
    return nullptr;
  }

  /* 捕获式渲染器：解码器 draw_pixel 输出灰阶，写入 4bpp 缩略图缓冲 */
  class ThumbCapture : public Renderer
  {
  public:
    ThumbCapture(uint8_t *buf, int w, int h) : m_buf(buf), m_w(w), m_h(h) {}
    void draw_pixel(int x, int y, uint8_t color) override
    {
      if (x < 0 || x >= m_w || y < 0 || y >= m_h) return;
      int bw = (m_w + 1) / 2;
      /* color 是亮度（255=白 0=黑）；翻成墨量 nib（15=黑）便于后续抖动 */
      uint8_t nib = (uint8_t)(15 - (color >> 4));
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

  /* 缩略图缓存：按相册索引懒加载（4bpp，最多 64 张） */
  struct ThumbSlot
  {
    bool tried = false;
    uint8_t *buf = nullptr;
    int tw = 0, th = 0;
  };
  ThumbSlot s_thumbs[PageAlbum::MAX_PHOTOS];

  void thumbs_invalidate()
  {
    for (int i = 0; i < PageAlbum::MAX_PHOTOS; i++)
    {
      if (s_thumbs[i].buf)
      {
        epub_mem_free(s_thumbs[i].buf);
        s_thumbs[i].buf = nullptr;
      }
      s_thumbs[i].tried = false;
      s_thumbs[i].tw = 0;
      s_thumbs[i].th = 0;
    }
  }

  bool thumb_extract(const char *path, ThumbSlot &slot)
  {
    slot.tried = true;
    size_t len = 0;
    uint8_t *data = load_file(path, &len);
    if (!data) return false;

    ImageHelper *helper = helper_for(data, len);
    bool ok = false;
    if (helper)
    {
      int iw = 0, ih = 0;
      bool gs = helper->get_size(data, len, &iw, &ih);
      if (gs && iw > 0 && ih > 0)
      {
        int tw = THUMB_W, th = THUMB_H;
        if (iw * th > ih * tw) th = ih * tw / iw;
        else tw = iw * th / ih;
        if (tw < 8) tw = 8;
        if (th < 8) th = 8;
        int bw = (tw + 1) / 2;
        uint8_t *buf = (uint8_t *)epub_mem_malloc(bw * th);
        if (buf)
        {
          rt_memset(buf, 0xFF, bw * th);
          ThumbCapture cap(buf, tw, th);
          bool rr = helper->render(data, len, &cap, 0, 0, tw, th);
          if (rr)
          {
            slot.buf = buf;
            slot.tw = tw;
            slot.th = th;
            ok = true;
          }
          else
          {
            epub_mem_free(buf);
          }
        }
      }
      delete helper;
    }
    epub_mem_free(data);
    return ok;
  }

  void blit_dither(Renderer *r, const ThumbSlot &slot, int x, int y, int w, int h)
  {
    const int bw = (slot.tw + 1) / 2;
    for (int dy = 0; dy < h; dy++)
    {
      int sy = dy * slot.th / h;
      if (sy >= slot.th) sy = slot.th - 1;
      for (int dx = 0; dx < w; dx++)
      {
        int sx = dx * slot.tw / w;
        if (sx >= slot.tw) sx = slot.tw - 1;
        uint8_t byte = slot.buf[sy * bw + sx / 2];
        int v = (sx & 1) ? (byte >> 4) : (byte & 0x0F);
        /* v 是墨量（15=全黑），Bayer 阈值判定为黑点；draw_pixel 0=黑 255=白 */
        bool ink = (v * 4) > kBayer8[(y + dy) & 7][(x + dx) & 7];
        r->draw_pixel(x + dx, y + dy, ink ? 0 : 255);
      }
    }
  }
}

PageAlbum::PageAlbum() {}

PageAlbum::~PageAlbum()
{
  thumbs_invalidate();
}

void PageAlbum::invalidateThumbs()
{
  thumbs_invalidate();
}

void PageAlbum::rescan()
{
  thumbs_invalidate();
  m_count = 0;
  m_scanned = true;
  m_page = 0;

  DIR *dir = opendir(kPhotoDir);
  if (!dir) return;
  struct dirent *ent;
  while ((ent = readdir(dir)) != nullptr && m_count < MAX_PHOTOS)
  {
    if (ent->d_name[0] == '.' || ent->d_type == DT_DIR) continue;
    if (!is_image_file(ent->d_name)) continue;
    rt_snprintf(m_photos[m_count].path, sizeof(m_photos[m_count].path),
                "%s/%s", kPhotoDir, ent->d_name);
    m_count++;
  }
  closedir(dir);
}

const char *PageAlbum::photoPath(int index) const
{
  return (index >= 0 && index < m_count) ? m_photos[index].path : "";
}

bool PageAlbum::blitThumb(Renderer *r, int index, int x, int y, int w, int h)
{
  if (index < 0 || index >= m_count) return false;
  ThumbSlot &slot = s_thumbs[index];
  if (!slot.tried) thumb_extract(m_photos[index].path, slot);
  if (!slot.buf) return false;
  blit_dither(r, slot, x, y, w, h);
  return true;
}

void PageAlbum::enter(UiApp &app)
{
  (void)app;
  rescan();
}

void PageAlbum::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();

  const int W = UiTheme::SCREEN_W;
  const int lh = renderer->get_line_height();
  const int M = UiTheme::MARGIN;
  const int content_w = W - M * 2;

  /* 题头：圆形返回键 + 标题（与全站同一套），计数在右 */
  {
    const int cy = UiTheme::STATUS_H + 24, rr = 22, bx = M;
    renderer->fill_circle(bx + rr, cy, rr, 255);
    ui_round_stroke(renderer, bx, cy - rr, rr * 2, rr * 2, rr, 2);
    for (int i = 0; i < 8; i++)
    {
      renderer->fill_rect(bx + rr - 8 + i, cy - 2 - i, 3, 3, 0);
      renderer->fill_rect(bx + rr - 8 + i, cy + 2 + i, 3, 3, 0);
    }
    ui_text(renderer, bx + rr * 2 + 14, cy - lh / 2, "相册", true);
    g_ui_controls.add(bx, cy - rr, rr * 2 + 14 + renderer->get_text_width("相册"),
                      rr * 2, ID_BACK, UI_CTL_TAP);
  }

  char cnt[24];
  rt_snprintf(cnt, sizeof(cnt), "%d", m_count);
  ui_text_gray(renderer, W - M - renderer->get_text_width(cnt),
               UiTheme::STATUS_H + 24 - lh / 2, cnt);

  if (m_count == 0)
  {
    ui_text_gray(renderer, M, UiTheme::STATUS_H + 110, "相册是空的", false, UiTheme::GRAY_TEXT);
    ui_text_gray(renderer, M, UiTheme::STATUS_H + 110 + lh + 10,
                 "请插入 TF 卡，把图片放到 Photos 目录", false, UiTheme::GRAY_TEXT_LIGHT);
    return;
  }

  const int cell_w = (content_w - GRID_GAP * (COLS - 1)) / COLS;
  const int cell_h = cell_w * 4 / 3;
  const int grid_top = UiTheme::STATUS_H + 76;
  int rows = (UiTheme::NAV_Y - grid_top - 40) / (cell_h + GRID_GAP);
  if (rows < 1) rows = 1;
  const int per_page = rows * COLS;
  const int pages = (m_count + per_page - 1) / per_page;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;
  const int start = m_page * per_page;

  for (int i = 0; i < per_page; i++)
  {
    int idx = start + i;
    if (idx >= m_count) break;
    int col = i % COLS;
    int row = i / COLS;
    int cx = M + col * (cell_w + GRID_GAP);
    int cy = grid_top + row * (cell_h + GRID_GAP);

    /* 先描边（内部会被填白），再贴缩略图，否则圆角描边会把图擦白 */
    ui_round_stroke(renderer, cx - 2, cy - 2, cell_w + 4, cell_h + 4, 8, 2);
    if (!blitThumb(renderer, idx, cx, cy, cell_w, cell_h))
    {
      /* 解码失败/过大的占位：横杠 */
      ui_round_fill(renderer, cx + cell_w / 2 - 18, cy + cell_h / 2 - 2, 36, 4, 2, 0);
    }
    g_ui_controls.add(cx, cy, cell_w, cell_h, ID_GRID_BASE + i, UI_CTL_TAP);
  }

  char pg[24];
  rt_snprintf(pg, sizeof(pg), "%d / %d", m_page + 1, pages);
  ui_text_gray(renderer, (W - renderer->get_text_width(pg)) / 2, UiTheme::NAV_Y - lh - 12, pg);
}

UiEventResult PageAlbum::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id >= ID_GRID_BASE && id < ID_GRID_BASE + 64)
  {
    int cell_w = (UiTheme::SCREEN_W - UiTheme::MARGIN * 2 - GRID_GAP * (COLS - 1)) / COLS;
    int cell_h = cell_w * 4 / 3;
    int rows = (UiTheme::NAV_Y - (UiTheme::STATUS_H + 76) - 40) / (cell_h + GRID_GAP);
    if (rows < 1) rows = 1;
    int idx = m_page * rows * COLS + (id - ID_GRID_BASE);
    if (idx >= 0 && idx < m_count)
    {
      app.push(new PagePhotoView(this, idx));
    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult PageAlbum::onInput(UiApp &app, const UiInput &input)
{
  (void)app;
  int cell_w = (UiTheme::SCREEN_W - UiTheme::MARGIN * 2 - GRID_GAP * (COLS - 1)) / COLS;
  int cell_h = cell_w * 4 / 3;
  int rows = (UiTheme::NAV_Y - (UiTheme::STATUS_H + 76) - 40) / (cell_h + GRID_GAP);
  if (rows < 1) rows = 1;
  int per_page = rows * COLS;
  int pages = per_page > 0 ? (m_count + per_page - 1) / per_page : 1;

  if (input.gesture == UiGesture::SWIPE_LEFT)
  {
    if (m_page + 1 < pages) m_page++;
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    if (m_page > 0) m_page--;
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

// ===========================================================================
// 全屏查看
// ===========================================================================
PagePhotoView::PagePhotoView(PageAlbum *album, int index) : m_album(album), m_index(index) {}

void PagePhotoView::enter(UiApp &app)
{
  app.requestFullRefresh();
}

void PagePhotoView::drawPhoto(Renderer *renderer, int ox, int oy, int ow, int oh)
{
  const char *path = m_album ? m_album->photoPath(m_index) : "";
  if (!path || !path[0]) return;

  size_t len = 0;
  uint8_t *data = load_file(path, &len);
  if (!data) return;
  ImageHelper *helper = helper_for(data, len);
  if (helper)
  {
    int iw = 0, ih = 0;
    if (helper->get_size(data, len, &iw, &ih) && iw > 0 && ih > 0)
    {
      /* 等比缩放适配目标框 */
      int tw = ow, th = oh;
      if (iw * th > ih * tw) th = ih * tw / iw;
      else tw = iw * th / ih;
      if (tw > iw) { tw = iw; th = ih; }
      int dx = ox + (ow - tw) / 2;
      int dy = oy + (oh - th) / 2;
      helper->render(data, len, renderer, dx, dy, tw, th);
    }
    delete helper;
  }
  epub_mem_free(data);
}

void PagePhotoView::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();

  const int W = UiTheme::SCREEN_W;
  const int H = UiTheme::SCREEN_H;
  const int lh = renderer->get_line_height();

  const int bar_h = m_tools ? 92 : 0;
  drawPhoto(renderer, 0, 0, W, H - bar_h);

  // 页码（右上）
  if (m_album)
  {
    char pg[32];
    rt_snprintf(pg, sizeof(pg), "%d / %d", m_index + 1, m_album->photoCount());
    int pw = renderer->get_text_width(pg);
    renderer->fill_rect(W - pw - 28, 12, pw + 20, lh + 10, 255);
    ui_text(renderer, W - pw - 18, 17, pg);
  }

  if (m_tools)
  {
    int by = H - bar_h;
    renderer->fill_rect(0, by, W, bar_h, 255);
    ui_rule_bar(renderer, 0, by, W, 0);
    ui_text(renderer, 32, by + (bar_h - lh) / 2, "返回", true);
    g_ui_controls.add(0, by, 160, bar_h, ID_BACK, UI_CTL_TAP);

    int nx = W - 160;
    ui_text(renderer, nx + 32, by + (bar_h - lh) / 2, "下一张");
    g_ui_controls.add(nx, by, 160, bar_h, ID_VIEW_NEXT, UI_CTL_TAP);
  }

  // 横向翻页热区（左/右 1/3），工具条打开时让位
  int hot_h = m_tools ? H - bar_h : H;
  g_ui_controls.add(0, 0, W / 3, hot_h, ID_VIEW_PREV, UI_CTL_TAP);
  g_ui_controls.add(W * 2 / 3, 0, W - W * 2 / 3, hot_h, ID_VIEW_NEXT, UI_CTL_TAP);
  if (!m_tools)
  {
    /* 中央点击呼出工具条：单独注册在中间热区之上（后注册优先命中） */
    g_ui_controls.add(W / 3, 0, W / 3, H, ID_TOGGLE_TOOLS, UI_CTL_TAP);
  }
}

UiEventResult PagePhotoView::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_BACK)
  {
    if (m_tools) { m_tools = false; app.markDirty(); }
    else app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_TOGGLE_TOOLS)
  {
    m_tools = true;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_VIEW_PREV)
  {
    if (m_index > 0) { m_index--; app.requestFullRefresh(); app.markDirty(); }
    return UiEventResult::HANDLED;
  }
  if (id == ID_VIEW_NEXT)
  {
    if (m_album && m_index + 1 < m_album->photoCount())
    {
      m_index++;
      app.requestFullRefresh();
      app.markDirty();
    }
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult PagePhotoView::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_LEFT && m_album && m_index + 1 < m_album->photoCount())
  {
    m_index++;
    app.requestFullRefresh();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_RIGHT && m_index > 0)
  {
    m_index--;
    app.requestFullRefresh();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
