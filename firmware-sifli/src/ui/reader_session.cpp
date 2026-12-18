#include "reader_session.h"

#include <limits.h>
#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <dfs_posix.h>

#include "reading_settings.h"
#include "font_manager.h"
#include "ui_core.h"
#include "ui_settings.h"
#include "epub_screen.h"
#include "Renderer/Renderer.h"
#include "kk_ui.h"

extern "C" {
#include "book_source.h"
#include "book_layout.h"
#include "book_font_size.h"
#include "ttf_font.h"
#include "esp_err.h"
#include "epub_mem.h"
}

namespace
{
const int kReaderTopInset = 24;
const int kReaderSafeBottom = 1008;
const int kReaderFooterHeight = 40;
const int kReaderFooterPx = 20;
/* 原生 4bpp 帧缓冲大小（与 EpdiyFrameBufferRenderer::clear_screen 一致） */
const size_t kReaderFrameBytes = (size_t)UiTheme::SCREEN_W * UiTheme::SCREEN_H / 2;
static char s_excerpt[160] = {0};
static char s_excerpt_path[160] = {0};

static bool excerpt_from_block(const html_text_t &t, const blk_t &b, char *out, int cap)
{
  if (!t.utf8 || b.image >= 0 || b.len < 8) return false;
  int o = 0;
  bool ended = false;
  const size_t end = b.offset + b.len;
  for (size_t i = b.offset; i < end && o < cap - 8; )
  {
    unsigned char c = (unsigned char)t.utf8[i];
    int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    if (i + len > end) len = 1;
    if (c == '\n' || c == '\r' || c == '\t' || c == 0xA0) { i += len; continue; }
    if (c == ' ' && o > 0 && out[o - 1] == ' ') { i += len; continue; }
    if (o == 0 && c == ' ') { i += len; continue; }
    bool term = (c == '.') || (c == '!') || (c == '?');
    if (len == 3)
    {
      const unsigned char c1 = (unsigned char)t.utf8[i + 1], c2 = (unsigned char)t.utf8[i + 2];
      if (c == 0xE3 && c1 == 0x80 && c2 == 0x82) term = true;          /* 。 */
      if (c == 0xEF && c1 == 0xBC && (c2 == 0x81 || c2 == 0x9F)) term = true; /* ！ ？ */
      if (c == 0xE2 && c1 == 0x80 && c2 == 0xA6) term = true;          /* … */
    }
    memcpy(out + o, t.utf8 + i, len);
    o += len;
    i += len;
    if (term)
    {
      ended = true;
      /* 带上句末的后引号/后括号 */
      if (i + 3 <= end && (unsigned char)t.utf8[i] == 0xE2 &&
          (unsigned char)t.utf8[i + 1] == 0x80 &&
          ((unsigned char)t.utf8[i + 2] == 0x9D || (unsigned char)t.utf8[i + 2] == 0x99))
      {
        memcpy(out + o, t.utf8 + i, 3); o += 3; i += 3;
      }
      break;
    }
  }
  out[o] = '\0';
  return ended && o >= 6;
}

static void excerpt_save(const char *path, const char *text)
{
  if (!path || !text || !text[0]) return;
  if (!strcmp(s_excerpt_path, path) && !strcmp(s_excerpt, text)) return;
  strncpy(s_excerpt_path, path, sizeof(s_excerpt_path) - 1);
  s_excerpt_path[sizeof(s_excerpt_path) - 1] = '\0';
  strncpy(s_excerpt, text, sizeof(s_excerpt) - 1);
  s_excerpt[sizeof(s_excerpt) - 1] = '\0';
  char buf[384];
  int n = snprintf(buf, sizeof(buf), "%s\n%s\n", path, text);
  if (n <= 0) return;
  if (n > (int)sizeof(buf)) n = sizeof(buf);
  int fd = open("/excerpt.cfg", O_WRONLY | O_CREAT | O_TRUNC);
  if (fd >= 0) { write(fd, buf, n); close(fd); }
}

/* 极速模式有意使用黑白字形，保留其速度；其他模式保留灰阶抗锯齿。 */
bool reader_fast_bw()
{
  return screen_get_full_refresh_period() < 0 && !ui_settings().official_refresh;
}

/* 正文是否绘制灰阶抗锯齿边缘：极速黑白模式或用户关闭抗锯齿时为纯黑白。 */
bool reader_effective_aa(bool fast_bw)
{
  return !fast_bw && reading_settings_get_antialias() != 0;
}

int clampIndex(int value, int count)
{
  if (count <= 0) return 0;
  if (value < 0) return 0;
  if (value >= count) return count - 1;
  return value;
}

bool text_has_visible_content(const html_text_t &text, bool images_visible)
{
  if (images_visible)
  {
    for (size_t i = 0; i < text.count; ++i)
    {
      if (text.blocks[i].image >= 0) return true;
    }
  }
  if (!text.utf8) return false;
  for (size_t i = 0; i < text.len; ++i)
  {
    const unsigned char c = (unsigned char)text.utf8[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0) continue;
    return true;
  }
  return false;
}
}

struct ReaderSession::Impl
{
  struct DimsContext
  {
    size_t chapter;
    const html_text_t *text;
  };

  bool opened = false;
  bool suspended = false;
  bool layout_ready = false;
  char title_buf[256] = {0};

  /* 挂起期间保留：书路径与阅读位置，resume() 按它们重新打开。 */
  char path[256] = {0};
  size_t suspended_chapter = 0;
  size_t suspended_offset = 0;

