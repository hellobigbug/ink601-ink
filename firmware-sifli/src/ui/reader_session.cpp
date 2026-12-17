#include "reader_session.h"

#include <limits.h>
#include <rtthread.h>
#include <stdio.h>
#include <string.h>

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
const int kReaderSafeBottom = 975;
const int kReaderFooterHeight = 40;
const int kReaderFooterPx = 18;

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
    ttf_set_stroke_adjust_fine(strokes[bold]);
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
    book_layout_set_reading_line(0);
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
    const int baseline = UiTheme::SCREEN_H - 55;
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
  (void)ttf_font_cache_clear_all();

  if (book_open(path) != ESP_OK)
  {
    rt_kprintf("[reader] book_open failed: %s\n", path);
    return false;
  }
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

  const int target_chapter = clampIndex(chapter, (int)m_impl->chapter_count);
  if (!m_impl->activateChapter((size_t)target_chapter, 0, true, NULL, SIZE_MAX, false,
                               chapter_offset))
  {
    close();
    return false;
  }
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
  /* 释放系统槽占用的字体文件句柄和 PSRAM 映射。 */
  ttf_font_unload();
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

  const bool immersive = reading_settings_get_immersive() != 0;
  /* 极速模式有意使用黑白字形，保留其速度；其他模式保留灰阶抗锯齿。 */
  const bool fast_bw = screen_get_full_refresh_period() < 0 && !ui_settings().official_refresh;
  ttf_set_antialias(!fast_bw);
  /* book2 直接写帧缓冲，不经过 Renderer::draw_pixel 的灰阶检测。
   * 明确声明灰阶，确保小字、稀疏页面也走 GL16，而非被驱动量化成黑白。 */
  if (!fast_bw) renderer->needs_gray(0x88);
  ttf_font_select(TTF_FONT_SLOT_SYSTEM);
  ttf_draw_set_runs(NULL, 0);
  book_layout_draw_page(framebuffer, m_impl->page, m_impl->rect, m_impl->px);

  /* 图像解码器通过 Renderer::draw_pixel 绘制，会叠加 Renderer 自己的边距；
   * 这里使用绝对屏幕坐标，临时把边距清零，绘制完由 PageReader 恢复。 */
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  m_impl->renderImages(renderer, m_impl->page);
  m_impl->drawFooter(renderer, framebuffer, immersive, bookProgressPct());
  ttf_set_antialias(true);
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
