#include "page_root.h"


#include "ui_covers.h"

#include <rtthread.h>
#include <rtdevice.h>
#include <time.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "EpubList/EpubList.h"
#include "EpubList/Epub.h"
#include "boards/battery/Battery.h"
#include "epub_screen.h"
#include "page_reader.h"
#include "page_reading_settings.h"
#include "page_album.h"
#include "overlay_quick.h"
#include "ui_settings.h"
#include "ui_board.h"

extern EpubListState epub_list_state;
extern int g_last_read_index;
extern void apply_saved_progress(void);
extern void save_reading_progress(void);

namespace
{
  // Root / Tab 控件 id
  const int ID_NAV_BASE = 1;      // 1..4 底栏
  const int ID_LIB_PREV = 10;
  const int ID_LIB_NEXT = 11;
  const int ID_HOME_CONTINUE = 12;
  const int ID_APP_BASE = 20;     // 首页应用图标（旧网格，保留编号）
  const int ID_SHELF_ROW_BASE = 60;  // 首页「最近在读」4 个封面
  const int ID_LIB_ROW_BASE = 100;

  const int ID_FILES_REFRESH = 1100;
  const int ID_FILES_ALBUM = 1104;
  const int ID_FILES_UP = 1101;
  const int ID_FILES_PREV = 1102;
  const int ID_FILES_NEXT = 1103;
  const int ID_FILES_ROW_BASE = 1110;

  const int ID_SET_ROW_BASE = 1210;
  const int ID_SET_COLD_MINUS = 1235;
  const int ID_SET_COLD_PLUS = 1236;
  const int ID_SET_WARM_MINUS = 1237;
  const int ID_SET_WARM_PLUS = 1238;

  int clamp_int(int v, int lo, int hi)
  {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
  }

  const char *refresh_mode_text(void)
  {
    int v = screen_get_full_refresh_period();
    static char buf[40];
    if (v < 0)
    {
      rt_snprintf(buf, sizeof(buf), "极速黑白");
    }
    else if (v == 0)
    {
      rt_snprintf(buf, sizeof(buf), "每次 GC16");
    }
    else
    {
      rt_snprintf(buf, sizeof(buf), "GL16 / 每%d次清屏", v);
    }
    return buf;
  }

  const char *sleep_text(int minutes)
  {
    static char buf[32];
    if (minutes <= 0)
    {
      rt_snprintf(buf, sizeof(buf), "不自动");
    }
    else if (minutes < 60)
    {
      rt_snprintf(buf, sizeof(buf), "%d 分钟", minutes);
    }
    else
    {
      rt_snprintf(buf, sizeof(buf), "%d 小时", minutes / 60);
    }
    return buf;
  }

  // 按像素宽度裁剪 UTF-8 文本，防止长书名/文件名溢出屏幕
  void draw_clipped(Renderer *r, int x, int y, int max_w, const char *text, bool bold = false)
  {
    char buf[160];
    int n = 0;
    int last_ok = 0;
    buf[0] = '\0';
    while (text[n] != '\0' && n < (int)sizeof(buf) - 4)
    {
      unsigned char c = (unsigned char)text[n];
      int len = 1;
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
      if (n + len >= (int)sizeof(buf) - 4) break;
      memcpy(buf + n, text + n, len);
      n += len;
      buf[n] = '\0';
      if (r->get_text_width(buf, bold) > max_w)
      {
        buf[last_ok] = '\0';
        break;
      }
      last_ok = n;
    }
    if (last_ok == 0)
    {
      buf[0] = '\0';
    }
    else if (text[last_ok] != '\0')
    {
      strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
    }
    ui_text(r, x, y, buf, bold);
  }

  void draw_clipped_gray(Renderer *r, int x, int y, int max_w, const char *text)
  {
    char buf[160];
    int n = 0;
    int last_ok = 0;
    buf[0] = '\0';
    while (text[n] != '\0' && n < (int)sizeof(buf) - 4)
    {
      unsigned char c = (unsigned char)text[n];
      int len = 1;
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
      if (n + len >= (int)sizeof(buf) - 4) break;
      memcpy(buf + n, text + n, len);
      n += len;
      buf[n] = '\0';
      if (r->get_text_width(buf) > max_w)
      {
        buf[last_ok] = '\0';
        break;
      }
      last_ok = n;
    }
    if (last_ok == 0)
    {
      buf[0] = '\0';
    }
    else if (text[last_ok] != '\0')
    {
      strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
    }
    ui_text_gray(r, x, y, buf, false, UiTheme::GRAY_TEXT);
  }
}

// ===========================================================================
// 书架
// ===========================================================================
static void draw_cover_initial(Renderer *r, int cx, int cy, int cover_w, int cover_h,
                                 int lh, const char *title)
  {
    char one[8];
    int len = 1;
    unsigned char c0 = (unsigned char)(title[0] ? title[0] : '?');
    if ((c0 & 0xE0) == 0xC0) len = 2;
    else if ((c0 & 0xF0) == 0xE0) len = 3;
    else if ((c0 & 0xF8) == 0xF0) len = 4;
    memcpy(one, title[0] ? title : "?", len);
    one[len] = '\0';
    r->set_text_fg(15);
    int ow = r->get_text_width(one);
    ui_text(r, cx + (cover_w - ow) / 2, cy + cover_h / 2 - lh / 2, one, true);
    r->set_text_fg(0);
  }

class LibraryTab
{
public:
  LibraryTab() : m_page(0), m_loaded(false) {}
  void invalidate() { m_loaded = false; }

  void enter(UiApp &app)
  {
    (void)app;
    ensureLoaded();
    int count = bookCount();
    if (count > 0)
    {
      m_page = epub_list_state.selected_item / m_rows;
      int max_page = (count - 1) / m_rows;
      if (m_page > max_page) m_page = max_page;
      if (m_page < 0) m_page = 0;
    }
  }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    ensureLoaded();
    /* 书架用灰框承托封面，需要灰阶；本页刷新走 GC16 全刷。 */
    ui_gray_begin();
    const int lh = renderer->get_line_height();
    const int count = bookCount();
    const int M = UiTheme::MARGIN;
    const int content_w = UiTheme::SCREEN_W - M * 2;

    int y = UiTheme::CONTENT_Y + 8;
    /* 英文眉题（LIBRARY）已移除：中文标题本身就是页面名，双语并列是旧设计的多余层 */
    int ty = y + 6;
    ui_text(renderer, M - 2, ty, "书架", false);

    int line_y = ty + lh + 10;
    /* 题头下不再画分割线：白纸+大留白本身就能分层，横线会把页面切成两截 */

    if (count == 0)
    {
      ui_text_gray(renderer, M, line_y + 24, "未找到 EPUB 文件", false, UiTheme::GRAY_TEXT);
      ui_text_gray(renderer, M, line_y + 24 + lh + 6, "请插入 TF 卡并把书放到根目录", false,
                   UiTheme::GRAY_TEXT_LIGHT);
      return;
    }