  size_t chapter_count = 0;
  size_t navigation_count = SIZE_MAX;
  size_t chapter = 0;
  size_t page = 0;
  int page_count = 0;

  /* 大章节按分段流式加载：段基址、段内文本长度与“后面还有段”的标志。 */
  size_t part_base = 0;
  size_t part_text_len = 0;
  bool part_more = false;

  html_text_t text = {};
  EpdRect rect = {};
  int px = 28;
  DimsContext dims = {};

  /* 预画缓存：空闲时分段把下一页正文画进整屏缓冲，翻页命中时直接拷贝。
   * 排版/换章/换字体都会让 layout_gen 变化，旧缓存随之失效。 */
  uint32_t layout_gen = 0;
  uint8_t *page_cache = nullptr;
  bool cache_started = false;
  bool cache_ready = false;
  uint32_t cache_gen = 0;
  size_t cache_page = 0;
  bool cache_bw = false;
  book_layout_draw_cursor_t cache_cursor = {};

  /* 上一页整帧备份：离开一页时把屏幕上的整帧（含页脚/插图）存下，
   * 立刻回翻到上一页可直接恢复，不必重新排版绘制。 */
  uint8_t *prev_fb_cache = nullptr;
  bool prev_valid = false;
  bool prev_alloc_tried = false;
  size_t prev_page = 0;
  uint32_t prev_gen = 0;
  bool prev_bw = false;
  bool prev_aa = false;
  bool prev_immersive = false;

  /* 最近一次真正画进帧缓冲的是哪一页。 */
  bool shown_valid = false;
  size_t shown_page = 0;
  uint32_t shown_gen = 0;
  bool shown_bw = false;
  bool shown_aa = false;
  bool shown_immersive = false;

  void markShown(bool fast_bw, bool aa, bool immersive)
  {
    shown_valid = true;
    shown_page = page;
    shown_gen = layout_gen;
    shown_bw = fast_bw;
    shown_aa = aa;
    shown_immersive = immersive;
  }

  void forgetShown() { shown_valid = false; }

  void stashShown(uint8_t *fb)
  {
    if (!fb || !shown_valid) return;
    const bool fast_bw = reader_fast_bw();
    const bool aa = reader_effective_aa(fast_bw);
    const bool immersive = reading_settings_get_immersive() != 0;
    if (shown_gen != layout_gen || shown_bw != fast_bw || shown_aa != aa ||
        shown_immersive != immersive)
    {
      shown_valid = false;
      return;
    }
    /* 备份里正好是即将显示的页：保留它供回翻命中，不用当前页覆盖。 */
    if (prev_valid && prev_gen == layout_gen && prev_page == page &&
        prev_bw == fast_bw && prev_aa == aa && prev_immersive == immersive)
      return;
    if (shown_page == page) return;   /* 同一页重绘，无需备份 */
    if (!prev_fb_cache)
    {
      if (prev_alloc_tried) return;
      prev_alloc_tried = true;
      prev_fb_cache = (uint8_t *)epub_mem_malloc(kReaderFrameBytes);
      if (!prev_fb_cache)
      {
        rt_kprintf("[cache] prev alloc %u bytes failed\n", (unsigned)kReaderFrameBytes);
        return;
      }
    }
    memcpy(prev_fb_cache, fb, kReaderFrameBytes);
    prev_valid = true;
    prev_page = shown_page;
    prev_gen = shown_gen;
    prev_bw = shown_bw;
    prev_aa = shown_aa;
    prev_immersive = shown_immersive;
  }

  bool prevCacheMatches(size_t index) const
  {
    const bool fast_bw = reader_fast_bw();
    return prev_valid && prev_fb_cache && prev_gen == layout_gen && prev_page == index &&
           prev_bw == fast_bw && prev_aa == reader_effective_aa(fast_bw) &&
           prev_immersive == (reading_settings_get_immersive() != 0);
  }

  bool page_has_image(size_t index) const
  {
    return book_layout_page_image_count(index) > 0 || book_layout_page_image(index) >= 0;
  }

  void cacheReset()
  {
    cache_started = false;
    cache_ready = false;
    cache_cursor = {};
  }

  void releaseChapter()
  {
    book_layout_free();
    book_layout_set_runs(NULL, 0);
    book_layout_set_inline_images(NULL, 0);
    book_layout_set_image_dims(NULL, NULL);
    html_text_free(&text);
    text = {};
    layout_ready = false;
    page_count = 0;
    page = 0;
    part_base = 0;
    part_text_len = 0;
    part_more = false;
    cacheReset();
    prev_valid = false;
    shown_valid = false;
  }

  /* 发起对指定页的预绘；已就绪或该页有插图（需现解码）时不启动。 */
  bool prefetchBegin(size_t index)
  {
    const bool fast_bw = reader_fast_bw();
    if (cache_ready && cache_gen == layout_gen && cache_page == index && cache_bw == fast_bw)
      return false;
    cacheReset();
    if (page_has_image(index)) return false;
    if (!page_cache)
    {
      page_cache = (uint8_t *)epub_mem_malloc(kReaderFrameBytes);
      if (!page_cache)
      {
        rt_kprintf("[cache] alloc %u bytes failed\n", (unsigned)kReaderFrameBytes);
        return false;
      }
    }
    memset(page_cache, 0xFF, kReaderFrameBytes);
    cache_page = index;
    cache_gen = layout_gen;
    cache_bw = fast_bw;
    cache_cursor = {};
    cache_started = true;
    return true;
  }

