#include "reader_session.h"

#include <limits.h>
#include <stdint.h>
#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <dfs_posix.h>

#include "reading_settings.h"
#include "page_nand_cache.h"
#include "image_nand_cache.h"
#include "ui_refresh.h"
#include "font_manager.h"
#include "ui_core.h"
#include "ui_settings.h"
#include "ui_gpu.h"
#include "epub_screen.h"
#include "Renderer/Renderer.h"
#include "Renderer/ImageHelper.h"
#include "Renderer/ImageStream.h"
#include "kk_ui.h"
#include "book_progress.h"
#include "fs_guard.h"

#include <epd_driver.h>

extern "C" {
#include "book_source.h"
#include "book_layout.h"
#include "book_font_size.h"
#include "ttf_font.h"
#include "esp_heap_caps.h"
#include "esp_err.h"
#include "epub_mem.h"
}

extern "C" void page_album_photo_cal_snapshot(uint8_t sel[256], uint8_t calb[16],
                                              uint8_t gam[256], int *has_cal);
extern "C" uint32_t page_album_photo_cal_gen(void);


namespace
{
const int kReaderTopInset = 24;
const int kReaderSafeBottom = 1008;
const int kReaderFooterHeight = 40;
const int kReaderFooterPx = 20;
/* 原生 4bpp 帧缓冲大小（与 EpdiyFrameBufferRenderer::clear_screen 一致） */
const size_t kReaderFrameBytes = (size_t)UiTheme::SCREEN_W * UiTheme::SCREEN_H / 2;

/* 跨章预热开关：默认开。msh 上用 warm 0/1 做真机 A/B。 */
static int s_warm_enabled = 1;
static char s_excerpt[160] = {0};
static char s_excerpt_path[160] = {0};
static bool s_excerpt_pending = false;
static int s_excerpt_chapter = -1;   /* 书摘已经取过首句的章节 */

/* 单张插图进缓存的字节上限：整页图约 388KB，超过就不缓存（照旧直接画）。 */
const size_t kImageCacheMaxBytes = 512u * 1024u;

/* 插图抖动的模式（msh: imgdither 0|1|2）。
 *
 * 0 = 标定选级 + 误差扩散（现状）。按 16 级实测亮度选级并把误差带到邻像素。
 * 1 = 标定选级，不做误差扩散。选级规则一样，但不把误差扩散出去。
 * 2 = 均匀量化（gpu_gamma(color) >> 4），不标定也不抖动。
 *
 * 现状下插图整体偏黑：实测表暗端三级挤在 0/2/24，中间调被压到低级别。
 * 到底哪一种最接近原图只能在机器上比，所以留这个开关，默认保持现状。 */
static int s_img_dither = 0;

/* 带抖动插图的页用哪条刷新路径（msh: imgrefresh 0|1|2）。
 *
 * 实测（graydiag / graydiagd 两张对照图）出来的结论：
 *   全刷 GC16 的 16 级是可用渐变，第 0~2 级落在亮度 86~101，第 3 级往上逐步变亮。
 *   差分 GL16 的第 1~4 级是废的：第 1 级跑到 166，第 2 级 208，第 3、4 级直接是纸白，
 *   然后第 5 级又掉回 145，比第 4 级暗 86。第 6~15 级两条路径差值都在 10 以内。
 *
 * 插图 81% 的像素落在第 1~3 级，走差分路径时整幅被推到浅灰到白——这就是"插图发浅"。
 * 标定表改不出来，差分波形推不动暗端。所以带灰阶插图的页必须整屏重新驱动。
 *
 * 0 = 现状，走 GL16 差分
 * 1 = 隐形全刷（reinforce，不黑闪），默认
 * 2 = GC16 全刷（会黑闪，但驱动最足）
 * 文字页不受影响。 */
/* Default 0 since 2026-12-23: the second full refresh of an illustration page made the
 * text look smeared on the device, while the first (GL16 differential) refresh of the same
 * page looked right for both text and image. No second refresh unless asked for. */
static int s_img_refresh = 0;

static void request_image_refresh(bool has_gray)
{
  if (!has_gray) return;
  if (s_img_refresh == 1) ui_refresh_request(UI_REFRESH_REINFORCE);
  else if (s_img_refresh == 2) ui_refresh_request(UI_REFRESH_CLEAN);
}

/* 插图解码缓存的“接收器”：解码器把像素按 UI 坐标推过来，这里存成 4bpp
 * （行内 2 像素/字节，偶数 x 在低半字节，行尾补齐），命中缓存时整块回写帧缓冲。
 * 灰阶校正直接用 UiGpuCapture::gpu_gamma，与 EpdiyFrameBufferRenderer::draw_pixel 是同一套。 */
class ReaderImageCapture : public Renderer
{
public:
  ReaderImageCapture(uint8_t *bits, int width, int height)
      : m_bits(bits), m_width(width), m_height(height),
        m_stride((width + 1) / 2), m_gray(false), m_touched(false), m_failed(false)
  {
    /* 插图以前直接把解码灰阶量化成 16 级：既没有抖动（渐变出硬色带），
     * 也没考虑面板的实际响应——按实测第 6 级的亮度是感知域 192，源图 128 灰
     * 被映射到第 6 级，整幅图的中间调都偏了，暗部全挤在 0~4 级。
     * 这里改成和照片同一套标定选级 + 误差扩散。
     * 误差缓冲分配不出来就退回原来的直接量化，不影响出图。 */
    page_album_photo_cal_snapshot(m_sel, m_calb, m_gam, &m_has_cal);
    if (m_has_cal)
    {
      m_err = (int *)epub_mem_malloc(sizeof(int) * 2 * (size_t)(width + 4));
      if (m_err)
      {
        m_cur = m_err;
        m_next = m_err + (width + 4);
        memset(m_err, 0, sizeof(int) * 2 * (size_t)(width + 4));
      }
    }
  }

  ~ReaderImageCapture()
  {
    if (m_err) epub_mem_free(m_err);
  }

  void draw_pixel(int x, int y, uint8_t color) override
  {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height) return;
    uint8_t v;
    if (s_img_dither == 2)
    {
      /* 均匀量化：不看实测表，直接按屏幕伽马取 16 级。 */
      v = (uint8_t)(UiGpuCapture::gpu_gamma(color) >> 4);
    }
    else if (s_img_dither == 1 && m_has_cal)
    {
      /* 标定选级但不做误差扩散：选最接近的一级，误差不带出去。 */
      int g = (int)m_gam[color];
      if (g < 0) g = 0;
      if (g > 255) g = 255;
      v = m_sel[g];
    }
    else if (m_err)
    {
      /* 解码器按行、从左到右送像素：换行时滚动误差缓冲，蛇形扫描。 */
      if (y != m_row)
      {
        if (y == m_row + 1) { int *t = m_cur; m_cur = m_next; m_next = t; }
        else m_cur = m_err;
        memset(m_next, 0, sizeof(int) * (size_t)(m_width + 4));
        m_row = y;
      }
      const int dir = (y & 1) ? -1 : 1;
      const int xi = x + 2;
      int g = (int)m_gam[color] + m_cur[xi] / 16;
      if (g < 0) g = 0;
      if (g > 255) g = 255;
      int k = m_sel[g];
      if (k < g_gray_level_floor) k = g_gray_level_floor;   /* 面板第 5 级有回跳，见 ui_core.h */
      /* Illustration pages are refreshed with the GL16 differential waveform (a full refresh
      * smeared the text). On that waveform the dark grays 1..4 develop much darker than the
      * calibration (measured on a full refresh) assumes, so the whole picture turned black.
      * Lift those levels to the ones that match the calibration on this waveform. */
      if (k >= 1 && k <= 4) k += 3;
      const int e = g - (int)m_calb[k];
      m_cur[xi + dir] += e * 7;
      m_next[xi - dir] += e * 3;
      m_next[xi] += e * 5;
      m_next[xi + dir] += e * 1;
      v = (uint8_t)k;
    }
    else
    {
      v = (uint8_t)(UiGpuCapture::gpu_gamma(color) >> 4);
    }
    uint8_t *p = &m_bits[(size_t)y * (size_t)m_stride + (size_t)(x >> 1)];
    if (x & 1) *p = (uint8_t)((*p & 0x0F) | (v << 4));
    else *p = (uint8_t)((*p & 0xF0) | v);
    m_touched = true;
    if (v != 0 && v != 15) m_gray = true;
  }
  /* 解码失败时 Renderer::draw_image 会画一个占位矩形：这里只记失败，
   * 占位矩形改由调用方画到真正的渲染器上。 */
  void draw_rect(int, int, int, int, uint8_t = 0) override { m_failed = true; }
  int get_text_width(const char *, bool, bool) override { return 0; }
  int get_fixed_width_words(const char *, const char **, int, bool, bool) override { return 0; }
  void draw_text(int, int, const char *, bool, bool) override {}
  int draw_text2(int, int, const char *, bool, bool) override { return 0; }
  void draw_circle(int, int, int, uint8_t = 0) override {}
  void draw_triangle(int, int, int, int, int, int, uint8_t) override {}
  void fill_circle(int, int, int, uint8_t) override {}
  void fill_triangle(int, int, int, int, int, int, uint8_t) override {}
  void fill_rect(int, int, int, int, uint8_t) override {}
  void needs_gray(uint8_t) override {}
  bool has_gray() override { return m_gray; }
  void show_busy() override {}
  void show_img(int, int, int, int, const uint8_t *) override {}
  void clear_screen() override {}
  int get_page_width() override { return m_width; }
  int get_page_height() override { return m_height; }
  int get_space_width() override { return 0; }
  int get_line_height() override { return 0; }