    // ---- 全部书籍 ----
    int list_label_y = line_y + 18;
    ui_text_tracked(renderer, M, list_label_y, "全部书籍", 2, false, UiTheme::GRAY_TEXT_LIGHT);

    // 翻页控件与"全部书籍"同行右侧
    {
      const int btn = 40;
      int bx2 = UiTheme::SCREEN_W - M - btn;
      int bx1 = bx2 - btn - 10;
      int by = list_label_y + (lh - btn) / 2;
      ui_round_stroke(renderer, bx1, by, btn, btn, btn / 2, 2);
      ui_round_stroke(renderer, bx2, by, btn, btn, btn / 2, 2);
      int gw = renderer->get_text_width("<");
      ui_text(renderer, bx1 + (btn - gw) / 2, by + (btn - lh) / 2, "<");
      ui_text(renderer, bx2 + (btn - gw) / 2, by + (btn - lh) / 2, ">");
      int pages = count > 0 ? (count + m_rows - 1) / m_rows : 1;
      char pg[24];
      rt_snprintf(pg, sizeof(pg), "%d / %d", m_page + 1, pages);
      int pw = renderer->get_text_width(pg);
      ui_text_gray(renderer, bx1 - pw - 14, by + (btn - lh) / 2, pg, false, UiTheme::GRAY_TEXT);
      g_ui_controls.add(bx1, by, btn, btn, ID_LIB_PREV, UI_CTL_TAP);
      g_ui_controls.add(bx2, by, btn, btn, ID_LIB_NEXT, UI_CTL_TAP);
    }

    /* ---- 4×3 灰框网格 ----
     * 与原型一致：浅灰承托框托住整片封面，白封面均匀铺在里面，没有隔板线。
     * 之前是长条列表（一行一本，一屏 8 本），信息密度低且每行都是同一种白卡。 */
    int list_y = list_label_y + lh + 10;
    int list_h = UiTheme::NAV_Y - 24 - list_y;
    const int COLS = 4, ROWS_N = 3;
    const int PER_PAGE = COLS * ROWS_N;

    m_rows = PER_PAGE;     /* 网格下一页 12 本，翻页逻辑沿用 m_rows */
    int pages = (count + PER_PAGE - 1) / PER_PAGE;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;

    /* 承托框 */
    ui_frame(renderer, M, list_y, content_w, list_h);

    const int PAD = 16, GAP = 12;
    const int cw = (content_w - PAD * 2 - GAP * (COLS - 1)) / COLS;
    const int ch = (list_h - PAD * 2 - GAP * (ROWS_N - 1)) / ROWS_N;

    int start = m_page * PER_PAGE;
    for (int i = 0; i < PER_PAGE; i++)
    {
      int index = start + i;
      if (index >= count) break;
      const EpubListItem &it = epub_list_state.epub_list[index];
      int col = i % COLS, row = i / COLS;
      int cx = M + PAD + col * (cw + GAP);
      int cy = list_y + PAD + row * (ch + GAP);

      /* 白封面：纸白底 + 1px 发丝 */
      ui_card(renderer, cx, cy, cw, ch);

      /* 封面内容：有图就缩放贴白底，没有就用首字 + 几何底纹 */
      int img_x = cx + 6, img_y = cy + 6;
      int img_w = cw - 12, img_h = ch - 34;
      if (!ui_cover_blit_fit(renderer, index, cx + 6, cy + 6, cw - 12, ch - 34,
                             &img_x, &img_y, &img_w, &img_h))
      {
        draw_cover_initial(renderer, cx + 6, cy + 6, cw - 12, ch - 34, lh, it.title);
      }

      /* 书名压在最下面一行，超宽截断 */
      draw_clipped(renderer, cx + 8, cy + ch - 26, cw - 16,
                   it.title[0] ? it.title : it.path,
                   index == epub_list_state.selected_item);

      if (index == epub_list_state.selected_item)
      {
        ui_round_stroke(renderer, cx, cy, cw, ch, UiTheme::RADIUS, 3);
      }
      g_ui_controls.add(cx, cy, cw, ch, ID_LIB_ROW_BASE + i, UI_CTL_TAP);
    }
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;
    int count = bookCount();

    if (id == ID_LIB_PREV)
    {
      if (m_page > 0) m_page--;
      return UiEventResult::HANDLED;
    }
    if (id == ID_LIB_NEXT)
    {
      int pages = count > 0 ? (count + m_rows - 1) / m_rows : 1;
      if (m_page + 1 < pages) m_page++;
      return UiEventResult::HANDLED;
    }
    if (id >= ID_LIB_ROW_BASE && id < ID_LIB_ROW_BASE + m_rows)
    {
      int index = m_page * m_rows + (id - ID_LIB_ROW_BASE);
      if (index >= 0 && index < count)
      {
        epub_list_state.selected_item = index;
        app.push(new PageReader(index));
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app;
    if (input.gesture == UiGesture::SWIPE_UP)
    {
      int pages = bookCount() > 0 ? (bookCount() + m_rows - 1) / m_rows : 1;
      if (m_page + 1 < pages) m_page++;
      return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_DOWN)
    {
      if (m_page > 0) m_page--;
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  static const int MAX_ROWS = 8;   /* 行高 96，内容区约可容 7 行 */
  int m_rows = 6;

  int bookCount() const
  {
    int n = epub_list_state.num_epubs;
    if (n < 0) n = 0;
    if (n > MAX_EPUB_LIST_SIZE) n = MAX_EPUB_LIST_SIZE;
    return n;
  }

  void ensureLoaded()
  {
    if (m_loaded) return;
    if (!epub_list_state.is_loaded)
    {
      Renderer *r = UiServices::renderer();
      if (r)
      {
        rt_kprintf("[shelf] scan start\n");
        EpubList *list = new EpubList(r, epub_list_state);
        if (list->load("/"))
        {
          list->load("/sdcard");   /* TF 卡（若挂载）追加扫描 */
          apply_saved_progress();
        }
        delete list;
        rt_kprintf("[shelf] scan done n=%d\n", epub_list_state.num_epubs);
      }
    }
    m_loaded = true;
  }

  int m_page;
  bool m_loaded;
};

// ===========================================================================
// 应用首页：时钟带 / 继续阅读 / 最近在读（三段式，8px 网格，对齐原型）
// ===========================================================================
namespace
{
/* 字号切换会清字形缓存，整页按字号分段绘制，结束时恢复基线字号。 */
inline void home_set_size(int px)
{
  if (epd_font_ft_get_size() != px) epd_font_ft_set_size(px);
}

/* baseline 定位：draw_text 的 y 语义是「行顶 + 行高」，这里换算成基线。 */
inline void home_text(Renderer *r, int x, int baseline, const char *s, bool bold, uint8_t fg)
{
  r->set_text_fg(fg);
  r->draw_text(x, baseline - r->get_line_height(), s, bold);
  r->set_text_fg(0);
}

inline void home_text_c(Renderer *r, int cx, int baseline, const char *s, bool bold, uint8_t fg)
{
  int w = r->get_text_width(s, bold);
  home_text(r, cx - w / 2, baseline, s, bold, fg);
}

/* 按当前字号截断到 max_w，尾部补省略号 */
inline void home_fit(Renderer *r, char *dst, size_t cap, const char *src, int max_w)
{
  int n = 0, last_ok = 0;
  dst[0] = '\0';
  while (src[n] != '\0' && n < (int)cap - 4)
  {
    unsigned char c = (unsigned char)src[n];
    int len = 1;
    if ((c & 0xE0) == 0xC0) len = 2;
    else if ((c & 0xF0) == 0xE0) len = 3;
    else if ((c & 0xF8) == 0xF0) len = 4;
    if (n + len >= (int)cap - 4) break;
    memcpy(dst + n, src + n, len);
    n += len;
    dst[n] = '\0';
    if (r->get_text_width(dst) > max_w)
    {
      dst[last_ok] = '\0';
      break;
    }
    last_ok = n;
  }
  if (last_ok == 0) dst[0] = '\0';
  else if (src[last_ok] != '\0') strncat(dst, "…", cap - strlen(dst) - 1);
}

/* 胶囊进度条：轨道 G11，已读深灰 G4 */
static void home_progress(Renderer *r, int x, int y, int w, int h, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  r->needs_gray(UiTheme::G_HAIR);
  ui_round_fill(r, x, y, w, h, h / 2, UiTheme::G_HAIR);
  int fw = w * pct / 100;
  if (fw > 0)
  {
    if (fw < h) fw = h;
    r->needs_gray(UiTheme::G_ACCENT);
    ui_round_fill(r, x, y, fw, h, h / 2, UiTheme::G_ACCENT);
  }
}

/* 环形进度：轨道 + 弧。逐 3° 打点，纯灰度，无 alpha。 */
static void home_ring(Renderer *r, int cx, int cy, int rad, int thick, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  const int dot = thick / 2;
  r->needs_gray(UiTheme::G_HAIR);
  for (int d = 0; d < 360; d += 3)
  {
    float a = (float)(d - 90) * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)(cosf(a) * rad), cy + (int)(sinf(a) * rad), dot,
                   UiTheme::G_HAIR);
  }
  if (pct <= 0) return;
  int span = 360 * pct / 100;
  r->needs_gray(UiTheme::G_ACCENT);
  for (int d = 0; d < span; d += 3)
  {
    float a = (float)(d - 90) * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)(cosf(a) * rad), cy + (int)(sinf(a) * rad), dot,
                   UiTheme::G_ACCENT);
  }
}