  /* 分段推进预绘：每次调用最多画一行/列，直到 max_ms 用完或整页完成。 */
  int prefetchStep(int max_ms)
  {
    if (!opened || !layout_ready || page_count <= 0) return -1;
    const bool fast_bw = reader_fast_bw();
    if (cacheMatches(page + 1) && cache_bw == fast_bw) return 1;
    if (!cache_started || cache_ready || cache_page != page + 1 ||
        cache_gen != layout_gen || cache_bw != fast_bw)
    {
      if (page + 1 >= (size_t)page_count)
      {
        cacheReset();
        return -1;
      }
      prefetchBegin(page + 1);
    }
    if (!cache_started || cache_gen != layout_gen || cache_bw != reader_fast_bw())
    {
      cacheReset();
      return -1;
    }
    const rt_tick_t start = rt_tick_get_millisecond();
    for (;;)
    {
      ttf_set_antialias(reader_effective_aa(cache_bw));
      ttf_font_select(TTF_FONT_SLOT_SYSTEM);
      ttf_draw_set_runs(NULL, 0);
      const int r = book_layout_draw_slice(page_cache, cache_page, rect, px, &cache_cursor);
      ttf_set_antialias(true);
      if (r == 1)
      {
        cache_ready = true;
        cache_started = false;
        return 1;
      }
      if (r < 0)
      {
        cacheReset();
        return -1;
      }
      if ((int)(rt_tick_get_millisecond() - start) >= max_ms) return 0;
    }
  }

  bool cacheMatches(size_t index) const
  {
    return cache_ready && page_cache && cache_gen == layout_gen &&
           cache_page == index && cache_bw == reader_fast_bw();
  }

  void ensureNavigation()
  {
    if (navigation_count == SIZE_MAX)
      navigation_count = book_navigation_count();
  }

  void applyFontStyle()
  {
    const int bold = clampIndex(reading_settings_get_bold(), 3);
    static const int weights[3] = {400, 500, 650};
    static const int strokes[3] = {0, 4, 8};
    ttf_set_weight(weights[bold]);
    /* 粗调三档 + 细调 ±8 档（每档 1/16 像素），细调 0 时与原先一致。 */
    ttf_set_stroke_adjust_fine(strokes[bold] + reading_settings_get_stroke_fine());
    ttf_aa_tune_set_cover_gamma(reading_settings_get_edge_gamma());
    ttf_set_antialias(true);
  }

  bool selectFont()
  {
    const int font_index = reading_settings_get_font_index();
    const char *wanted = font_manager_get_path(font_index);
    if (!wanted) wanted = "";

    const char *active = ttf_font_path();
    const bool changed = !ttf_font_ready() ||
                         (wanted[0] ? strcmp(active, wanted) != 0
                                    : !ttf_font_path_is_builtin(active));

    if (changed)
    {
      esp_err_t err = wanted[0] ? ttf_font_open(wanted) : ttf_font_open_builtin();
      if (err != ESP_OK && wanted[0])
      {
        rt_kprintf("[reader] font open failed: %s, fallback to builtin\n", wanted);
        wanted = "";
        err = ttf_font_open_builtin();
      }
      if (err != ESP_OK) return false;
    }

    applyFontStyle();
    return true;
  }

  static bool image_dims_callback(void *context, int image, int *width, int *height)
  {
    DimsContext *ctx = (DimsContext *)context;
    const html_text_t *text = ctx ? ctx->text : NULL;
    if (!ctx || !text || !width || !height || image < 0 || (size_t)image >= text->image_count)
      return false;
    unsigned w = 0, h = 0;
    if (book_chapter_image_dimensions(ctx->chapter, text->images[image], &w, &h) != ESP_OK)
      return false;
    if (!w || !h || w > 8192 || h > 8192) return false;
    *width = (int)w;
    *height = (int)h;
    return true;
  }

  bool buildLayout(const html_text_t &candidate, size_t chapter_index)
  {
    const int margin = reading_settings_get_margin();
    const bool immersive = reading_settings_get_immersive() != 0;
    const int footer = immersive ? 0 : kReaderFooterHeight;
    rect.x = margin;
    rect.y = kReaderTopInset;
    rect.width = UiTheme::SCREEN_W - margin * 2;
    rect.height = kReaderSafeBottom - kReaderTopInset - footer;
    if (rect.width < 120) rect.width = 120;
    if (rect.height < 120) rect.height = 120;
    px = reading_settings_get_size();

    book_layout_set_spacing((unsigned)reading_settings_get_spacing() * 10u,
                            reading_settings_get_para());
    book_layout_set_typography(reading_settings_get_letter());
    book_layout_set_first_line_indent(2);
    book_layout_set_first_line_indent_adjust(0);
    book_layout_set_reader_spacing(true);
    book_layout_set_vertical_balance(true);
    book_layout_set_vertical_justify(false);
    book_layout_set_vertical(false);
    book_layout_set_reading_line((unsigned)reading_settings_get_reading_line());
    book_layout_set_reading_line_full(false);
    book_layout_set_reading_line_offset(0);
    book_layout_set_images_visible(reading_settings_get_book_images() != 0);
    book_layout_set_image_bleed_width(UiTheme::SCREEN_W);
    dims.chapter = chapter_index;
    dims.text = &candidate;
    book_layout_set_chapter_lead(0, 0);
    book_layout_set_chapter_lead_width(0);

    book_layout_stage_params_t params = {};
    params.utf8 = candidate.utf8;
    params.len = candidate.len;
    params.blocks = candidate.blocks;
    params.block_count = candidate.count;
    params.runs = candidate.runs;
    params.run_count = candidate.run_count;
    params.inline_notes = candidate.notes;
    params.inline_note_count = candidate.note_count;
    params.dims_fn = &Impl::image_dims_callback;
    params.dims_ctx = &dims;
    params.rect = rect;
    params.px = px;

    ttf_font_select(TTF_FONT_SLOT_SYSTEM);
    ttf_draw_set_runs(NULL, 0);
    book_layout_stage_t *stage = book_layout_stage_begin(&params);
    if (!stage) return false;
    if (book_layout_stage_step(stage, UINT_MAX) != 1)
    {
      book_layout_stage_free(stage);
      return false;
    }
    const size_t pages = book_layout_stage_page_count(stage);
    if (!book_layout_stage_commit(stage, &dims))
    {
      book_layout_stage_free(stage);
      return false;
    }
    layout_ready = true;
    page_count = pages > 0 ? (int)pages : 1;
    page = (size_t)clampIndex((int)page, page_count);
    ++layout_gen;          /* 排版变了：旧缓存失效 */
    cacheReset();
    return true;
  }