  bool touched() const { return m_touched; }
  bool failed() const { return m_failed; }
  bool gray() const { return m_gray; }

private:
  uint8_t *m_bits;
  int m_width;
  int m_height;
  int m_stride;
  bool m_gray;
  bool m_touched;
  bool m_failed;
  uint8_t m_sel[256], m_calb[16], m_gam[256];
  int m_has_cal = 0;
  int *m_err = nullptr;
  int *m_cur = nullptr;
  int *m_next = nullptr;
  int m_row = -1;
};

/* 把缓存里的 4bpp 插图按 UI 坐标 (left, top) 写回帧缓冲。
 * 竖屏旋转下 UI 的一列 x 在帧缓冲里是一段连续字节（行 = EPD_HEIGHT-1-x，行内是 y），
 * 按列整字节写入比逐像素 epd_draw_pixel 快一个数量级；其他旋转退回逐像素绘制。 */
void blit_cached_image(Renderer *renderer, const uint8_t *bits, int left, int top,
                       int width, int height)
{
  uint8_t *fb = renderer ? renderer->raw_framebuffer() : nullptr;
  if (!fb || !bits || width <= 0 || height <= 0) return;
  const int stride = (width + 1) / 2;
  if (epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT)
  {
    const int fb_stride = EPD_WIDTH / 2;
    for (int x = 0; x < width; x++)
    {
      const int ux = left + x;
      if (ux < 0 || ux >= EPD_HEIGHT) continue;
      uint8_t *row = fb + (size_t)(EPD_HEIGHT - 1 - ux) * (size_t)fb_stride;
      for (int y = 0; y < height; y++)
      {
        const int uy = top + y;
        if (uy < 0 || uy >= EPD_WIDTH) continue;
        const uint8_t byte = bits[(size_t)y * (size_t)stride + (size_t)(x >> 1)];
        const uint8_t v = (x & 1) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0F);
        uint8_t *p = &row[uy >> 1];
        *p = (uy & 1) ? (uint8_t)((*p & 0x0F) | (v << 4)) : (uint8_t)((*p & 0xF0) | v);
      }
    }
    return;
  }
  for (int y = 0; y < height; y++)
  {
    for (int x = 0; x < width; x++)
    {
      const uint8_t byte = bits[(size_t)y * (size_t)stride + (size_t)(x >> 1)];
      const uint8_t v = (x & 1) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0F);
      epd_draw_pixel(left + x, top + y, (uint8_t)(v << 4), fb);
    }
  }
}

/* The UI font has no corner brackets. Books that quote with 「」/『』 showed them as
 * wrong glyphs on the home card, so map them to the curly quotes the font does have. */
static void excerpt_normalize_punct(char *s)
{
  for (char *p = s; *p; )
  {
    unsigned char c0 = (unsigned char)p[0], c1 = (unsigned char)p[1], c2 = (unsigned char)p[2];
    const char *rep = nullptr;
    if (c0 == 0xE3 && c1 == 0x80 && c2 == 0x8C) rep = "\xE2\x80\x9C";   /* 「 -> “ */
    else if (c0 == 0xE3 && c1 == 0x80 && c2 == 0x8D) rep = "\xE2\x80\x9D";  /* 」 -> ” */
    else if (c0 == 0xE3 && c1 == 0x80 && c2 == 0x8E) rep = "\xE2\x80\x9C";  /* 『 -> “ */
    else if (c0 == 0xE3 && c1 == 0x80 && c2 == 0x8F) rep = "\xE2\x80\x9D";  /* 』 -> ” */
    if (rep) { memcpy(p, rep, 3); p += 3; }
    else p += (c0 < 0x80) ? 1 : ((c0 & 0xE0) == 0xC0) ? 2 : ((c0 & 0xF0) == 0xE0) ? 3 : 4;
  }
}

static bool excerpt_from_block(const html_text_t &t, const blk_t &b, char *out, int cap)
{
  if (!t.utf8 || b.image >= 0 || b.len < 8) return false;
  int o = 0;
  bool ended = false;
  int comma1 = -1, comma2 = -1;   /* 第一句里前两个逗号的位置 */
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
    bool comma = (c == ',');
    bool ell = false;
    if (len == 3)
    {
      const unsigned char c1 = (unsigned char)t.utf8[i + 1], c2 = (unsigned char)t.utf8[i + 2];
      if (c == 0xE3 && c1 == 0x80 && c2 == 0x82) term = true;          /* 。 */
      if (c == 0xEF && c1 == 0xBC && (c2 == 0x81 || c2 == 0x9F)) term = true; /* ！ ？ */
      if (c == 0xE2 && c1 == 0x80 && c2 == 0xA6) { term = true; ell = true; } /* … */
      if (c == 0xEF && c1 == 0xBC && c2 == 0x8C) comma = true;         /* ， */
    }
    /* 小数点不算句末 */
    if (c == '.' && o > 0 && out[o - 1] >= '0' && out[o - 1] <= '9' &&
        i + 1 < end && t.utf8[i + 1] >= '0' && t.utf8[i + 1] <= '9')
      term = false;
    if (comma)
    {
      if (comma1 < 0) comma1 = o;
      else if (comma2 < 0) comma2 = o;
    }
    memcpy(out + o, t.utf8 + i, len);
    o += len;
    i += len;
    if (term)
    {
      ended = true;
      /* 连续的点和成对省略号一起带上，避免截成半个 */
      if (c == '.')
      {
        while (i < end && t.utf8[i] == '.' && o < cap - 8) { out[o++] = '.'; ++i; }
      }
      else if (ell && i + 3 <= end && (unsigned char)t.utf8[i] == 0xE2 &&
               (unsigned char)t.utf8[i + 1] == 0x80 && (unsigned char)t.utf8[i + 2] == 0xA6 &&
               o < cap - 8)
      {
        memcpy(out + o, t.utf8 + i, 3); o += 3; i += 3;
      }
      /* 带上句末的后引号/后括号 */
      if (i + 3 <= end && (unsigned char)t.utf8[i] == 0xE2 &&
          (unsigned char)t.utf8[i + 1] == 0x80 &&
          ((unsigned char)t.utf8[i + 2] == 0x9D || (unsigned char)t.utf8[i + 2] == 0x99))
      {
        memcpy(out + o, t.utf8 + i, 3); o += 3; i += 3;
      }
      break;   /* 只取第一句 */
    }
  }
  if (!ended)
  {
    out[o] = '\0';
    return false;
  }
  /* 第一句有多个逗号隔开的复杂长句：只保留第一个逗号前后的内容（截到第二个逗号前）。 */
  if (comma2 > 0)
  {
    int cut = comma2;
    while (cut > 0 && out[cut - 1] == ' ') cut--;
    if (cut >= 6)
    {
      o = cut;
      /* The sentence continues after the cut: say so instead of ending mid-sentence. */
      if (o + 3 <= cap - 1) { memcpy(out + o, "\xE2\x80\xA6", 3); o += 3; }   /* … */
    }
  }
  out[o] = '\0';
  excerpt_normalize_punct(out);
  return o >= 6;
}

static void excerpt_save(const char *path, const char *text)
{
  if (!path || !text || !text[0]) return;
  if (!strcmp(s_excerpt_path, path) && !strcmp(s_excerpt, text)) return;
  strncpy(s_excerpt_path, path, sizeof(s_excerpt_path) - 1);
  s_excerpt_path[sizeof(s_excerpt_path) - 1] = '\0';
  strncpy(s_excerpt, text, sizeof(s_excerpt) - 1);
  s_excerpt[sizeof(s_excerpt) - 1] = '\0';
  s_excerpt_pending = true;   /* 真正写盘放到空闲：写文件不该压在翻页这条路上 */
}