/* 白封面 + 细边；有图贴图，无图画首字 */
static void home_cover(Renderer *r, int index, const char *title,
                       int x, int y, int w, int h)
{
  int ix = x, iy = y, iw = w, ih = h;
  if (ui_cover_blit_fit(r, index, x, y, w, h, &ix, &iy, &iw, &ih)) return;
  ui_round_fill(r, x, y, w, h, UiTheme::R_XS, 255);
  ui_round_stroke(r, x, y, w, h, UiTheme::R_XS, 2);
  draw_cover_initial(r, x, y, w, h, r->get_line_height(), title);
}

static int book_pct(const EpubListItem &it)
{
  if (it.pages_in_current_section == 0) return 0;
  int p = (int)it.current_page * 100 / (int)it.pages_in_current_section;
  if (p < 0) p = 0;
  if (p > 100) p = 100;
  return p;
}

static const char *book_title(const EpubListItem &it)
{
  if (it.title[0]) return it.title;
  const char *slash = strrchr(it.path, '/');
  return slash ? slash + 1 : it.path;
}

/* 公历日期换算（epoch 秒 → 年月日），不依赖 newlib 的 localtime。 */
static void civil_from_days(long z, int *y, int *m, int *d)
{
  z += 719468;
  long era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long yy = (long)yoe + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  unsigned dd = doy - (153 * mp + 2) / 5 + 1;
  unsigned mm = mp < 10 ? mp + 3 : mp - 9;
  *y = (int)(yy + (mm <= 2));
  *m = (int)mm;
  *d = (int)dd;
}

static void home_now(int *hh, int *mm, int *mon, int *day, int *wd)
{
  static rt_device_t rtc = RT_NULL;
  static int looked = 0;
  if (!looked) { rtc = rt_device_find("rtc"); looked = 1; }
  time_t ts = 0;
  if (rtc)
  {
    rt_uint32_t raw = 0;
    if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) == RT_EOK) ts = (time_t)raw;
  }
  *hh = -1; *mm = 0; *mon = 0; *day = 0; *wd = 0;
  if (ts <= 0) return;
  long local = (long)ts + 8 * 3600;   /* 东八区 */
  long days = local / 86400;
  int sec = (int)(local % 86400);
  *hh = sec / 3600;
  *mm = (sec / 60) % 60;
  int yy = 0;
  civil_from_days(days, &yy, mon, day);
  *wd = (int)((days + 4) % 7);   /* 1970-01-01 是星期四 */
  if (*wd < 0) *wd += 7;
}
}  // namespace

class HomeTab
{
public:
  void invalidate() { m_loaded = false; }
  void setRoot(RootPage *root) { m_root = root; }