  /*
   * 加载一章的一个分段并排版。
   *   part_offset        段内正文偏移；0 表示从章首开始
   *   last_page          直接落到该分段最后一页（跨章后退用）
   *   anchor/source_offset  目录锚点定位，命中后覆盖 part_offset
   * 返回 false 时旧章状态保持不变，调用方可以安全回退。
   */
  bool activateChapter(size_t target, int target_page, bool allow_blank,
                       const char *anchor = NULL, size_t source_offset = SIZE_MAX,
                       bool has_target = false, size_t part_offset = 0, bool last_page = false)
  {
    if (target >= chapter_count) return false;
    html_text_t next = {};
    size_t text_offset = 0;
    esp_err_t err = book_chapter_load_part(target, part_offset, last_page, anchor, source_offset,
                                           &text_offset, &next);
    if (err != ESP_OK)
    {
      html_text_free(&next);
      return false;
    }
    if (!allow_blank && !text_has_visible_content(next, reading_settings_get_book_images() != 0))
    {
      html_text_free(&next);
      return false;
    }

    /* EPUB 解析可能把书内字体装进 1..3 号槽；槽初始化会把字重还原成默认值。 */
    applyFontStyle();

    if (!buildLayout(next, target))
    {
      html_text_free(&next);
      return false;
    }

    part_base = next.part_base;
    part_more = next.part_more;
    part_text_len = next.len;

    html_text_free(&text);
    text = next;
    chapter = target;
    dims.chapter = target;
    dims.text = &text;

    if (has_target || part_offset > 0)
      page = book_layout_page_for_offset(text_offset);
    else if (last_page)
      page = (size_t)(page_count > 0 ? page_count - 1 : 0);
    else
      page = (size_t)clampIndex(target_page, page_count);
    if (page >= (size_t)page_count) page = (size_t)(page_count > 0 ? page_count - 1 : 0);
    return true;
  }

  void drawFooter(Renderer *renderer, unsigned char *framebuffer, bool immersive, int progress)
  {
    if (immersive || page_count <= 0) return;
    /* 仅占用原来预留的 40px 页脚，不改变正文分页与用户进度。 */
    const int margin = 32;
    renderer->fill_rect(margin, kReaderSafeBottom - kReaderFooterHeight,
                        UiTheme::SCREEN_W - 2 * margin, Kk::HAIR, Kk::INK);
    char label[48];
    if (part_base > 0 || part_more)
      snprintf(label, sizeof(label), "%d/%d · 续", (int)page + 1, page_count);
    else
      snprintf(label, sizeof(label), "%d/%d", (int)page + 1, page_count);
    char pct[24];
    snprintf(pct, sizeof(pct), "%d%%", progress);
    ttf_font_select(TTF_FONT_SLOT_SYSTEM);
    ttf_draw_set_runs(NULL, 0);
    const int baseline = kReaderSafeBottom - 6;
    ttf_draw_text_px(framebuffer, margin, baseline, kReaderFooterPx,
                     label, EPD_DRAW_ALIGN_LEFT, 0, 15);
    ttf_draw_text_px(framebuffer, UiTheme::SCREEN_W - margin, baseline, kReaderFooterPx,
                     pct, EPD_DRAW_ALIGN_RIGHT, 0, 15);
  }

  void drawImage(Renderer *renderer, int image, int left, int top, int width, int height)
  {
    if (!renderer || image < 0 || (size_t)image >= text.image_count || width <= 0 || height <= 0)
      return;
    uint8_t *data = NULL;
    size_t size = 0;
    bool png = false;
    if (book_chapter_image(chapter, text.images[image], &data, &size, &png) == ESP_OK && data)
    {
      const bool jpeg = size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF;
      if (png || jpeg)
        renderer->draw_image(text.images[image], data, size, left, top, width, height);
      else
        renderer->draw_rect(left, top, width, height, 0);
      epub_mem_free(data);
    }
    else
    {
      renderer->draw_rect(left, top, width, height, 0);
    }
  }