/* 空闲时把最近一次书摘落盘。 */
static void excerpt_flush(void)
{
  if (!s_excerpt_pending) return;
  s_excerpt_pending = false;
  if (!s_excerpt_path[0] || !s_excerpt[0]) return;
  char buf[384];
  int n = snprintf(buf, sizeof(buf), "%s\n%s\n", s_excerpt_path, s_excerpt);
  if (n <= 0) return;
  if (n > (int)sizeof(buf)) n = sizeof(buf);
  /* 根分区写满后 FAT 写入会断言崩机：空间不够就不写书摘。 */
  if (!fs_guard_room(4u * 1024u, 128u * 1024u)) return;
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
/* 跨章预热开关（声明在 reader_session.h，必须放在匿名命名空间外面）。 */
void reader_warm_set(int on) { s_warm_enabled = on ? 1 : 0; }
int reader_warm_get(void) { return s_warm_enabled; }
namespace
{
  /* ---- 章标题的样式（设计稿 ui_reader_native_typeset）----
   * 左侧一道竖线，章号（“第某章”）一行，标题用大号粗体，标题下面空出两行正文。
   * 排版引擎在章首位置留出 measure() 报告的高度，绘制时调用 draw()。 */
  const int kHeadingMax = 240;

  int utf8_step(unsigned char c)
  {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
  }

  bool heading_is_num(const char *p)
  {
    unsigned char c = (unsigned char)*p;
    if (c >= '0' && c <= '9') return true;
    static const char *kNums[] = {"零", "一", "二", "两", "三", "四", "五", "六", "七", "八", "九", "十",
                                  "百", "千", "万", "〇"};
    for (size_t i = 0; i < sizeof(kNums) / sizeof(kNums[0]); i++)
      if (!strncmp(p, kNums[i], 3)) return true;
    return false;
  }

  /* 把章首文字拆成“章号”和“标题”：优先在空白或冒号处切；没有分隔符时认“第…章/回/节/卷”这类写法。 */
  void heading_split(const char *text, size_t len, char *label, size_t lcap, char *title, size_t tcap)
  {
    label[0] = title[0] = 0;
    char buf[kHeadingMax];
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    memcpy(buf, text, n);
    buf[n] = 0;
    while (n && (unsigned char)buf[n - 1] <= ' ') buf[--n] = 0;
    size_t cut = 0;
    for (size_t i = 0; buf[i];)
    {
      const unsigned char c = (unsigned char)buf[i];
      /* 换行也算分隔：章节名写在下一行时，章号和名字之间是换行而不是空格 */
      if (c == ' ' || c == ':' || c == '\n' || c == '\r' || c == '\t' ||
          (c == 0xEF && i + 2 < n && !memcmp(buf + i, "\xEF\xBC\x9A", 3)) ||
          (c == 0xE3 && i + 2 < n && !memcmp(buf + i, "\xE3\x80\x80", 3)))
      {
        cut = i;
        break;
      }
      i += utf8_step(c);
    }
    if (!cut && n > 3 && !memcmp(buf, "\xE7\xAC\xAC", 3))   /* 第 */
    {
      size_t i = 3;
      while (buf[i] && heading_is_num(buf + i)) i += utf8_step((unsigned char)buf[i]);
      static const char *kUnits[] = {"章", "回", "节", "卷", "部", "篇", "集"};
      for (size_t k = 0; k < sizeof(kUnits) / sizeof(kUnits[0]); k++)
        if (!strncmp(buf + i, kUnits[k], 3)) { cut = i + 3; break; }
    }
    const char *t = buf;
    if (cut)
    {
      size_t ln = cut;
      while (ln && (unsigned char)buf[ln - 1] <= ' ') --ln;
      if (ln < lcap) { memcpy(label, buf, ln); label[ln] = 0; }
      t = buf + cut;
      while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t' || !strncmp(t, "\xE3\x80\x80", 3))
        t += (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') ? 1 : 3;
    }
    strncpy(title, t, tcap - 1);
    title[tcap - 1] = 0;
  }

  int heading_line_height()
  {
    return (int)((unsigned)reading_settings_get_size() * (unsigned)reading_settings_get_spacing() * 10u / 100u);
  }

  /* 标题最多两行；返回行数，并把每行的结束位置写进 ends。 */
  int heading_wrap(const char *title, int px, int max_w, size_t *ends, int max_lines)
  {
    const int lines_limit = max_lines;
    int lines = 0, width = 0;
    size_t start = 0, i = 0;
    char piece[kHeadingMax];
    while (title[i] && lines < lines_limit)
    {
      const int step = utf8_step((unsigned char)title[i]);
      const size_t n = i + step - start;
      memcpy(piece, title + start, n);
      piece[n] = 0;
      const int w = ttf_text_width_px(px, piece);
      if (w > max_w && i > start)
      {
        ends[lines++] = i;      // 这一个字放不下，从它开始另起一行
        start = i;
        width = 0;
        if (lines == lines_limit) break;
        continue;
      }
      width = w;
      i += step;
      if (!title[i]) { ends[lines++] = i; break; }
    }
    return lines;
  }

/* 小注号图标不算插图：只有整页图或高度超过 2 倍字号的图才需要干净全刷，
 * 避免注号页每页 GC16 黑闪。 */
static bool page_real_image(size_t index, int px)
{
  if (book_layout_page_image(index) >= 0) return true;
  const int n = book_layout_page_image_count(index);
  for (int i = 0; i < n; i++) {
    int img = 0, y = 0, w = 0, h = 0;
    if (book_layout_page_image_at(index, i, &img, &y, &w, &h) && h > 2 * px) return true;
  }
  return false;
}

  int native_heading_measure(EpdRect area, const char *text, size_t len)
  {
    if (len > kHeadingMax - 1) len = kHeadingMax - 1;
    char label[kHeadingMax], title[kHeadingMax];
    heading_split(text, len, label, sizeof(label), title, sizeof(title));
    const int b = reading_settings_get_size();
    const int label_px = b + b / 8, title_px = b * 13 / 10;
    size_t ends[2];
    const int lines = title[0] ? heading_wrap(title, title_px, area.width - b * 7 / 8 - 8, ends, 2) : 0;
    int h = b * 3 / 8;                      // 标题上方的留白
    if (label[0]) h += label_px + b / 6;
    if (lines > 0) h += lines * title_px * 17 / 10;   /* 没有标题行就不占这一行的位置 */
    h += b * 3 / 10;                        // 最后一行标题下面的空间
    h += heading_line_height() * 2;         // 标题下面空两行
    return h;
  }

  void native_heading_draw(uint8_t *fb, EpdRect area, const char *text, size_t len, bool vertical, bool volume)
  {
    (void)volume;
    if (vertical) return;
    if (len > kHeadingMax - 1) len = kHeadingMax - 1;
    char label[kHeadingMax], title[kHeadingMax];
    heading_split(text, len, label, sizeof(label), title, sizeof(title));
    const int b = reading_settings_get_size();
    const int label_px = b + b / 8, title_px = b * 13 / 10;
    const int halign = reading_settings_get_heading_align();
    const int pad = b * 7 / 8;
    const int x = halign == 1 ? area.x + area.width / 2 :
                  halign == 2 ? area.x + area.width - 8 : area.x + pad;
    const EpdFontFlags draw_align = halign == 1 ? EPD_DRAW_ALIGN_CENTER :
                                    halign == 2 ? EPD_DRAW_ALIGN_RIGHT : EPD_DRAW_ALIGN_LEFT;
    const int top = area.y + b * 3 / 8;
    int label_base = 0, first_base = top + ttf_ascender_px(title_px);
    if (label[0])
    {
      label_base = top + ttf_ascender_px(label_px);
      first_base = label_base + b * 2;
    }
    size_t ends[2];
    const int max_w = area.width - pad - 8;
    int lines = 0;
    char piece[kHeadingMax];
    if (title[0])
    {
      lines = heading_wrap(title, title_px, max_w, ends, 2);
      if (lines == 2 && ends[1] < strlen(title))
      {
        /* 两行放不下：第二行末尾换成省略号 */
        const size_t total = strlen(title);
        size_t end = ends[1];
        while (end > ends[0] + 3 && end < total) --end;   // 留出省略号的位置
        while (end > ends[0] + 3 && ((unsigned char)title[end] & 0xC0) == 0x80) --end;
        ends[1] = end;
      }
    }
    /* 竖线只包住真正画出来的文字：只有章号、没有标题时不能按标题行的位置往下拉，
     * 否则线会比字长出一大截，看起来像标题错位。 */
    int last_base;
    if (lines > 0) last_base = first_base + (lines - 1) * (title_px * 17 / 10);
    else last_base = label[0] ? label_base : first_base;
    /* 左侧竖线（仅左对齐时画）；章号和标题都为空时不画 */
    if (halign == 0 && (label[0] || lines > 0))
      epd_fill_rect((EpdRect){area.x, top - b / 12, b / 8 > 3 ? b / 8 : 3,
                              (unsigned)(last_base + b * 3 / 10 - (top - b / 12))}, 0, fb);
    if (label[0]) ttf_draw_text_px(fb, x, label_base, label_px, label, draw_align, 0, 15);
    const int old_weight = ttf_get_weight();
    if (old_weight != 700) ttf_set_weight(700);
    for (int i = 0, s = 0; i < lines; i++)
    {
      const size_t n = ends[i] - s;
      memcpy(piece, title + s, n);
      piece[n] = 0;
      ttf_draw_text_px(fb, x, first_base + i * (title_px * 17 / 10), title_px, piece, draw_align, 0, 15);
      s = ends[i];
      if (halign == 0 && i == 1 && s < strlen(title)) ttf_draw_text_px(fb, x + ttf_text_width_px(title_px, piece), first_base + title_px * 17 / 10,
                                                        title_px, "…", EPD_DRAW_ALIGN_LEFT, 0, 15);
    }
    if (old_weight != 700) ttf_set_weight(old_weight);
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
int prefetch_dir = 1;   /* 最近翻页方向：+1 预绘下一页，-1 预绘上一页（连续回翻命中） */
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

  /* 分片排版：stageBegin 只开 stage，真正分页由 layoutStep 每次推进一小段。
   * 提交之前活动排版、text、chapter、page 全部保持旧值，界面照旧显示旧页；
   * 换章/关闭/挂起时必须先 stageCancel()，否则 stage 与候选正文会泄漏。 */
  book_layout_stage_t *stage = nullptr;
  html_text_t stage_text = {};             /* 换章时由 stage 接管的候选正文 */
  const html_text_t *stage_src = nullptr;  /* 本次排版用的正文：&stage_text 或 &text */
  size_t stage_chapter = 0;
  size_t stage_text_offset = 0;
  size_t stage_part_offset = 0;
  int stage_target_page = 0;
  bool stage_has_target = false;
  bool stage_last_page = false;
  bool stage_owns_text = false;
  bool stage_active = false;

  /* 跨章预热：停在章末时空闲把下一章加载进来、分片排完并把首页画进 page_cache，
   * 真正翻章时直接提交，跳过“加载 + 排版 + 整页现画”这将近一秒。
   * 预热与 stage 完全分开：预热期间当前章照常翻页、重排、读目录。 */
  book_layout_stage_t *warm_stage = nullptr;
  html_text_t warm_text = {};
  bool warm_owns_text = false;
  bool warm_active = false;    /* stage 已建立，分片排版还在推进 */
  bool warm_ready = false;     /* 排版完成，随时可以提交 */
  bool warm_drawn = false;     /* 首页已经画进 page_cache */
  bool warm_bw = false;
  bool warm_failed = false;    /* 加载/排版失败：停在章末时不再重试 */
  size_t warm_chapter = 0;
  EpdRect warm_rect = {};
  int warm_px = 28;
  book_layout_draw_cursor_t warm_cursor = {};
  book_chapter_map_t warm_map = {};
  book_chapter_map_t warm_saved_map = {};
  rt_tick_t last_turn_ms = 0;

  /* 现画页的写盘推迟到空闲：压缩 + 写 NAND 要上百毫秒，不能压在
   * “点下去到出画面”这条路上。空闲那一拍帧缓冲里还是这一页。 */
  bool store_pending = false;
  size_t store_page = 0;
  bool store_bw = false;
  bool cache_store_pending = false;   /* 预绘完成的页也要写盘，同样推迟到空闲 */
  size_t cache_store_page = 0;
  bool cache_store_bw = false;
  unsigned char *last_fb = nullptr;

  /* 插图解码缓存：两项 LRU，键 = 章节 + 图序号 + 目标宽高。
   * 重绘同一页（回翻、重排、清残影）时直接回写像素，不再解压解码。 */
  struct ImageCacheEntry
  {
    bool valid = false;
    size_t chapter = 0;
    int image = -1;
    int width = 0;
    int height = 0;
    bool has_gray = false;
    uint32_t stamp = 0;
    uint8_t *bits = nullptr;
  };
  ImageCacheEntry image_cache[2];
  uint32_t image_cache_clock = 0;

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
    return page_real_image(index, px);
  }

  void cacheReset()
  {
    cache_started = false;
    cache_ready = false;
    cache_cursor = {};
  }

  void releaseChapter()
  {
    excerpt_flush();   /* 关书/挂起前把书摘落盘，别丢在待写状态里 */
    /* 先取消还没提交的分片排版：stage 与候选正文要在活动排版与正文之前放掉。 */
    stageCancel();
    warm_failed = false;
    store_pending = false;
    last_fb = nullptr;
    imageCacheClear();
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
    warm_drawn = false;   /* page_cache 要拿来画别的页，预热画好的首页作废 */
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
#if KIIKO_PAGE_CACHE_NAND
    if (pnc_load(index, fast_bw, page_cache, kReaderFrameBytes))
    {
      cache_ready = true;
      cache_started = false;
      return false;
    }
#endif
    cache_started = true;
    return true;
  }

  /* 空闲收尾：书摘落盘、现画页写进 NAND 页缓存。
   * 都放在预绘完成之后：连续翻页时先把下一页准备好，用户停手再写盘。 */
  void deferredWork()
  {
    excerpt_flush();
#if KIIKO_PAGE_CACHE_NAND
    if (cache_store_pending)
    {
      cache_store_pending = false;
      /* page_cache 被下一轮预绘清掉过就不写：写出去的必须是画好的那一页。 */
      if (cache_ready && page_cache && cache_page == cache_store_page && cache_gen == layout_gen)
      {
        const rt_tick_t t0 = rt_tick_get_millisecond();
        pnc_store(cache_store_page, cache_store_bw, page_cache, kReaderFrameBytes);
        const rt_tick_t dt = rt_tick_get_millisecond() - t0;
        if (dt > 20) rt_kprintf("[cache] nand store(pre) %u ms\n", (unsigned)dt);
      }
    }
    if (!store_pending) return;
    store_pending = false;
    /* 帧缓冲里已经不是那一页（又翻页了）就放弃这次写盘。 */
    if (!last_fb || !shown_valid || shown_page != store_page || shown_gen != layout_gen ||
        shown_bw != store_bw)
      return;
    const rt_tick_t t_store = rt_tick_get_millisecond();
    pnc_store(store_page, store_bw, last_fb, kReaderFrameBytes);
    const rt_tick_t dt = rt_tick_get_millisecond() - t_store;
    if (dt > 20) rt_kprintf("[cache] nand store %u ms\n", (unsigned)dt);
#endif
  }

  /* 分段推进预绘：每次调用最多画一行/列，直到 max_ms 用完或整页完成。 */
  int prefetchStep(int max_ms)
  {
    if (!opened || !layout_ready || page_count <= 0) return -1;
    /* 分片排版还没提交：活动排版随时会被换掉，先不预绘。 */
    if (stage_active) return -1;
    const int r = prefetchInner(max_ms);
    if (r != 0) deferredWork();   /* 预绘告一段落才写盘，不跟翻页抢时间 */
    return r;
  }

  int prefetchInner(int max_ms)
  {
    const bool fast_bw = reader_fast_bw();
    /* 按最近翻页方向预绘：向前翻预绘下一页，连续回翻预绘上一页。 */
    size_t target;
    if (prefetch_dir >= 0)
    {
      /* 章末：没有下一页可预绘，改成预热下一章（加载 + 排版 + 首页），
       * 翻章时直接提交，不再卡在 0.9 秒的现画上。 */
      if (page + 1 >= (size_t)page_count) return warmStep(max_ms);
      target = page + 1;
    }
    else
    {
      if (page == 0) { cacheReset(); return -1; }
      target = page - 1;
    }
    if (cacheMatches(target) && cache_bw == fast_bw) return 1;
    if (!cache_started || cache_ready || cache_page != target ||
        cache_gen != layout_gen || cache_bw != fast_bw)
    {
      prefetchBegin(target);
    }
    /* NAND 页缓存直接命中：这一页已经就绪。
     * 以前这里只看 cache_started，把刚解压好的整页当成“启动失败”清掉，
     * 结果每次翻页都重画整页（300~600ms）。 */
    if (cache_ready && cache_gen == layout_gen && cache_page == target &&
        cache_bw == reader_fast_bw())
      return 1;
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
#if KIIKO_PAGE_CACHE_NAND
        cache_store_pending = true;
        cache_store_page = cache_page;
        cache_store_bw = cache_bw;
#endif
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
    /* 两套内置字体（"builtin" / "builtin-serif"）要按路径区分，否则切回书籍原版时不会换字。 */
    const char *expect = wanted[0] ? wanted : TTF_FONT_BUILTIN;
    const bool changed = !ttf_font_ready() || strcmp(active, expect) != 0;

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

  /* 取消还没提交的分片排版：先放 stage（它还指着候选正文），再放候选正文。 */
  void stageCancel()
  {
    warmCancel();
    if (stage)
    {
      book_layout_stage_free(stage);
      stage = nullptr;
    }
    if (stage_owns_text) html_text_free(&stage_text);
    stage_text = {};
    stage_src = nullptr;
    stage_owns_text = false;
    stage_active = false;
  }

  /* 取消跨章预热：stage 与预热正文一起放掉，当前章的排版与正文不受影响。 */
  void warmCancel()
  {
    if (warm_stage)
    {
      book_layout_stage_free(warm_stage);
      warm_stage = nullptr;
    }
    if (warm_owns_text) html_text_free(&warm_text);
    warm_text = {};
    warm_owns_text = false;
    warm_active = false;
    warm_ready = false;
    warm_drawn = false;
    warm_cursor = {};
  }

  /* 加载下一章并开一段预热排版。TXT 的目录映射先存后还：预热不能动正在读的章。 */
  bool warmBegin(size_t target)
  {
    if (target >= chapter_count) return false;
    warmCancel();
    const DimsContext saved_dims = dims;
    book_chapter_map_snapshot(&warm_saved_map);
    html_text_t next = {};
    size_t text_offset = 0;
    const rt_tick_t t0 = rt_tick_get_millisecond();
    const esp_err_t err = book_chapter_load_part(target, 0, false, NULL, SIZE_MAX, &text_offset, &next);
    book_chapter_map_snapshot(&warm_map);
    book_chapter_map_restore(&warm_saved_map);
    if (err != ESP_OK)
    {
      html_text_free(&next);
      return false;
    }
    if (!text_has_visible_content(next, reading_settings_get_book_images() != 0))
    {
      html_text_free(&next);
      return false;
    }
    applyFontStyle();
    book_layout_stage_params_t params = {};
    buildStageParams(next, target, warm_rect, warm_px, params);
    ttf_font_select(TTF_FONT_SLOT_SYSTEM);
    ttf_draw_set_runs(NULL, 0);
    book_layout_stage_t *started = book_layout_stage_begin(&params);
    if (!started)
    {
      dims = saved_dims;
      html_text_free(&next);
      return false;
    }
    warm_stage = started;
    warm_text = next;
    warm_owns_text = true;
    warm_chapter = target;
    warm_active = true;
    warm_ready = false;
    warm_drawn = false;
    warm_cursor = {};
    warm_bw = reader_fast_bw();
    dims.chapter = target;
    dims.text = &warm_text;
    /* 活动排版的 dims 上下文也指向 dims：预热结束后必须还回去。 */
    dims = saved_dims;
    rt_kprintf("[warm] begin ch=%d load=%u ms\n", (int)target,
               (unsigned)(rt_tick_get_millisecond() - t0));
    return true;
  }

  /* 空闲推进预热：分片排版 → 把首页画进 page_cache。1 = 预热完成。 */
  int warmStep(int max_ms)
  {
    if (!s_warm_enabled || warm_failed || part_more || chapter + 1 >= chapter_count)
    {
      cacheReset();
      return -1;
    }
    /* 刚翻完页先不预热：把 CPU 让给刷屏和下一次输入。 */
    if ((int)(rt_tick_get_millisecond() - last_turn_ms) < 150)
    {
      cacheReset();
      return -1;
    }
    if (!warm_active && !warm_ready)
    {
      /* 预热要同时握着两章的正文与页表：池里余量不够这一拍就不预热，
       * 留给后面再试（不置 warm_failed）。 */
      if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 900u * 1024u)
      {
        cacheReset();
        return -1;
      }
      if (!warmBegin(chapter + 1))
      {
        warm_failed = true;
        cacheReset();
        return -1;
      }
    }
    if (warm_active)
    {
      const rt_tick_t start = rt_tick_get_millisecond();
      const DimsContext saved_dims = dims;
      dims.chapter = warm_chapter;
      dims.text = &warm_text;
      int r = 0;
      for (;;)
      {
        r = book_layout_stage_step(warm_stage, 4);
        if (r != 0) break;
        if ((int)(rt_tick_get_millisecond() - start) >= max_ms) break;
      }
      dims = saved_dims;
      if (r < 0)
      {
        warmCancel();
        warm_failed = true;
        cacheReset();
        return -1;
      }
      if (r == 0) return 0;
      warm_active = false;
      warm_ready = true;
      rt_kprintf("[warm] layout ch=%d pages=%d\n", (int)warm_chapter,
                 (int)book_layout_stage_page_count(warm_stage));
    }
    if (warm_drawn) return 1;
    /* 首页有插图就不预绘：插图要现解码，留给翻章后按原来的路径画。 */
    if (book_layout_stage_page_image_count(warm_stage, 0) > 0) return 1;
    if (!page_cache)
    {
      page_cache = (uint8_t *)epub_mem_malloc(kReaderFrameBytes);
      if (!page_cache)
      {
        rt_kprintf("[cache] alloc %u bytes failed\n", (unsigned)kReaderFrameBytes);
        warm_failed = true;
        return -1;
      }
    }
    if (!warm_cursor.generation) memset(page_cache, 0xFF, kReaderFrameBytes);
    const rt_tick_t start = rt_tick_get_millisecond();
    for (;;)
    {
      ttf_set_antialias(reader_effective_aa(warm_bw));
      /* Same rule as render(): pages that carry an illustration get pure black/white text. */
      ttf_set_reader_body_aa(true);
      ttf_font_select(TTF_FONT_SLOT_SYSTEM);
      ttf_draw_set_runs(NULL, 0);
      const int r = book_layout_stage_draw_slice(warm_stage, page_cache, 0, warm_rect, warm_px,
                                                 &warm_cursor);
      ttf_set_antialias(true);
      ttf_set_reader_body_aa(true);
      if (r == 1)
      {
        warm_drawn = true;
        return 1;
      }
      if (r < 0)
      {
        warm_drawn = false;
        warm_failed = true;
        cacheReset();
        return -1;
      }
      if ((int)(rt_tick_get_millisecond() - start) >= max_ms) return 0;
    }
  }

  /* 翻章时提交预热结果：把预热的 stage 交给现成的提交路径，首页缓存原样保留。 */
  bool warmCommit()
  {
    if (!warm_ready || !warm_stage || warm_chapter != chapter + 1) return false;
    stage = warm_stage;
    warm_stage = nullptr;
    stage_text = warm_text;
    warm_text = {};
    stage_owns_text = true;
    stage_src = &stage_text;
    stage_chapter = warm_chapter;
    stage_target_page = 0;
    stage_has_target = false;
    stage_part_offset = 0;
    stage_last_page = false;
    stage_active = true;
    warm_active = false;
    warm_ready = false;
    const bool drawn = warm_drawn && warm_bw == reader_fast_bw();
    warm_drawn = false;
    dims.chapter = stage_chapter;
    dims.text = &stage_text;
    book_chapter_map_restore(&warm_map);
    const rt_tick_t t0 = rt_tick_get_millisecond();
    if (stageCommit() < 0) return false;
    if (drawn && page_cache && page == 0)
    {
      /* 首页早就画好了：直接当成当前页的整页缓存，翻章命中只需一次拷贝。 */
      cache_gen = layout_gen;
      cache_page = 0;
      cache_bw = warm_bw;
      cache_ready = true;
      cache_started = false;
      cache_cursor = {};
      store_pending = true;
      store_page = 0;
      store_bw = warm_bw;
    }
    rt_kprintf("[warm] commit %u ms drawn=%d page=%d\n", (unsigned)(rt_tick_get_millisecond() - t0),
               drawn ? 1 : 0, (int)page);
    return true;
  }

  /* 套用排版设置并组装 stage 参数。stage 与跨章预热共用这一份，
   * 两边必须逐项一致，否则预热画出来的页和提交后的页不是同一张。 */
  void buildStageParams(const html_text_t &candidate, size_t chapter_index,
                        EpdRect &out_rect, int &out_px, book_layout_stage_params_t &params)
  {
    const int ml = reading_settings_get_margin_left();
    const int mr = reading_settings_get_margin_right();
    const int mt = reading_settings_get_margin_top();
    const int mb = reading_settings_get_margin_bottom();
    const bool immersive = reading_settings_get_immersive() != 0;
    const int footer = immersive ? 0 : kReaderFooterHeight;
    out_rect.x = ml;
    out_rect.y = mt;
    out_rect.width = UiTheme::SCREEN_W - ml - mr;
    out_rect.height = (UiTheme::SCREEN_H - mb - footer) - mt;
    if (out_rect.width < 120) out_rect.width = 120;
    if (out_rect.height < 120) out_rect.height = 120;
    out_px = reading_settings_get_size();

    const bool original_style = reading_settings_get_original_style() != 0;
    book_layout_set_authored_style(original_style);
    /* 章标题按新设计画：竖线 + 章号 + 大号粗体标题，下面空两行 */
    book_layout_set_heading_draw(native_heading_draw);
    book_layout_set_heading_measure(native_heading_measure);
    book_layout_set_spacing((unsigned)reading_settings_get_spacing() * 10u,
                            reading_settings_get_para());
    book_layout_set_typography(reading_settings_get_letter());
    book_layout_set_first_line_indent((unsigned)reading_settings_get_indent());
    book_layout_set_first_line_indent_adjust(reading_settings_get_indent_adjust());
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

    params.utf8 = candidate.utf8;
    params.len = candidate.len;
    params.blocks = candidate.blocks;
    params.block_count = candidate.count;
    params.runs = original_style ? candidate.runs : NULL;
    params.run_count = original_style ? candidate.run_count : 0;
    params.inline_notes = candidate.notes;
    params.inline_note_count = candidate.note_count;
    params.dims_fn = &Impl::image_dims_callback;
    params.dims_ctx = &dims;
    params.rect = out_rect;
    params.px = out_px;

    dims.chapter = chapter_index;
    dims.text = &candidate;
  }

  /* 开一段分片排版：套用排版设置并建立 stage。
   * take=true 时 candidate 的所有权交给 stage（换章）；false 时只借用（原地重排）。
   * 成功返回 true；失败时 candidate 仍归调用方，由调用方释放。 */
  bool stageBegin(html_text_t &candidate, size_t chapter_index, bool take)
  {
    book_layout_stage_params_t params = {};
    buildStageParams(candidate, chapter_index, rect, px, params);

    ttf_font_select(TTF_FONT_SLOT_SYSTEM);
    ttf_draw_set_runs(NULL, 0);
    book_layout_stage_t *started = book_layout_stage_begin(&params);
    if (!started) return false;
    if (take)
    {
      stage_text = candidate;
      candidate = {};
      stage_src = &stage_text;
      stage_owns_text = true;
    }
    else
    {
      stage_src = &candidate;
      stage_owns_text = false;
    }
    stage = started;
    stage_chapter = chapter_index;
    stage_active = true;
    dims.chapter = chapter_index;
    dims.text = stage_src;
    return true;
  }

  /* 分片推进排版：每次调用最多花 max_ms 毫秒就返回，界面与输入不被整章分页阻塞。 */
  int layoutStep(int max_ms)
  {
    if (!stage_active || !stage) return -1;
    const rt_tick_t start = rt_tick_get_millisecond();
    int r = 0;
    for (;;)
    {
      r = book_layout_stage_step(stage, 4);
      if (r != 0) break;
      if ((int)(rt_tick_get_millisecond() - start) >= max_ms) break;
    }
    if (r < 0)
    {
      stageCancel();
      return -1;
    }
    if (r == 0) return 0;
    return stageCommit();
  }

  /* 排版完成：提交 stage，换入候选正文与阅读位置。失败时 stage 与候选正文一并释放。 */
  int stageCommit()
  {
    const size_t pages = book_layout_stage_page_count(stage);
    book_layout_stage_t *finished = stage;
    stage = nullptr;
    if (!book_layout_stage_commit(finished, &dims))
    {
      book_layout_stage_free(finished);
      stageCancel();
      return -1;
    }
    if (stage_owns_text)
    {
      html_text_free(&text);
      text = stage_text;
      stage_text = {};
    }
    stage_owns_text = false;
    stage_src = nullptr;
    stage_active = false;

    chapter = stage_chapter;
    dims.chapter = chapter;
    dims.text = &text;
    layout_ready = true;
    page_count = pages > 0 ? (int)pages : 1;
    part_base = text.part_base;
    part_more = text.part_more;
    part_text_len = text.len;
    /* 整页缓存的键要带章节号：页号在每章里都从 0 开始 */
#if KIIKO_PAGE_CACHE_NAND
    pnc_set_chapter((int)chapter);
#endif
    if (stage_has_target || stage_part_offset > 0)
      page = book_layout_page_for_offset(stage_text_offset);
    else if (stage_last_page)
      page = (size_t)(page_count > 0 ? page_count - 1 : 0);
    else
      page = (size_t)clampIndex(stage_target_page, page_count);
    if (page >= (size_t)page_count) page = (size_t)(page_count > 0 ? page_count - 1 : 0);
    ++layout_gen;          /* 排版变了：旧缓存失效 */
    cacheReset();
    return 1;
  }

  /*
   * 加载一章的一个分段并开一段分片排版。
   *   part_offset        段内正文偏移；0 表示从章首开始
   *   last_page          直接落到该分段最后一页（跨章后退用）
   *   anchor/source_offset  目录锚点定位，命中后覆盖 part_offset
   * 返回 false 时旧章状态保持不变，调用方可以安全回退。
   * 返回 true 只表示排版已经开始：分页由 layoutStep 分片推进，提交之前活动排版、
   * 章节与页码都还是旧值。
   */
  bool activateChapter(size_t target, int target_page, bool allow_blank,
                       const char *anchor = NULL, size_t source_offset = SIZE_MAX,
                       bool has_target = false, size_t part_offset = 0, bool last_page = false)
  {
    if (target >= chapter_count) return false;
    /* 上一次的分片排版还没提交就又换章：先取消，stage 与候选正文一起放掉。 */
    stageCancel();
    warm_failed = false;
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

    stage_text_offset = text_offset;
    stage_target_page = target_page;
    stage_has_target = has_target;
    stage_part_offset = part_offset;
    stage_last_page = last_page;
    if (!stageBegin(next, target, true))
    {
      html_text_free(&next);
      return false;
    }
    return true;
  }

  void drawFooter(Renderer *renderer, unsigned char *framebuffer, bool immersive, int permille)
  {
    if (immersive || page_count <= 0) return;
    /* 40px 页脚跟随下边距一起移动，不再占正文排版区域。 */
    const int ml = reading_settings_get_margin_left();
    const int mr = reading_settings_get_margin_right();
    const int mb = reading_settings_get_margin_bottom();
    const int bottom = UiTheme::SCREEN_H - mb;
    const int line_y = bottom - kReaderFooterHeight;
    renderer->fill_rect(ml, line_y, UiTheme::SCREEN_W - ml - mr, Kk::HAIR, Kk::INK);
    char label[48];
    if (part_base > 0 || part_more)
      snprintf(label, sizeof(label), "%d/%d · 续", (int)page + 1, page_count);
    else
      snprintf(label, sizeof(label), "%d/%d", (int)page + 1, page_count);
    char pct[24];
    book_progress_format(pct, (int)sizeof(pct), permille);
    ttf_font_select(TTF_FONT_SLOT_SYSTEM);
    ttf_draw_set_runs(NULL, 0);
    const int baseline = bottom - 6;
    ttf_draw_text_px(framebuffer, ml, baseline, kReaderFooterPx,
                     label, EPD_DRAW_ALIGN_LEFT, 0, 15);
    ttf_draw_text_px(framebuffer, UiTheme::SCREEN_W - mr, baseline, kReaderFooterPx,
                     pct, EPD_DRAW_ALIGN_RIGHT, 0, 15);
  }

  /* ---- 插图解码缓存 / Illustration decode cache ---- */
  ImageCacheEntry *imageCacheFind(size_t chapter_index, int image, int width, int height)
  {
    for (ImageCacheEntry &e : image_cache)
    {
      if (!e.valid || e.chapter != chapter_index || e.image != image ||
          e.width != width || e.height != height)
        continue;
      e.stamp = ++image_cache_clock;   /* 命中即刷新 LRU 顺序 */
      return &e;
    }
    return nullptr;
  }

  /* 存一项；两项都满时挤掉最久没用的那项。bits 的所有权交给缓存。 */
  void imageCacheStore(size_t chapter_index, int image, int width, int height,
                       uint8_t *bits, bool has_gray)
  {
    ImageCacheEntry *victim = &image_cache[0];
    for (ImageCacheEntry &e : image_cache)
    {
      if (!e.valid) { victim = &e; break; }
      if (e.stamp < victim->stamp) victim = &e;
    }
    if (victim->bits) epub_mem_free(victim->bits);
    victim->valid = true;
    victim->chapter = chapter_index;
    victim->image = image;
    victim->width = width;
    victim->height = height;
    victim->has_gray = has_gray;
    victim->bits = bits;
    victim->stamp = ++image_cache_clock;
  }

  void imageCacheClear()
  {
    for (ImageCacheEntry &e : image_cache)
    {
      if (e.bits) epub_mem_free(e.bits);
      e = ImageCacheEntry();
    }
  }

  void drawImage(Renderer *renderer, int image, int left, int top, int width, int height)
  {
    if (!renderer || image < 0 || (size_t)image >= text.image_count || width <= 0 || height <= 0)
      return;
    /* 先查解码缓存：命中直接回写像素，不再解压解码。 */
    if (ImageCacheEntry *hit = imageCacheFind(chapter, image, width, height))
    {
      blit_cached_image(renderer, hit->bits, left, top, width, height);
      if (hit->has_gray) renderer->needs_gray(0x88);
      return;
    }
    /* 先查 NAND 上的插图位图缓存：命中就直接解压，省掉整条解码链路。
     * 整页缓存的键带全量排版设置，改一个字号就整体作废；这一层只看尺寸和标定代数。 */
    const size_t bytes = (size_t)((width + 1) / 2) * (size_t)height;
    const uint32_t cal_gen = page_album_photo_cal_gen();
    if (bytes <= kImageCacheMaxBytes)
    {
      uint8_t *cached = (uint8_t *)epub_mem_malloc(bytes);
      if (cached)
      {
        int has_gray = 0;
        if (inc_load((int)chapter, image, width, height, cal_gen, cached, bytes, &has_gray))
        {
          blit_cached_image(renderer, cached, left, top, width, height);
          if (has_gray) renderer->needs_gray(0x88);
          request_image_refresh(has_gray != 0);
          imageCacheStore(chapter, image, width, height, cached, has_gray != 0);
          return;
        }
        epub_mem_free(cached);
      }
    }

    /* 流式取图：压缩数据不再整份解进 PSRAM。以前一张 228KB 的插图要先占 228KB，
     * 池子紧张时余量一卡就永远取不出来，界面上只剩一个黑框。 */
    book_image_ctx_t ictx;
    image_source_ops_t ops;
    book_chapter_image_ops(&ictx, chapter, text.images[image], &ops);
    ImageSource src(ops);
    ImageHelper *helper = image_helper_for_src(src);
    if (!helper)
    {
      rt_kprintf("[image] ch=%u idx=%d src=%s no decoder pool_free=%u\n", (unsigned)chapter, image,
                 text.images[image] ? text.images[image] : "(null)",
                 (unsigned)epub_psram_memheap.available_size);
      renderer->draw_rect(left, top, width, height, 0);
      return;
    }

    /* 解码进缓存缓冲，再整块回写帧缓冲：这样命中与未命中走的是同一条像素路径。
     * 内存紧张（缓存缓冲分配不出来）时先放掉插图缓存再试一次，还不行就照旧直接画。 */
    uint8_t *bits = bytes <= kImageCacheMaxBytes ? (uint8_t *)epub_mem_malloc(bytes) : nullptr;
    if (!bits && bytes <= kImageCacheMaxBytes)
    {
      imageCacheClear();
      bits = (uint8_t *)epub_mem_malloc(bytes);
    }
    if (!bits)
    {
      helper->render_src(src, renderer, left, top, width, height);
      delete helper;
      return;
    }
    memset(bits, 0xFF, bytes);   /* 解码器没画到的像素保持纸白 */
    ReaderImageCapture capture(bits, width, height);
    const bool decoded = helper->render_src(src, &capture, 0, 0, width, height);
    delete helper;
    if (!decoded || capture.failed() || !capture.touched())
    {
      rt_kprintf("[image] ch=%u idx=%d src=%s decode failed\n", (unsigned)chapter, image,
                 text.images[image] ? text.images[image] : "(null)");
      epub_mem_free(bits);
      renderer->draw_rect(left + 20, top + 20, width - 40, height - 40, 0);
      return;
    }
    blit_cached_image(renderer, bits, left, top, width, height);
    if (capture.gray()) renderer->needs_gray(0x88);
    request_image_refresh(capture.gray());
    imageCacheStore(chapter, image, width, height, bits, capture.gray());
    /* 挂一份待写：下次换字号重排、整页缓存作废时，这张图不用再解一遍。
     * 压缩和写盘留到界面空闲时做，不占这一帧的时间。 */
    inc_defer_store((int)chapter, image, width, height, cal_gen, bits, bytes, capture.gray() ? 1 : 0);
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
  const esp_err_t open_err = book_open(path);
  if (open_err != ESP_OK)
  {
    rt_kprintf("[reader] book_open failed: %s (err=0x%x)\n", path, (unsigned)open_err);
    return false;
  }
  const rt_tick_t t_book_done = rt_tick_get_millisecond();
  book_set_embedded_fonts(true);

  m_impl->opened = true;
  m_impl->suspended = false;
#if KIIKO_PAGE_CACHE_NAND
  pnc_set_book(path);
#endif
  inc_set_book(path);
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
  /* 排版还在分片推进时页码等提交时再落：先记下目标页。 */
  if (m_impl->stage_active) m_impl->stage_target_page = page;
  else m_impl->page = (size_t)clampIndex(page, m_impl->page_count);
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

/* 全书进度按内容位置算，不按章节数：
 *   全书位置 = 本章起始字节 + 本章跨度 × 章内比例
 * 章内比例有两种来源，单位都换算成同一把尺子：
 *   分段加载的大章：source_begin/source_end 是本章源字节范围，直接取页在窗口内的比例；
 *   整章加载：页偏移是规范化正文，除以本章正文长度得到比例（GBK/HTML 标记都不影响）。
 * 不分章节的书只有一章，比例照样从 0 平滑走到 100%。 */
int ReaderSession::bookProgressPermille() const
{
  if (!isOpen() || !m_impl || m_impl->chapter_count == 0) return 0;
  const size_t count = m_impl->chapter_count;
  const size_t chapter = m_impl->chapter < count ? m_impl->chapter : count - 1;
  const size_t total = book_total_bytes();
  const size_t base = book_chapter_byte_offset(chapter);
  size_t next = chapter + 1 < count ? book_chapter_byte_offset(chapter + 1) : total;
  if (next < base) next = base;
  const size_t span = next - base;

  /* 全书最后一章最后一段的最后一页：读到底就是 100%。 */
  if (chapter + 1 >= count && !m_impl->part_more && m_impl->page_count > 0 &&
      (int)m_impl->page + 1 >= m_impl->page_count)
    return 1000;

  int within = 0;   /* 章内比例，千分比 */
  if (m_impl->layout_ready && m_impl->page_count > 0)
  {
    size_t page_off = book_layout_page_start_offset(m_impl->page);
    const html_text_t &t = m_impl->text;
    if (t.source_end > t.source_begin && m_impl->part_text_len > 0 && span > 0)
    {
      if (page_off > m_impl->part_text_len) page_off = m_impl->part_text_len;
      const size_t src = t.source_begin +
          (size_t)((uint64_t)page_off * (uint64_t)(t.source_end - t.source_begin) /
                   (uint64_t)m_impl->part_text_len);
      within = (int)((uint64_t)src * 1000u / (uint64_t)span);
    }
    else if (t.len > 0)
    {
      size_t off = m_impl->part_base + page_off;
      if (off > t.len) off = t.len;
      within = (int)((uint64_t)off * 1000u / (uint64_t)t.len);
    }
  }
  if (within < 0) within = 0;
  if (within > 1000) within = 1000;

  /* 没有字节信息（异常书源）：退回按章节序号均分，仍然不是恒定 0。 */
  if (!total)
    return (int)(((uint64_t)chapter * 1000u + (uint64_t)within) / (uint64_t)count);

  const uint64_t done = (uint64_t)base + (uint64_t)span * (uint64_t)within / 1000u;
  const uint64_t pm = done * 1000u / (uint64_t)total;
  return pm > 1000u ? 1000 : (int)pm;
}

bool ReaderSession::seekToBookPermille(int permille)
{
  if (!isOpen() || !m_impl || m_impl->chapter_count == 0) return false;
  if (permille < 0) permille = 0;
  if (permille > 1000) permille = 1000;
  const size_t count = m_impl->chapter_count;
  const size_t total = book_total_bytes();
  size_t chapter = 0;
  size_t source_offset = SIZE_MAX;
  if (total)
  {
    const uint64_t target = (uint64_t)total * (uint64_t)permille / 1000u;
    for (size_t i = 0; i < count; i++)
    {
      if ((uint64_t)book_chapter_byte_offset(i) > target) break;
      chapter = i;
    }
    const size_t base = book_chapter_byte_offset(chapter);
    size_t next = chapter + 1 < count ? book_chapter_byte_offset(chapter + 1) : total;
    if (next < base) next = base;
    source_offset = (size_t)(target - (uint64_t)base);
    if (next > base && source_offset >= next - base) source_offset = next - base - 1;
  }
  else
  {
    chapter = (size_t)((uint64_t)count * (uint64_t)permille / 1000u);
    if (chapter >= count) chapter = count - 1;
  }
  return m_impl->activateChapter(chapter, 0, true, NULL, source_offset, true);
}

bool ReaderSession::next()
{
  if (!isOpen() || !m_impl->layout_ready) return false;
  /* 分片排版还没提交：页码还是旧章的，这一拍不翻，等排版落地后再响应。 */
  if (m_impl->stage_active) return false;
  m_impl->prefetch_dir = 1;
  m_impl->last_turn_ms = rt_tick_get_millisecond();
  if ((int)m_impl->page + 1 < m_impl->page_count)
  {
    ++m_impl->page;
    m_impl->warm_failed = false;
    return true;
  }
  /* 先续读本章的下一分段，再跨章。 */
  if (m_impl->part_more)
  {
    const size_t next_part = m_impl->part_base + m_impl->part_text_len + 1;
    if (m_impl->activateChapter(m_impl->chapter, 0, false, NULL, SIZE_MAX, false, next_part))
      return true;
  }
  /* 下一章已经预热好：直接提交，首页缓存原样命中。 */
  if (m_impl->warm_ready && m_impl->warm_chapter == m_impl->chapter + 1)
  {
    if (m_impl->warmCommit()) return true;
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
  if (m_impl->stage_active) return false;
  m_impl->prefetch_dir = -1;
  m_impl->last_turn_ms = rt_tick_get_millisecond();
  if (m_impl->page > 0)
  {
    --m_impl->page;
    m_impl->warm_failed = false;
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
  m_impl->prefetch_dir = 1;
  const int target = clampIndex(chapter, (int)m_impl->chapter_count);
  if ((size_t)target == m_impl->chapter && m_impl->layout_ready && !m_impl->stage_active)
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
  if (m_impl->stage_active) return false;
  m_impl->prefetch_dir = 1;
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
  /* 原地重排：借用当前正文（不接管），分页由 layoutStep 推进，提交时再落回同一正文位置。 */
  m_impl->stageCancel();
  m_impl->stage_text_offset = part_offset;
  m_impl->stage_target_page = 0;
  m_impl->stage_has_target = true;
  m_impl->stage_part_offset = 0;
  m_impl->stage_last_page = false;
  if (!m_impl->stageBegin(m_impl->text, m_impl->chapter, false))
  {
    rt_kprintf("[reader] relayout failed at chapter %d\n", (int)m_impl->chapter);
    return false;
  }
  return true;
}

bool ReaderSession::layoutPending() const
{
  return m_impl && m_impl->stage_active;
}

int ReaderSession::layoutStep(int max_ms)
{
  if (!m_impl || !m_impl->stage_active) return -1;
  return m_impl->layoutStep(max_ms);
}

bool ReaderSession::currentPageHasImage() const
{
  if (!isOpen() || !m_impl->layout_ready || m_impl->page_count <= 0) return false;
  return page_real_image(m_impl->page, m_impl->px);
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
  /* 分片排版还没提交：活动排版与新排版设置不一致，这一轮不重画，等提交后统一重绘。 */
  if (m_impl->stage_active) return;

  /* 书摘取“当前正在读的这一章”第一段的第一句，供首页“继续阅读”卡片使用。
   *
   * 只在进入新的一章时提取一次：同一章内翻页不重复提取，卡片文字不会随翻页跳动。 */
  if (strcmp(s_excerpt_path, m_impl->path) != 0) s_excerpt_chapter = -1;   /* 换书了 */
  if (m_impl->chapter != s_excerpt_chapter)
  {
    const html_text_t &t = m_impl->text;
    int first_body = -1;
    for (size_t i = 0; i < t.count; i++)
    {
      const blk_t &b = t.blocks[i];
      if (b.image >= 0 || b.heading || b.auxiliary || b.volume_start || b.len < 12) continue;
      first_body = (int)i;
      break;
    }
    if (t.utf8 && first_body >= 0)
    {
      char ex[200] = {0};
      if (excerpt_from_block(t, t.blocks[first_body], ex, sizeof(ex)))
      {
        excerpt_save(m_impl->path, ex);
        s_excerpt_chapter = m_impl->chapter;
      }
    }
  }

  const bool immersive = reading_settings_get_immersive() != 0;
  const bool fast_bw = reader_fast_bw();
  const bool antialias = reader_effective_aa(fast_bw);
  ttf_set_antialias(antialias);
  /* Pages with an illustration are refreshed with a full GC16 pass. The dark-end shaping
 * pulses of that pass are selected by gray level, so they also hit the gray edge pixels
 * of anti-aliased text and make the strokes look smeared. Draw the text of such pages
 * pure black/white, which the same full refresh renders crisply. */
  ttf_set_reader_body_aa(true);   /* pages with illustrations: anti-aliased text, see ttf_font.c */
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
#if KIIKO_PAGE_CACHE_NAND
  /* 现画的这页也存进 NAND 页缓存（翻回来或下次开书直接解压，不必重画一遍）。
   * 压缩加写盘要上百毫秒，这里只记下来，交给空闲预绘那一拍去写：
   * 那时帧缓冲里还是这一页，写盘不再压在“点下去到出画面”上。 */
  m_impl->last_fb = framebuffer;
  m_impl->store_pending = true;
  m_impl->store_page = m_impl->page;
  m_impl->store_bw = fast_bw;
#endif
  m_impl->drawFooter(renderer, framebuffer, immersive, bookProgressPermille());
  ttf_set_antialias(true);
  ttf_set_reader_body_aa(true);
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
  if (m_impl->stage_active) return false;
  const bool fast_bw = reader_fast_bw();
  const bool antialias = reader_effective_aa(fast_bw);
  const bool immersive = reading_settings_get_immersive() != 0;
  const rt_tick_t t0 = rt_tick_get_millisecond();
#if KIIKO_PAGE_CACHE_NAND
  m_impl->last_fb = framebuffer;
#endif

  /* 上一页整帧备份（已含页脚）：回翻上一页时直接恢复。 */
  if (!m_impl->cacheMatches(m_impl->page) && m_impl->prevCacheMatches(m_impl->page))
  {
    memcpy(framebuffer, m_impl->prev_fb_cache, kReaderFrameBytes);
    if (antialias) renderer->needs_gray(0x88);
    m_impl->markShown(fast_bw, antialias, immersive);
    rt_kprintf("[cache] prev hit draw %u ms\n", (unsigned)(rt_tick_get_millisecond() - t0));
    return true;
  }
  if (!m_impl->cacheMatches(m_impl->page))
  {
#if KIIKO_PAGE_CACHE_NAND
    /* 内存里没有这一页，就去盘上找：回翻两页以上、跳页、重开书都能直接解压，
     * 不必重画整页（重画要 300~600ms）。 */
    if (pnc_load(m_impl->page, fast_bw, framebuffer, kReaderFrameBytes))
    {
      if (antialias) renderer->needs_gray(0x88);
      ttf_set_antialias(antialias);
      renderer->set_margin_top(0);
      renderer->set_margin_left(0);
      renderer->set_margin_right(0);
      renderer->set_margin_bottom(0);
      m_impl->drawFooter(renderer, framebuffer, immersive, bookProgressPermille());
      ttf_set_antialias(true);
      m_impl->markShown(fast_bw, antialias, immersive);
      rt_kprintf("[cache] nand hit draw %u ms\n", (unsigned)(rt_tick_get_millisecond() - t0));
      return true;
    }
#endif
    return false;
  }

  memcpy(framebuffer, m_impl->page_cache, kReaderFrameBytes);
  /* 与 render() 保持一致：声明灰阶、页脚用同一种抗锯齿状态、边距清零。 */
  if (antialias) renderer->needs_gray(0x88);
  ttf_set_antialias(antialias);
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  m_impl->drawFooter(renderer, framebuffer, immersive, bookProgressPermille());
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

/* 调试：统计当前页正文的字形覆盖来源。
 * 用来区分“字体里没有这个字”和“有字但没画出来”。 */
void ReaderSession::debugGlyphReport(size_t bytes)
{
  if (!isOpen() || !m_impl || !m_impl->layout_ready || !m_impl->text.utf8)
  {
    rt_kprintf("glyphchk: no page\n");
    return;
  }
  ttf_font_select(TTF_FONT_SLOT_SYSTEM);
  const size_t start = book_layout_page_start_offset(m_impl->page);
  const size_t total = m_impl->text.len;
  size_t i = start < total ? start : total;
  const size_t end = (total - i > bytes) ? i + bytes : total;
  int chars = 0, native = 0, builtin = 0, supplement = 0, cached = 0, missing = 0;
  char bad[256];
  int badn = 0;
  while (i < end)
  {
    const unsigned char c = (unsigned char)m_impl->text.utf8[i];
    uint32_t cp = 0;
    int len = 1;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else { ++i; continue; }
    for (int k = 1; k < len && i + k < end; k++)
      cp = (cp << 6) | ((unsigned char)m_impl->text.utf8[i + k] & 0x3F);
    i += len;
    if (cp < 0x20 || cp == 0x3000) continue;   /* 换行与全角空格不参与统计 */
    const int src = ttf_glyph_source(cp, m_impl->px);
    ++chars;
    if (src & 1) ++native;
    if (src & 2) ++builtin;
    if (src & 4) ++supplement;
    if (src & 8) ++cached;
    if (!src)
    {
      ++missing;
      if (badn < (int)sizeof(bad) - 12)
        badn += rt_snprintf(bad + badn, sizeof(bad) - badn, "%sU+%04X", badn ? " " : "",
                            (unsigned)cp);
    }
  }
  rt_kprintf("[glyphchk] page=%d px=%d chars=%d native=%d builtin=%d supplement=%d cached=%d missing=%d\n",
             (int)m_impl->page + 1, m_impl->px, chars, native, builtin, supplement, cached, missing);
  rt_kprintf("[glyphchk] psram free=%u KB largest=%u KB\n",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024));
  if (missing) rt_kprintf("[glyphchk] no source: %s\n", bad);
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
  excerpt_normalize_punct(s_excerpt);   /* older saved excerpts may still hold corner brackets */
  return s_excerpt;
}

static int imgdither_cmd(int argc, char **argv)
{
  if (argc < 2)
  {
    rt_kprintf("imgdither=%d (0=标定+误差扩散 1=标定不扩散 2=均匀量化)\n", s_img_dither);

    return 0;
  }
  const int v = atoi(argv[1]);
  s_img_dither = v < 0 ? 0 : (v > 2 ? 2 : v);
  rt_kprintf("imgdither=%d\n", s_img_dither);
  return 0;
}
MSH_CMD_EXPORT(imgdither_cmd, imgdither 0|1|2 - 插图抖动模式);

static int imgrefresh_cmd(int argc, char **argv)
{
  if (argc < 2)
  {
    rt_kprintf("imgrefresh=%d (0=GL16 差分 1=隐形全刷 2=GC16 全刷)\n", s_img_refresh);

    return 0;
  }
  const int v = atoi(argv[1]);
  s_img_refresh = v < 0 ? 0 : (v > 2 ? 2 : v);
  rt_kprintf("imgrefresh=%d\n", s_img_refresh);
  return 0;
}
MSH_CMD_EXPORT(imgrefresh_cmd, imgrefresh 0|1|2 - 带抖动插图的页走哪条刷新路径);