  void enter(UiApp &app)
  {
    (void)app;
    ensureLoaded();
  }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    ensureLoaded();
    /* 首页三块都吃灰阶（承托框 / 进度条 / 环），显式开启，本页走 GC16 全刷。 */
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);

    const int M = UiTheme::MARGIN;
    const int CW = UiTheme::SCREEN_W - M * 2;
    const int count = epub_list_state.num_epubs;
    const int saved_size = epd_font_ft_get_size();

    /* ---------------- 1. 时钟带 64..384 ---------------- */
    {
      const int TOP = 64, CH = 320;
      const int BIG = 104, hLabel = 16, hDate = 26;
      const int hTime = BIG * 76 / 100;
      const int gapA = 18, gapB = 26;
      const int DH = hLabel + gapA + hTime + gapB + hDate;
      const int y0 = TOP + (CH - DH) / 2;

      int hh = -1, mm = 0, mon = 0, day = 0, wd = 0;
      home_now(&hh, &mm, &mon, &day, &wd);

      home_set_size(16);
      home_text_c(renderer, UiTheme::SCREEN_W / 2, y0 + hLabel, "本地时间", false,
                  UiTheme::G_AUX);

      char tb[8];
      if (hh < 0) rt_snprintf(tb, sizeof(tb), "--:--");
      else rt_snprintf(tb, sizeof(tb), "%02d:%02d", hh, mm);
      home_set_size(BIG);
      home_text_c(renderer, UiTheme::SCREEN_W / 2, y0 + hLabel + gapA + hTime, tb, true, 0);

      static const char *kWd[7] = {"星期日", "星期一", "星期二", "星期三",
                                   "星期四", "星期五", "星期六"};
      char db[48];
      if (mon > 0) rt_snprintf(db, sizeof(db), "%d 月 %d 日 %s", mon, day, kWd[wd % 7]);
      else rt_snprintf(db, sizeof(db), "时间未同步");
      home_set_size(20);
      home_text_c(renderer, UiTheme::SCREEN_W / 2, y0 + DH - 4, db, false, UiTheme::G_ACCENT);
    }

    /* ---------------- 2. 继续阅读 404..628 ---------------- */
    {
      const int HY = 404, HH = 224;
      ui_frame(renderer, M, HY, CW, HH);
      const int inset = 12;
      const int cardx = M + inset, cardy = HY + inset;
      const int cardw = CW - inset * 2, cardh = HH - inset * 2;
      ui_card(renderer, cardx, cardy, cardw, cardh);

      const int pad = 16;
      const int ch2 = cardh - pad * 2;
      const int cw2 = ch2 * 70 / 100;
      const int cxx = cardx + pad, cyy = cardy + pad;

      int last = g_last_read_index;
      bool has_last = (last >= 0 && last < count);
      if (has_last)
      {
        const EpubListItem &it = epub_list_state.epub_list[last];
        home_cover(renderer, last, book_title(it), cxx, cyy, cw2, ch2);

        const int tx = cxx + cw2 + 26;
        const int ringR = 38;
        const int ringX = cardx + cardw - pad - ringR;
        int textW = ringX - ringR - 28 - tx;
        if (textW < 60) textW = 60;
        const int pct = book_pct(it);

        home_set_size(16);
        home_text(renderer, tx, cyy + 18, "继续阅读", false, UiTheme::G_AUX);

        home_set_size(26);
        char title[128];
        home_fit(renderer, title, sizeof(title), book_title(it), textW);
        home_text(renderer, tx, cyy + 58, title, true, 0);

        home_set_size(18);
        char sub[64];
        rt_snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页",
                    (int)it.current_section + 1, (int)it.current_page + 1);
        home_text(renderer, tx, cyy + 92, sub, false, UiTheme::G_ACCENT);

        int barW = textW < 280 ? textW : 280;
        home_progress(renderer, tx, cyy + 126, barW, 6, pct);

        home_set_size(16);
        char tail[32];
        rt_snprintf(tail, sizeof(tail), "本章已读 %d%%", pct);
        home_text(renderer, tx, cyy + 160, tail, false, UiTheme::G_AUX);

        home_ring(renderer, ringX, cardy + cardh / 2, ringR, 6, pct);
        home_set_size(18);
        char pb[8];
        rt_snprintf(pb, sizeof(pb), "%d%%", pct);
        home_text_c(renderer, ringX, cardy + cardh / 2 + 7, pb, true, 0);

        g_ui_controls.add(M, HY, CW, HH, ID_HOME_CONTINUE, UI_CTL_TAP);
      }
      else
      {
        home_set_size(20);
        home_text(renderer, cardx + 24, cardy + cardh / 2 - 12, "从书架选一本书开始阅读",
                  false, UiTheme::G_AUX);
        home_set_size(16);
        home_text(renderer, cardx + 24, cardy + cardh / 2 + 26, "点下方「书架」扫描 TF 卡",
                  false, UiTheme::G_HAIR);
      }
    }

    /* ---------------- 3. 最近在读 648..916 ---------------- */
    {
      const int SY = 648, SH = 268;
      ui_frame(renderer, M, SY, CW, SH);

      const int spad = 24;
      home_set_size(20);
      home_text(renderer, M + spad, SY + 34, "最近在读", true, 0);

      home_set_size(16);
      char note[32];
      rt_snprintf(note, sizeof(note), "共 %d 本", count > 0 ? count : 0);
      int nw = renderer->get_text_width(note);
      home_text(renderer, M + CW - spad - nw, SY + 35, note, false, UiTheme::G_AUX);

      const int gap = 30;
      const int innerW = CW - spad * 2;
      const int cw3 = (innerW - gap * 3) / 4;
      int ch3 = cw3 * 10 / 8;
      if (ch3 > 150) ch3 = 150;
      const int cy0 = SY + 44;

      /* 优先「读过但没读完」的书，再补其它，最多 4 本 —— 与原型 shelfBooks 同规则 */
      for (int k = 0; k < 4; k++) m_shelf_pick[k] = -1;
      int *pick = m_shelf_pick;
      int np = 0;
      for (int i = 0; i < count && np < 4; i++)
      {
        const EpubListItem &it = epub_list_state.epub_list[i];
        int p = book_pct(it);
        if (p > 0 && p < 100) pick[np++] = i;
      }
      for (int i = 0; i < count && np < 4; i++)
      {
        bool dup = false;
        for (int k = 0; k < np; k++) if (pick[k] == i) dup = true;
        if (!dup) pick[np++] = i;
      }

      if (np == 0)
      {
        home_set_size(18);
        home_text(renderer, M + spad, cy0 + 40, "书架还是空的", false, UiTheme::G_AUX);
      }

      for (int k = 0; k < np; k++)
      {
        const int idx = pick[k];
        const EpubListItem &it = epub_list_state.epub_list[idx];
        const int bx = M + spad + k * (cw3 + gap);
        const int pct = book_pct(it);

        home_cover(renderer, idx, book_title(it), bx, cy0, cw3, ch3);

        home_set_size(16);
        char tname[64];
        home_fit(renderer, tname, sizeof(tname), book_title(it), cw3);
        home_text(renderer, bx, cy0 + ch3 + 30, tname, true, 0);

        home_progress(renderer, bx, cy0 + ch3 + 44, cw3 - 44, 4, pct);

        home_set_size(14);
        char pb[8];
        rt_snprintf(pb, sizeof(pb), "%d%%", pct);
        int pw = renderer->get_text_width(pb);
        home_text(renderer, bx + cw3 - pw, cy0 + ch3 + 52, pb, false, UiTheme::G_AUX);

        g_ui_controls.add(bx, cy0, cw3, ch3 + 64, ID_SHELF_ROW_BASE + k, UI_CTL_TAP);
      }
    }

    /* 恢复基线字号：状态栏/底栏依赖 line_height 做垂直居中 */
    epd_font_ft_set_size(saved_size);
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_HOME_CONTINUE)
    {
      int count = epub_list_state.num_epubs;
      int last = g_last_read_index;
      if (last >= 0 && last < count)
      {
        epub_list_state.selected_item = last;
        app.push(new PageReader(last));
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_SHELF_ROW_BASE && id < ID_SHELF_ROW_BASE + 4)
    {
      /* 最近在读点封面直接进那本书（不做二次确认，与原型一致） */
      int k = id - ID_SHELF_ROW_BASE;
      if (m_shelf_pick[k] >= 0 && m_shelf_pick[k] < epub_list_state.num_epubs)
      {
        epub_list_state.selected_item = m_shelf_pick[k];
        app.push(new PageReader(m_shelf_pick[k]));
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app; (void)input;
    return UiEventResult::IGNORED;
  }

private:
  void ensureLoaded()
  {
    /* 首页只读 epub_list_state（书架扫描时填充），不主动扫卡：
     * 开机秒进系统，扫描推迟到用户点「书架」。 */
    m_loaded = true;
  }

  bool m_loaded = false;
  RootPage *m_root = nullptr;
  int m_shelf_pick[4] = {-1, -1, -1, -1};
};


// ===========================================================================
// 文件管理：只浏览 TF 卡（/sdcard），机身内部存储的根目录不对用户开放
// ===========================================================================
static const char kFilesRoot[] = "/sdcard";

class FilesTab
{
public:
  void invalidate() { m_loaded = false; }
  FilesTab() : m_count(0), m_page(0), m_loaded(false), m_no_card(false)
  {
    strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = '\0';
  }

  void enter(UiApp &app)
  {
    (void)app;
    rescan();
  }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    if (!m_loaded) rescan();

    const int lh = renderer->get_line_height();
    const int M = UiTheme::MARGIN;
    const int content_w = UiTheme::SCREEN_W - M * 2;
    int y = UiTheme::CONTENT_Y + 8;

    /* 英文眉题（STORAGE）已移除 */
    int ty = y + 6;
    ui_text(renderer, M - 2, ty, "存储", false);

    // 右侧 ghost 胶囊：刷新 / 上级
    const int pill_h = lh + 8 < 44 ? 44 : lh + 8;
    int pw = renderer->get_text_width("刷新") + 32;
    int bx = UiTheme::SCREEN_W - M - pw;
    int by = ty + (lh - pill_h) / 2;
    ui_round_stroke(renderer, bx, by, pw, pill_h, UiTheme::R_MD, 2);
    {
      int tw = renderer->get_text_width("刷新");
      ui_text(renderer, bx + (pw - tw) / 2, by + (pill_h - lh) / 2, "刷新");
    }
    g_ui_controls.add(bx, by, pw, pill_h, ID_FILES_REFRESH, UI_CTL_TAP);

    if (strcmp(m_path, kFilesRoot) != 0)
    {
      int uw = renderer->get_text_width("上级") + 32;
      int ux = bx - uw - 10;
      ui_round_stroke(renderer, ux, by, uw, pill_h, UiTheme::R_MD, 2);
      int tw = renderer->get_text_width("上级");
      ui_text(renderer, ux + (uw - tw) / 2, by + (pill_h - lh) / 2, "上级");
      g_ui_controls.add(ux, by, uw, pill_h, ID_FILES_UP, UI_CTL_TAP);
      bx = ux;
    }
    {
      /* 相册入口：首页改版后应用宫格不再存在，图片浏览放到「文件」页首行 */
      int aw = renderer->get_text_width("相册") + 32;
      int ax = bx - aw - 10;
      ui_round_stroke(renderer, ax, by, aw, pill_h, UiTheme::R_MD, 2);
      int tw = renderer->get_text_width("相册");
      ui_text(renderer, ax + (aw - tw) / 2, by + (pill_h - lh) / 2, "相册");
      g_ui_controls.add(ax, by, aw, pill_h, ID_FILES_ALBUM, UI_CTL_TAP);
      bx = ax;
    }

    // 路径（灰色，裁剪）；卡根目录显示为 "SD 卡 /"，子目录只显示卡内相对路径
    int py = ty + lh + 10;
    const char *shown = (strcmp(m_path, kFilesRoot) == 0) ? "SD 卡 /"
                                                            : m_path + sizeof(kFilesRoot) - 1;
    draw_clipped_gray(renderer, M, py, bx - M - 12, shown);

    int line_y = py + lh + 10;
    /* 题头下不再画分割线：白纸+大留白本身就能分层，横线会把页面切成两截 */

    int pages = m_count > 0 ? (m_count + m_rows - 1) / m_rows : 1;
    char pg[24];
    rt_snprintf(pg, sizeof(pg), "%d / %d", m_page + 1, pages);
    int pgw = renderer->get_text_width(pg);
    ui_text_gray(renderer, UiTheme::SCREEN_W - M - pgw, line_y + 12, pg, false,
                 UiTheme::GRAY_TEXT_LIGHT);

    int list_y = line_y + 12 + lh + 8;
    int list_h = UiTheme::NAV_Y - 24 - list_y;
        int needed = lh * 2 + 18;
    m_rows = list_h / needed;
    if (m_rows > MAX_ROWS) m_rows = MAX_ROWS;
    if (m_rows < 3) m_rows = 3;
    int row_h = list_h / m_rows;
    if (row_h < 44) row_h = 44;

    /* 与首页/书架同一套分层：灰框承托 + 每行白卡（不再是白纸上一堆描边） */
    ui_gray_begin();
    ui_frame(renderer, M, list_y, content_w, list_h);

    if (m_count == 0)
    {
      ui_text_gray(renderer, M + 20, list_y + 24, m_no_card ? "SD 卡不可用" : "目录为空", false,
                   UiTheme::GRAY_TEXT);
      return;
    }

    const int ROW_PAD = 10;
    for (int row = 0; row < m_rows; row++)
    {
      int index = m_page * m_rows + row;
      if (index >= m_count) break;
      Entry &e = m_entries[index];
      int ry = list_y + ROW_PAD + row * row_h;

      ui_card(renderer, M + ROW_PAD, ry, content_w - ROW_PAD * 2, row_h - ROW_PAD);

      // 缩略块：目录=描边文件夹，文件=黑底首字
      int tw = row_h * 3 / 4;
      if (tw > 50) tw = 50;
      int th = row_h - 16;
      int cx = M;
      int cy = ry + (row_h - th) / 2;
      if (e.dir)
      {
        ui_round_stroke(renderer, cx, cy, tw, th, 4, 2);
        // 文件夹小图标
        renderer->fill_rect(cx + tw / 2 - 11, cy + th / 2 - 8, 22, 3, 0);
        renderer->fill_rect(cx + tw / 2 - 11, cy + th / 2 - 5, 3, 13, 0);
        renderer->fill_rect(cx + tw / 2 + 8, cy + th / 2 - 5, 3, 13, 0);
        renderer->fill_rect(cx + tw / 2 - 8, cy + th / 2 + 8, 16, 3, 0);
      }
      else
      {
        renderer->fill_rect(cx, cy, tw, th, 0);
        renderer->fill_rect(cx, cy, 4, th, 255);
        char one[8];
        int len = 1;
        unsigned char c0 = (unsigned char)e.name[0];
        if ((c0 & 0xE0) == 0xC0) len = 2;
        else if ((c0 & 0xF0) == 0xE0) len = 3;
        else if ((c0 & 0xF8) == 0xF0) len = 4;
        memcpy(one, e.name, len);
        one[len] = '\0';
        renderer->set_text_fg(15);
        int ow = renderer->get_text_width(one);
        ui_text(renderer, cx + (tw - ow) / 2, cy + (th - lh) / 2, one, false);
        renderer->set_text_fg(0);
      }

      int tx = cx + tw + 20;
      int max_w = UiTheme::SCREEN_W - M - tx - 30;
      draw_clipped(renderer, tx, ry + 6, max_w, e.name, false);

      char sub[48];
      if (e.dir)
      {
        rt_snprintf(sub, sizeof(sub), "目录");
      }
      else
      {
        rt_snprintf(sub, sizeof(sub), "%u KB", (unsigned)((e.size + 1023) / 1024));
      }
      int sub_y = ry + row_h - lh - 6;
      if (sub_y >= ry + 6 + lh + 2 && sub_y + lh <= ry + row_h)
      {
        ui_text_gray(renderer, tx, sub_y, sub, false, UiTheme::GRAY_TEXT);
      }

      ui_chevron(renderer, UiTheme::SCREEN_W - M - 10, ry + row_h / 2 - 7, 7);

      if (row > 0)
      {
        ui_hairline(renderer, tx, ry, UiTheme::SCREEN_W - M - tx);
      }
      g_ui_controls.add(M, ry, content_w, row_h, ID_FILES_ROW_BASE + row, UI_CTL_TAP);
    }
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;

    if (id == ID_FILES_ALBUM)
    {
      app.push(new PageAlbum());
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_REFRESH)
    {
      rescan();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_UP)
    {
      goUp();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_PREV)
    {
      if (m_page > 0) m_page--;
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_NEXT)
    {
      int pages = m_count > 0 ? (m_count + m_rows - 1) / m_rows : 1;
      if (m_page + 1 < pages) m_page++;
      return UiEventResult::HANDLED;
    }
    if (id >= ID_FILES_ROW_BASE && id < ID_FILES_ROW_BASE + m_rows)
    {
      int index = m_page * m_rows + (id - ID_FILES_ROW_BASE);
      if (index >= 0 && index < m_count)
      {
        Entry &e = m_entries[index];
        if (e.dir)
        {
          enterDir(e.name);
        }
        else
        {
          int n = strlen(e.name);
          if (n > 5 && !strcasecmp(e.name + n - 5, ".epub"))
          {
            char full[256];
            joinPath(full, sizeof(full), e.name);
            openEpub(app, full);
          }
        }
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app;
    if (input.gesture == UiGesture::SWIPE_UP)
    {
      int pages = m_count > 0 ? (m_count + m_rows - 1) / m_rows : 1;
      if (m_page + 1 < pages) m_page++;
      return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_DOWN)
    {
      if (m_page > 0) m_page--;
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  static const int MAX_ROWS = 6;
  int m_rows = 6;
  static const int MAX_ENTRIES = 64;

  struct Entry
  {
    char name[96];
    uint8_t dir;
    uint32_t size;
  };

  void joinPath(char *out, int cap, const char *name) const
  {
    rt_snprintf(out, cap, "%s/%s", m_path, name);
  }

  static int entry_cmp(const Entry &a, const Entry &b)
  {
    if (a.dir != b.dir)
    {
      return a.dir ? -1 : 1;
    }
    return strcasecmp(a.name, b.name);
  }

  void rescan()
  {
    m_count = 0;
    m_page = 0;
    m_loaded = true;

    DIR *dir = opendir(m_path);
    if (!dir)
    {
      m_no_card = true;
      return;
    }
    m_no_card = false;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL)
    {
      if (ent->d_name[0] == '.')
      {
        continue;
      }
      if (m_count >= MAX_ENTRIES)
      {
        break;
      }
      Entry &e = m_entries[m_count];
      memset(&e, 0, sizeof(e));
      strncpy(e.name, ent->d_name, sizeof(e.name) - 1);
      e.dir = (ent->d_type == DT_DIR) ? 1 : 0;
      if (!e.dir)
      {
        char full[256];
        joinPath(full, sizeof(full), e.name);
        struct stat st;
        if (stat(full, &st) == 0)
        {
          e.size = (uint32_t)st.st_size;
        }
      }
      m_count++;
    }
    closedir(dir);

    for (int i = 1; i < m_count; i++)
    {
      Entry key = m_entries[i];
      int j = i - 1;
      while (j >= 0 && entry_cmp(m_entries[j], key) > 0)
      {
        m_entries[j + 1] = m_entries[j];
        j--;
      }
      m_entries[j + 1] = key;
    }
  }

  void enterDir(const char *name)
  {
    char next[160];
    rt_snprintf(next, sizeof(next), "%s/%s", m_path, name);
    strncpy(m_path, next, sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = '\0';
    rescan();
  }

  /* 只能在卡内移动：到达卡根目录后不再向上 */
  void goUp()
  {
    if (!strcmp(m_path, kFilesRoot))
    {
      return;
    }
    char *slash = strrchr(m_path, '/');
    if (!slash || (size_t)(slash - m_path) <= sizeof(kFilesRoot) - 1)
    {
      strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
      m_path[sizeof(m_path) - 1] = '\0';
    }
    else
    {
      *slash = '\0';
    }
    rescan();
  }

  void openEpub(UiApp &app, const char *full)
  {
    int index = -1;
    for (int i = 0; i < epub_list_state.num_epubs; i++)
    {
      if (!strcmp(epub_list_state.epub_list[i].path, full))
      {
        index = i;
        break;
      }
    }
    if (index < 0)
    {
      if (epub_list_state.num_epubs >= MAX_EPUB_LIST_SIZE)
      {
        rt_kprintf("[ui] shelf full, cannot add %s\n", full);
        return;
      }
      Epub epub(full);
      if (!epub.load())
      {
        rt_kprintf("[ui] failed to open %s\n", full);
        return;
      }
      index = epub_list_state.num_epubs++;
      EpubListItem &it = epub_list_state.epub_list[index];
      memset(&it, 0, sizeof(it));
      strncpy(it.path, full, MAX_PATH_SIZE - 1);
      std::string title = replace_html_entities(epub.get_title());
      strncpy(it.title, title.c_str(), MAX_TITLE_SIZE - 1);
      epub_list_state.selected_item = index;
    }
    app.push(new PageReader(index));
  }

  Entry m_entries[MAX_ENTRIES];
  int m_count;
  int m_page;
  bool m_loaded;
  bool m_no_card;
  char m_path[128];
};

// ===========================================================================
// 系统设置
// ===========================================================================
class SettingsTab
{
public:
  SettingsTab() {}

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    /* 设置页用单个灰框承托所有分组，白卡逐行嵌入，与首页/书架同一套层级。
     * 底栏/状态栏由 RootPage 在 ui_gray_end() 后绘制，不吃灰阶。 */
    ui_gray_begin();
    const rt_tick_t ts0 = rt_tick_get();
    const int lh = renderer->get_line_height();
    const int M = UiTheme::MARGIN;
    const int content_w = UiTheme::SCREEN_W - M * 2;
    int y = UiTheme::CONTENT_Y + 8;

    int ty = y + 6;
    ui_text(renderer, M - 2, ty, "设置", false);
    int line_y = ty + lh + 10;
    /* 题头下不再画分割线：白纸+大留白本身就能分层，横线会把页面切成两截 */

    static const int kRowsPerGroup[3] = {4, 1, 4};
    static const char *kGroupNames[3] = {"显示与系统", "阅读", "光与设备"};
    // 大字号时收紧组间距/卡内边距，保证 9 行不压到底栏
    const bool tight = (lh > 44);
    const int pad = tight ? 2 : 8;
    const int gap = tight ? 8 : 12;
    const int hdr_gap = tight ? 4 : 8;

    int start = line_y + 14;
    int header_block = 3 * (lh + hdr_gap);
    int card_pads = 3 * pad * 2;
    int avail = UiTheme::NAV_Y - 8 - start - header_block - card_pads - 2 * gap;
    int row_h = avail / 9;
    if (row_h < lh) row_h = lh;

    /* 白卡行：左右各内缩 10px，行高预留 10px 作卡间隙 */
    const int row_x = M + 10;
    const int row_w = content_w - 20;
    const int row_hh = row_h - 10;
    const int row_off = 5;

    int gy = start;

    /* 单块灰框承托三个分组（组标题 + 行卡），框外留 6px 顶部呼吸 */
    {
      const int list_y = start - 6;
      const int list_h = UiTheme::NAV_Y - 24 - list_y;
      ui_frame(renderer, M, list_y, content_w, list_h);
    }

    // ---- 组 1：显示与系统 ----
    ui_text_tracked(renderer, M + 12, gy, kGroupNames[0], 2, false, UiTheme::GRAY_TEXT_LIGHT);
    int card_y = gy + lh + hdr_gap;
    int card_h = pad * 2 + kRowsPerGroup[0] * row_h;

    int ry = card_y + pad + row_off;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "刷新模式", refresh_mode_text());
    g_ui_controls.add(row_x, ry, row_w, row_hh, ID_SET_ROW_BASE + R_REFRESH, UI_CTL_TAP);

    ry += row_h;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "自动休眠",
                   sleep_text(screen_get_timeout_shutdown_minutes()));
    g_ui_controls.add(row_x, ry, row_w, row_hh, ID_SET_ROW_BASE + R_SLEEP, UI_CTL_TAP);

    char bt[32];
    if (!bluetooth_ui_enabled)
      rt_snprintf(bt, sizeof(bt), "关");
    else if (g_bluetooth_connected)
      rt_snprintf(bt, sizeof(bt), "已连接");
    else
      rt_snprintf(bt, sizeof(bt), "未连接");
    ry += row_h;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "蓝牙", bt);
    g_ui_controls.add(row_x, ry, row_w, row_hh, ID_SET_ROW_BASE + R_BT, UI_CTL_TAP);

    ry += row_h;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "立即全刷", "清除残影", false);
    g_ui_controls.add(row_x, ry, row_w, row_hh, ID_SET_ROW_BASE + R_FULL, UI_CTL_TAP);

    gy = card_y + card_h + gap;
    const rt_tick_t ts1 = rt_tick_get();

    // ---- 组 2：阅读 ----
    ui_text_tracked(renderer, M + 12, gy, kGroupNames[1], 2, false, UiTheme::GRAY_TEXT_LIGHT);
    card_y = gy + lh + hdr_gap;
    card_h = pad * 2 + kRowsPerGroup[1] * row_h;
    ry = card_y + pad + row_off;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "阅读排版", "字号 · 行距 · 边距", false);
    g_ui_controls.add(row_x, ry, row_w, row_hh,
                      ID_SET_ROW_BASE + R_READING, UI_CTL_TAP);

    gy = card_y + card_h + gap;

    // ---- 组 3：光与设备 ----
    ui_text_tracked(renderer, M + 12, gy, kGroupNames[2], 2, false, UiTheme::GRAY_TEXT_LIGHT);
    card_y = gy + lh + hdr_gap;
    card_h = pad * 2 + kRowsPerGroup[2] * row_h;

    ry = card_y + pad + row_off;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_light_row(renderer, ry, row_hh, "冷光", ui_settings().cold,
                   ID_SET_COLD_MINUS, ID_SET_COLD_PLUS);

    ry += row_h;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_light_row(renderer, ry, row_hh, "暖光", ui_settings().warm,
                   ID_SET_WARM_MINUS, ID_SET_WARM_PLUS);

    Battery *b = UiServices::battery();
    char hw[96];
    rt_snprintf(hw, sizeof(hw), "电量 %d%% · %d℃", b ? b->get_percentage() : -1,
                ui_board_panel_temperature());
    ry += row_h;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "硬件", hw);

    ry += row_h;
    ui_card(renderer, row_x, ry, row_w, row_hh);
    draw_value_row(renderer, ry, row_hh, "关于", "BookReader · bc_601", false);
    const rt_tick_t ts2 = rt_tick_get();
    rt_kprintf("setdraw: hdr+g1=%dms g2+g3=%dms\n", (int)(ts1 - ts0), (int)(ts2 - ts1));
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;

    if (id == ID_SET_COLD_MINUS || id == ID_SET_WARM_MINUS ||
        id == ID_SET_COLD_PLUS || id == ID_SET_WARM_PLUS)
    {
      int delta = (id == ID_SET_COLD_PLUS || id == ID_SET_WARM_PLUS) ? 10 : -10;
      if (id == ID_SET_COLD_MINUS || id == ID_SET_COLD_PLUS)
      {
        ui_settings().cold = clamp_int(ui_settings().cold + delta, 0, 100);
      }
      else
      {
        ui_settings().warm = clamp_int(ui_settings().warm + delta, 0, 100);
      }
      ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
      ui_settings_save();
      return UiEventResult::HANDLED;
    }

    if (id < ID_SET_ROW_BASE)
    {
      return UiEventResult::IGNORED;
    }

    switch (id - ID_SET_ROW_BASE)
    {
    case R_REFRESH:
      screen_cycle_full_refresh_period(true);
      ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
      screen_save_full_refresh_period();
      break;
    case R_SLEEP:
    {
      static const int opts[] = {0, 5, 10, 15, 30, 60};
      int cur = screen_get_timeout_shutdown_minutes();
      int next = opts[0];
      for (int i = 0; i < (int)(sizeof(opts) / sizeof(opts[0])); i++)
      {
        if (opts[i] == cur)
        {
          next = opts[(i + 1) % (int)(sizeof(opts) / sizeof(opts[0]))];
          break;
        }
      }
      ui_settings().timeout_min = next;
      screen_init(next);
      ui_settings_save();
      break;
    }
    case R_BT:
      bluetooth_pending_toggle = true;
      break;
    case R_READING:
      app.push(new ReadingSettingsPage());
      break;
    case R_FULL:
      ui_board_epd_request_full();
      app.markDirty();   /* 立即触发一次 GC16 全刷 */
      break;
    default:
      break;
    }
    return UiEventResult::HANDLED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app; (void)input;
    return UiEventResult::IGNORED;
  }