  void renderImages(Renderer *renderer, size_t page_index)
  {
    const EpdRect band = book_layout_image_rect();
    const int count = book_layout_page_image_count(page_index);
    for (int i = 0; i < count; ++i)
    {
      int image = -1, raw_x = -1, y = 0, width = 0, height = 0;
      if (!book_layout_page_image_rect(page_index, i, &image, &raw_x, &y, &width, &height))
        continue;
      if (!reading_settings_get_book_images()) continue;
      const int left = raw_x >= 0 ? raw_x : band.x + (band.width - width) / 2;
      const int top = band.y + y;
      drawImage(renderer, image, left, top, width, height);
    }

    if (count == 0 && reading_settings_get_book_images())
    {
      const int image = book_layout_page_image(page_index);
      if (image >= 0) drawImage(renderer, image, band.x, band.y, band.width, band.height);
    }
  }
};

ReaderSession::ReaderSession() : m_impl(new Impl()) {}

ReaderSession::~ReaderSession()
{
  close();
  delete m_impl;
  m_impl = nullptr;
}

bool ReaderSession::isOpen() const
{
  return m_impl && m_impl->opened;
}

bool ReaderSession::isSuspended() const
{
  return m_impl && m_impl->suspended;
}

bool ReaderSession::openAt(const char *path, int chapter, size_t chapter_offset)
{
  close();
  if (!path || !path[0]) return false;
  snprintf(m_impl->path, sizeof(m_impl->path), "%s", path);

  ttf_font_slots_init();
  /* 同一字体下保留字形位图缓存（换书不用整页重光栅化）；书内嵌字体
   * 或换字体/字号时由 ttf_font 自己的预算与缓存失效逻辑处理。 */

  const rt_tick_t t_book = rt_tick_get_millisecond();
  if (book_open(path) != ESP_OK)
  {
    rt_kprintf("[reader] book_open failed: %s\n", path);
    return false;
  }
  const rt_tick_t t_book_done = rt_tick_get_millisecond();
  book_set_embedded_fonts(true);

  m_impl->opened = true;
  m_impl->suspended = false;
  m_impl->chapter_count = book_chapter_count();
  m_impl->navigation_count = SIZE_MAX;
  m_impl->layout_ready = false;
  m_impl->page_count = 0;

  if (m_impl->chapter_count == 0 || !m_impl->selectFont())
  {
    close();
    return false;
  }
  const rt_tick_t t_font_done = rt_tick_get_millisecond();

  const int target_chapter = clampIndex(chapter, (int)m_impl->chapter_count);
  const rt_tick_t t_ch = rt_tick_get_millisecond();
  if (!m_impl->activateChapter((size_t)target_chapter, 0, true, NULL, SIZE_MAX, false,
                               chapter_offset))
  {
    close();
    return false;
  }
  const rt_tick_t t_end = rt_tick_get_millisecond();
  rt_kprintf("[open] book=%u ms font=%u ms chapter+layout=%u ms total=%u ms\n",
             (unsigned)(t_book_done - t_book), (unsigned)(t_font_done - t_book_done),
             (unsigned)(t_end - t_ch), (unsigned)(t_end - t_book));
  return true;
}

bool ReaderSession::open(const char *path, int chapter, int page)
{
  if (!openAt(path, chapter, 0)) return false;
  m_impl->page = (size_t)clampIndex(page, m_impl->page_count);
  return true;
}

void ReaderSession::close()
{
  if (!m_impl) return;
  m_impl->releaseChapter();
  ttf_draw_set_runs(NULL, 0);
  ttf_font_select(TTF_FONT_SLOT_SYSTEM);
  if (m_impl->opened)
  {
    ttf_font_close_embedded();
    book_close();
  }
  /* 系统字库槽留给下一次开书复用（避免每次 200ms 重新打开与整页重光栅化）；
   * U 盘模式/深睡前的 ui_reader_quiesce() 会显式 ttf_font_unload() 释放句柄。 */
  m_impl->opened = false;
  if (m_impl->page_cache)
  {
    epub_mem_free(m_impl->page_cache);
    m_impl->page_cache = nullptr;
  }
  if (m_impl->prev_fb_cache)
  {
    epub_mem_free(m_impl->prev_fb_cache);
    m_impl->prev_fb_cache = nullptr;
  }
  m_impl->prev_valid = false;
  m_impl->prev_alloc_tried = false;
  m_impl->shown_valid = false;
  m_impl->cacheReset();
  m_impl->opened = false;
  m_impl->suspended = false;
  m_impl->chapter_count = 0;
  m_impl->navigation_count = SIZE_MAX;
  m_impl->chapter = 0;
  m_impl->page = 0;
  m_impl->path[0] = 0;
}

void ReaderSession::suspend()
{
  if (!m_impl || !m_impl->opened || m_impl->suspended) return;
  m_impl->suspended_chapter = m_impl->chapter;
  m_impl->suspended_offset = chapterOffset();

  char path[256];
  snprintf(path, sizeof(path), "%s", m_impl->path);
  close();
  /* 挂起用于 U 盘模式/深睡前：这里必须把系统字库的文件句柄与缓存也还回去。 */
  ttf_font_close_embedded();
  ttf_font_unload();
  /* close() 会清空路径；挂起状态要保留它以便 resume() 重新打开。 */
  snprintf(m_impl->path, sizeof(m_impl->path), "%s", path);
  m_impl->suspended = true;
}

bool ReaderSession::resume()
{
  if (!m_impl || !m_impl->suspended || !m_impl->path[0]) return false;
  char path[256];
  snprintf(path, sizeof(path), "%s", m_impl->path);
  const size_t chapter = m_impl->suspended_chapter;
  const size_t offset = m_impl->suspended_offset;
  const bool ok = openAt(path, (int)chapter, offset);
  m_impl->suspended = !ok;
  return ok;
}

int ReaderSession::chapterCount() const
{
  return m_impl ? (int)m_impl->chapter_count : 0;
}

int ReaderSession::chapter() const
{
  return m_impl ? (int)m_impl->chapter : 0;
}

int ReaderSession::page() const
{
  return m_impl ? (int)m_impl->page : 0;
}

int ReaderSession::pageCount() const
{
  return m_impl ? m_impl->page_count : 0;
}

size_t ReaderSession::partOffset() const
{
  if (!isOpen() || !m_impl->layout_ready || m_impl->page_count <= 0) return 0;
  return book_layout_page_start_offset(m_impl->page);
}

size_t ReaderSession::chapterOffset() const
{
  if (!isOpen() || !m_impl->layout_ready || m_impl->page_count <= 0) return 0;
  return m_impl->part_base + book_layout_page_start_offset(m_impl->page);
}

bool ReaderSession::chapterIsWindowed() const
{
  return m_impl && (m_impl->part_base > 0 || m_impl->part_more);
}

int ReaderSession::bookProgressPct() const
{
  if (!isOpen() || m_impl->chapter_count == 0) return 0;
  const size_t total = book_total_bytes();
  if (!total) return 0;
  const size_t chapter = m_impl->chapter;
  const size_t base = book_chapter_byte_offset(chapter);
  size_t next = chapter + 1 < m_impl->chapter_count ? book_chapter_byte_offset(chapter + 1) : total;
  if (next < base) next = base;
  /* 章内偏移是规范化正文，章节跨度是原始 HTML/源文件字节，单位不同；
   * 章内只按比例折算并夹在章内，跨章的累计值是精确的。 */
  size_t within = chapterOffset();
  if (within > next - base) within = next - base;
  const size_t done = base + within;
  const int pct = (int)((uint64_t)done * 100u / (uint64_t)total);
  return pct < 0 ? 0 : (pct > 100 ? 100 : pct);
}

bool ReaderSession::next()
{
  if (!isOpen() || !m_impl->layout_ready) return false;
  if ((int)m_impl->page + 1 < m_impl->page_count)
  {
    ++m_impl->page;
    return true;
  }
  /* 先续读本章的下一分段，再跨章。 */
  if (m_impl->part_more)
  {
    const size_t next_part = m_impl->part_base + m_impl->part_text_len + 1;
    if (m_impl->activateChapter(m_impl->chapter, 0, false, NULL, SIZE_MAX, false, next_part))
      return true;
  }
  for (size_t candidate = m_impl->chapter + 1; candidate < m_impl->chapter_count; ++candidate)
  {
    if (m_impl->activateChapter(candidate, 0, false)) return true;
  }
  return false;
}

bool ReaderSession::prev()
{
  if (!isOpen() || !m_impl->layout_ready) return false;
  if (m_impl->page > 0)
  {
    --m_impl->page;
    return true;
  }
  /* 先回到本章的前一分段末尾，再跨章。 */
  if (m_impl->part_base > 0)
  {
    const size_t previous_part = m_impl->part_base - 1;
    /* last_page 必须为 false：引擎的 last 表示“落到整章最后一页”，
     * 传 true 会一路推进到章末分段。上一分段的末尾靠偏移 part_base-1 命中。 */
    if (m_impl->activateChapter(m_impl->chapter, 0, false, NULL, SIZE_MAX, false, previous_part,
                                false))
      return true;
  }
  for (size_t candidate = m_impl->chapter; candidate > 0; --candidate)
  {
    if (m_impl->activateChapter(candidate - 1, 0, false, NULL, SIZE_MAX, false, 0, true))
      return true;
  }
  return false;
}

bool ReaderSession::goToChapter(int chapter, int page)
{
  if (!isOpen() || m_impl->chapter_count == 0) return false;
  const int target = clampIndex(chapter, (int)m_impl->chapter_count);
  if ((size_t)target == m_impl->chapter && m_impl->layout_ready)
  {
    return goToPage(page);
  }
  return m_impl->activateChapter((size_t)target, page, true);
}

bool ReaderSession::goToChapterOffset(int chapter, size_t offset)
{
  if (!isOpen() || m_impl->chapter_count == 0) return false;
  const int target = clampIndex(chapter, (int)m_impl->chapter_count);
  return m_impl->activateChapter((size_t)target, 0, true, NULL, SIZE_MAX, false, offset);
}

bool ReaderSession::goToPage(int page)
{
  if (!isOpen() || !m_impl->layout_ready || m_impl->page_count <= 0) return false;
  const size_t target = (size_t)clampIndex(page, m_impl->page_count);
  if (target == m_impl->page) return false;
  m_impl->page = target;
  return true;
}

bool ReaderSession::refreshLayout(size_t part_offset)
{
  if (!isOpen()) return false;
  if (!m_impl->text.utf8 && m_impl->text.len != 0) return false;
  if (!m_impl->selectFont())
  {
    rt_kprintf("[reader] layout font refresh failed\n");
    return false;
  }
  if (!m_impl->buildLayout(m_impl->text, m_impl->chapter))
  {
    rt_kprintf("[reader] relayout failed at chapter %d\n", (int)m_impl->chapter);
    return false;
  }
  m_impl->dims.chapter = m_impl->chapter;
  m_impl->dims.text = &m_impl->text;
  if (m_impl->page_count > 0)
  {
    m_impl->page = book_layout_page_for_offset(part_offset);
    if (m_impl->page >= (size_t)m_impl->page_count)
      m_impl->page = (size_t)(m_impl->page_count - 1);
  }
  return true;
}