private:
  enum
  {
    R_REFRESH = 0,
    R_SLEEP,
    R_BT,
    R_READING,
    R_FULL,
    R_HARDWARE,
    R_ABOUT
  };

  void draw_value_row(Renderer *r, int y, int h, const char *label, const char *value,
                      bool with_line = true)
  {
    const int M = UiTheme::MARGIN;
    int lh = r->get_line_height();
    int ty = y + (h - lh) / 2;
    ui_text(r, M + 24, ty, label);
    int vw = r->get_text_width(value);
    ui_text_gray(r, UiTheme::SCREEN_W - M - 24 - vw, ty, value, false, UiTheme::GRAY_TEXT);
    if (with_line)
    {
      ui_hairline(r, M + 24, y + h - 1, UiTheme::SCREEN_W - 2 * M - 48);
    }
  }

  void draw_light_row(Renderer *r, int y, int h, const char *label, int value,
                      int minus_id, int plus_id, bool with_line = true)
  {
    const int M = UiTheme::MARGIN;
    int lh = r->get_line_height();
    int ty = y + (h - lh) / 2;
    ui_text(r, M + 24, ty, label);

    int d = h - 14;
    if (d > 40) d = 40;
    if (d < 30) d = 30;
    int px = UiTheme::SCREEN_W - M - 24 - d;
    int mx = px - d - 28;
    int by = y + (h - d) / 2;

    char vbuf[16];
    rt_snprintf(vbuf, sizeof(vbuf), "%d", value);
    int vw = r->get_text_width(vbuf);
    ui_text(r, mx - 18 - vw, ty, vbuf);

    ui_round_stroke(r, mx, by, d, d, d / 2, 2);
    ui_round_stroke(r, px, by, d, d, d / 2, 2);
    {
      int mw = r->get_text_width("-");
      int pwt = r->get_text_width("+");
      ui_text(r, mx + (d - mw) / 2, by + (d - lh) / 2, "-");
      ui_text(r, px + (d - pwt) / 2, by + (d - lh) / 2, "+");
    }

    g_ui_controls.add(mx, by, d, d, minus_id, UI_CTL_TAP);
    g_ui_controls.add(px, by, d, d, plus_id, UI_CTL_TAP);
    if (with_line)
    {
      ui_hairline(r, M + 24, y + h - 1, UiTheme::SCREEN_W - 2 * M - 48);
    }
  }
};