bool ReaderSession::currentPageHasImage() const
{
  if (!isOpen() || !m_impl->layout_ready || m_impl->page_count <= 0) return false;
  return book_layout_page_image_count(m_impl->page) > 0 ||
         book_layout_page_image(m_impl->page) >= 0;
}

int ReaderSession::navigationCount() const
{
  if (!m_impl) return 0;
  m_impl->ensureNavigation();
  return (int)m_impl->navigation_count;
}

int ReaderSession::navigationChapter(int position) const
{
  if (!isOpen() || position < 0) return -1;
  m_impl->ensureNavigation();
  if ((size_t)position >= m_impl->navigation_count) return -1;
  const size_t chapter = book_navigation_chapter((size_t)position);
  if (chapter >= m_impl->chapter_count) return -1;
  return (int)chapter;
}

int ReaderSession::navigationLevel(int position) const
{
  if (!isOpen() || position < 0) return 0;
  m_impl->ensureNavigation();
  if ((size_t)position >= m_impl->navigation_count) return 0;
  const size_t volumes = book_navigation_volume_count();
  if (!volumes) return 0;
  const size_t pos = (size_t)position;
  for (size_t i = 0; i < volumes; ++i)
  {
    book_volume_t volume = {};
    if (!book_navigation_volume(i, &volume)) continue;
    if (pos < volume.begin || pos >= volume.end) continue;
    /* 有明确卷名的卷以卷首为 0 级、后续章为 1 级；卷前内容保持平铺。 */
    if (volume.title != SIZE_MAX && pos > volume.begin) return 1;
    return 0;
  }
  return 0;
}

const char *ReaderSession::navigationTitle(int position)
{
  if (!isOpen() || position < 0) return "";
  m_impl->ensureNavigation();
  if ((size_t)position >= m_impl->navigation_count) return "";
  m_impl->title_buf[0] = 0;
  if (book_navigation_title((size_t)position, m_impl->title_buf, sizeof(m_impl->title_buf)) != ESP_OK)
  {
    const int chapter = navigationChapter(position);
    if (chapter >= 0)
      (void)book_chapter_title((size_t)chapter, m_impl->title_buf, sizeof(m_impl->title_buf));
  }
  return m_impl->title_buf;
}

bool ReaderSession::goToNavigation(int position)
{
  if (!isOpen() || position < 0) return false;
  m_impl->ensureNavigation();
  if ((size_t)position >= m_impl->navigation_count) return false;
  const size_t chapter = book_navigation_chapter((size_t)position);
  if (chapter >= m_impl->chapter_count) return false;
  char anchor_copy[128] = {0};
  const char *anchor = book_navigation_anchor((size_t)position);
  if (anchor && anchor[0])
  {
    snprintf(anchor_copy, sizeof(anchor_copy), "%s", anchor);
    anchor = anchor_copy;
  }
  else
  {
    anchor = NULL;
  }
  const size_t source_offset = book_navigation_source_offset((size_t)position);
  return m_impl->activateChapter(chapter, 0, true, anchor, source_offset, true);
}

void ReaderSession::render(Renderer *renderer, unsigned char *framebuffer)
{
  if (!isOpen() || !m_impl->layout_ready || !renderer || !framebuffer || m_impl->page_count <= 0)
    return;

  /* 从当前显示页第一段提取一句书摘，供书架“继续阅读”卡片使用 */
  {
    const html_text_t &t = m_impl->text;
    size_t page_start = book_layout_page_start_offset(m_impl->page);
    int pick = -1, first_body = -1;
    for (size_t i = 0; i < t.count; i++)
    {
      const blk_t &b = t.blocks[i];
      if (b.image >= 0 || b.heading || b.auxiliary || b.volume_start || b.len < 12) continue;
      if (first_body < 0) first_body = (int)i;
      if (pick < 0 && (page_start >= b.offset && page_start < b.offset + b.len))
        pick = (int)i;
      if (pick < 0 && b.offset >= page_start) pick = (int)i;
    }
    if (t.utf8 && (pick >= 0 || first_body >= 0))
    {
      char ex[200] = {0};
      /* 优先取当前页所在段落的第一句完整句子；失败则退回本章第一段第一句 */
      bool ok = pick >= 0 && excerpt_from_block(t, t.blocks[pick], ex, sizeof(ex));
      if (!ok && first_body >= 0) ok = excerpt_from_block(t, t.blocks[first_body], ex, sizeof(ex));
      if (ok) excerpt_save(m_impl->path, ex);
    }
  }

  const bool immersive = reading_settings_get_immersive() != 0;
  const bool fast_bw = reader_fast_bw();
  const bool antialias = reader_effective_aa(fast_bw);
  ttf_set_antialias(antialias);
  /* book2 直接写帧缓冲，不经过 Renderer::draw_pixel 的灰阶检测。
   * 明确声明灰阶，确保小字、稀疏页面也走 GL16，而非被驱动量化成黑白。 */
  if (antialias) renderer->needs_gray(0x88);
  ttf_font_select(TTF_FONT_SLOT_SYSTEM);
  ttf_draw_set_runs(NULL, 0);
  const rt_tick_t t0 = rt_tick_get_millisecond();
  book_layout_draw_page(framebuffer, m_impl->page, m_impl->rect, m_impl->px);
  const rt_tick_t draw_ms = rt_tick_get_millisecond() - t0;
  if (draw_ms > 20) rt_kprintf("[cache] miss draw %u ms\n", (unsigned)draw_ms);

  /* 图像解码器通过 Renderer::draw_pixel 绘制，会叠加 Renderer 自己的边距；
   * 这里使用绝对屏幕坐标，临时把边距清零，绘制完由 PageReader 恢复。 */
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  m_impl->renderImages(renderer, m_impl->page);
  m_impl->drawFooter(renderer, framebuffer, immersive, bookProgressPct());
  ttf_set_antialias(true);
  m_impl->markShown(fast_bw, antialias, immersive);
}