// ===========================================================================
// RootPage
// ===========================================================================
RootPage::RootPage() : m_tab(0)
{
  m_home = new HomeTab();
  m_home->setRoot(this);
  m_lib = new LibraryTab();
  m_files = new FilesTab();
  m_settings = new SettingsTab();
}

RootPage::~RootPage()
{
  delete m_home;
  delete m_lib;
  delete m_files;
  delete m_settings;
}

void RootPage::enter(UiApp &app)
{
  app.resetMargins();
  m_home->enter(app);
}

void RootPage::onStorageExit()
{
  /* P1-3：USB 期间 PC 可能增删书，复位全局加载标志，
   * 否则 ensureLoaded 判 is_loaded 仍 true 跳过重扫，书架停留在旧列表。 */
  epub_list_state.is_loaded = false;
  /* P1-4：索引→书映射可能变化，封面缓存全部失效 */
  ui_covers_invalidate();
  m_home->invalidate();
  m_lib->invalidate();
  m_files->invalidate();
}

void RootPage::switchTab(UiApp &app, int tab)
{
  if (tab < 0) tab = 0;
  if (tab > UiTheme::TAB_COUNT - 1) tab = UiTheme::TAB_COUNT - 1;
  m_tab = tab;
  switch (tab)
  {
  case 0: m_home->enter(app); break;
  case 1: m_lib->enter(app); break;
  case 2: m_files->enter(app); break;
  default: break;
  }
  app.requestGl16();   /* 大面积内容变化：GL16 灰阶差分清残影，不闪 */
  app.markDirty();
}

void RootPage::draw(UiApp &app, Renderer *renderer)
{
  const rt_tick_t tr0 = rt_tick_get();
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  const rt_tick_t tr1 = rt_tick_get();

  switch (m_tab)
  {
  case 0: m_home->draw(app, renderer); break;
  case 1: m_lib->draw(app, renderer); break;
  case 2: m_files->draw(app, renderer); break;
  case 3: m_settings->draw(app, renderer); break;
  default: break;
  }
  const rt_tick_t tr2 = rt_tick_get();

  /* 底栏与状态栏必须用纯黑白：它们紧贴屏幕边缘且高频局刷，
   * 一旦吃灰阶就会整屏 GC16 黑闪，且底部行末会被带灰（见底栏注释）。 */
  ui_gray_end();
  ui_draw_status_bar(renderer);
  ui_draw_bottom_nav(renderer, m_tab);
  const rt_tick_t tr3 = rt_tick_get();
  rt_kprintf("rootdraw: clear=%dms tab=%dms bar=%dms\n",
             (int)(tr1 - tr0), (int)(tr2 - tr1), (int)(tr3 - tr2));

  for (int i = 0; i < UiTheme::TAB_COUNT; i++)
  {
    int x, y, w, h;
    ui_get_bottom_nav_rect(i, x, y, w, h);
    g_ui_controls.add(x, y, w, h, ID_NAV_BASE + i, UI_CTL_TAP);
  }
}