int ReaderSession::prefetchStep(int max_ms)
{
  if (!isOpen() || !m_impl->layout_ready) return -1;
  return m_impl->prefetchStep(max_ms);
}

void ReaderSession::stashShown(unsigned char *framebuffer)
{
  if (isOpen()) m_impl->stashShown(framebuffer);
}

void ReaderSession::forgetShown()
{
  if (m_impl) m_impl->forgetShown();
}

bool ReaderSession::renderCached(Renderer *renderer, unsigned char *framebuffer)
{
  if (!isOpen() || !m_impl->layout_ready || !renderer || !framebuffer) return false;
  const bool fast_bw = reader_fast_bw();
  const bool antialias = reader_effective_aa(fast_bw);
  const bool immersive = reading_settings_get_immersive() != 0;
  const rt_tick_t t0 = rt_tick_get_millisecond();

  /* 上一页整帧备份（已含页脚）：回翻上一页时直接恢复。 */
  if (!m_impl->cacheMatches(m_impl->page) && m_impl->prevCacheMatches(m_impl->page))
  {
    memcpy(framebuffer, m_impl->prev_fb_cache, kReaderFrameBytes);
    if (antialias) renderer->needs_gray(0x88);
    m_impl->markShown(fast_bw, antialias, immersive);
    rt_kprintf("[cache] prev hit draw %u ms\n", (unsigned)(rt_tick_get_millisecond() - t0));
    return true;
  }
  if (!m_impl->cacheMatches(m_impl->page)) return false;

  memcpy(framebuffer, m_impl->page_cache, kReaderFrameBytes);
  /* 与 render() 保持一致：声明灰阶、页脚用同一种抗锯齿状态、边距清零。 */
  if (antialias) renderer->needs_gray(0x88);
  ttf_set_antialias(antialias);
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  m_impl->drawFooter(renderer, framebuffer, immersive, bookProgressPct());
  ttf_set_antialias(true);
  m_impl->markShown(fast_bw, antialias, immersive);
  rt_kprintf("[cache] hit draw %u ms\n", (unsigned)(rt_tick_get_millisecond() - t0));
  return true;
}

void ReaderSession::debugDumpText(size_t bytes)
{
  if (!isOpen() || !m_impl->text.utf8 || !m_impl->layout_ready)
  {
    rt_kprintf("dumptext: no text\n");
    return;
  }
  size_t off = book_layout_page_start_offset(m_impl->page);
  if (off > m_impl->text.len) off = m_impl->text.len;
  debugDumpAll(off, bytes);
}

void ReaderSession::debugDumpAll(size_t start, size_t bytes)
{
  if (!isOpen() || !m_impl->text.utf8)
  {
    rt_kprintf("dumptext: no text\n");
    return;
  }
  size_t off = start;
  if (off > m_impl->text.len) off = m_impl->text.len;
  size_t n = m_impl->text.len - off;
  if (n > bytes) n = bytes;
  rt_kprintf("DUMPTEXT chapter=%d page=%d part_base=%u text_len=%u off=%u len=%u\n", (int)m_impl->chapter,
             (int)m_impl->page, (unsigned)m_impl->part_base, (unsigned)m_impl->text.len,
             (unsigned)off, (unsigned)n);
  for (size_t i = 0; i < n; i += 32)
  {
    char line[96];
    int k = rt_snprintf(line, sizeof(line), "DT%04X:", (unsigned)i);
    const size_t end = (i + 32 < n) ? i + 32 : n;
    for (size_t j = i; j < end; j++)
      k += rt_snprintf(line + k, sizeof(line) - k, "%02X", (unsigned char)m_impl->text.utf8[off + j]);
    rt_kprintf("%s\n", line);
  }
  rt_kprintf("DUMPTEXT END\n");
}

const char *ui_book_excerpt_for(const char *path)
{
  if (!path || !path[0]) return "";
  if (!strcmp(s_excerpt_path, path) && s_excerpt[0]) return s_excerpt;
  int fd = open("/excerpt.cfg", O_RDONLY);
  if (fd < 0) return "";
  char buf[384] = {0};
  int n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0) return "";
  buf[n] = '\0';
  char *nl = strchr(buf, '\n');
  if (!nl) return "";
  *nl = '\0';
  if (strcmp(buf, path) != 0) return "";
  char *txt = nl + 1;
  char *e = strchr(txt, '\n');
  if (e) *e = '\0';
  strncpy(s_excerpt_path, buf, sizeof(s_excerpt_path) - 1);
  s_excerpt_path[sizeof(s_excerpt_path) - 1] = '\0';
  strncpy(s_excerpt, txt, sizeof(s_excerpt) - 1);
  s_excerpt[sizeof(s_excerpt) - 1] = '\0';
  return s_excerpt;
}