UiEventResult RootPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  if (id >= ID_NAV_BASE && id < ID_NAV_BASE + UiTheme::TAB_COUNT)
  {
    switchTab(app, id - ID_NAV_BASE);
    return UiEventResult::HANDLED;
  }

  switch (m_tab)
  {
  case 0: return m_home->onControl(app, id, gesture, x, y);
  case 1: return m_lib->onControl(app, id, gesture, x, y);
  case 2: return m_files->onControl(app, id, gesture, x, y);
  case 3: return m_settings->onControl(app, id, gesture, x, y);
  default: return UiEventResult::IGNORED;
  }
}

UiEventResult RootPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN && input.start_y < UiTheme::STATUS_H)
  {
    app.push(new QuickPanelPage());
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_LEFT)
  {
    switchTab(app, m_tab + 1);
    return UiEventResult::HANDLED;
  }
  if (input.gesture == UiGesture::SWIPE_RIGHT)
  {
    switchTab(app, m_tab - 1);
    return UiEventResult::HANDLED;
  }

  switch (m_tab)
  {
  case 0: return m_home->onInput(app, input);
  case 1: return m_lib->onInput(app, input);
  case 2: return m_files->onInput(app, input);
  case 3: return m_settings->onInput(app, input);
  default: return UiEventResult::IGNORED;
  }
}
