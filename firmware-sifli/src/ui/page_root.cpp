#include "page_root.h"


#include "ui_covers.h"
#include "kk_ui.h"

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
  const int ID_LIB_RESCAN = 13;
  const int ID_LIB_PAGE_BASE = 140;
  const int ID_LIB_VIEW = 14;
  const int ID_APP_BASE = 20;     // 首页应用图标（旧网格，保留编号）
  const int ID_SHELF_ROW_BASE = 60;  // 首页「最近在读」4 个封面
  const int ID_LIB_ROW_BASE = 100;

  const int ID_FILES_REFRESH = 1100;
  const int ID_FILES_ALBUM = 1104;
  const int ID_FILES_UP = 1101;
  const int ID_FILES_PREV = 1102;
  const int ID_FILES_NEXT = 1103;
  const int ID_FILES_ROW_BASE = 1110;
  const int ID_FILES_BACK = 1130;
  const int ID_FILES_CAT_BASE = 1120;
  const int ID_FILES_USB = 1140;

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
/* 书架扫描目录候选（用户可切换） */
static const char *kShelfPaths[] = {"/sdcard/Documents", "/sdcard/Books",
                                    "/sdcard/books", "/sdcard", "/"};
static const int kShelfPathCount = sizeof(kShelfPaths) / sizeof(kShelfPaths[0]);

/* 后台扫描（定义在本文件后部）：管理页/书架按钮只触发异步扫描。 */
namespace {
void shelf_scan_start(void);
extern volatile int s_scan_phase;
}

static void draw_cover_initial(Renderer *r, int cx, int cy, int cover_w, int cover_h,
                                 int lh, const char *title)
{
    /* 无封面：白底 + 黑框，书名按封面宽度自动折行铺满（放不下截断加省略号）。
     * 字号随封面尺寸分档（书架网格用 18px，之前 28px 放不下）。 */
    ui_round_fill(r, cx, cy, cover_w, cover_h, Kk::R_XS, Kk::PAPER);
    ui_round_stroke(r, cx, cy, cover_w, cover_h, Kk::R_XS, 2, Kk::INK);
    if (!title || !title[0]) title = "?";
    int saved_px = epd_font_ft_get_size();
    int px = cover_w >= 220 ? 24 : cover_w >= 130 ? 18 : cover_w >= 90 ? 16 : 12;
    if (px != saved_px) epd_font_ft_set_size(px);
    lh = r->get_line_height();
    if (lh < 8) lh = 8;
    const int pad = cover_w >= 100 ? 8 : 4;
    const int inner_w = cover_w - pad * 2;
    const int max_lines = (cover_h - pad * 2) / lh;
    if (inner_w <= 8 || max_lines <= 0)
    {
      if (saved_px != px) epd_font_ft_set_size(saved_px);
      return;
    }

    struct Line { int start; int len; };
    Line lines[12];
    int n = (int)strlen(title);
    int pos = 0, li = 0;
    while (pos < n && li < max_lines)
    {
        int end = pos, last_ok = pos;
        while (end < n)
        {
            unsigned char c = (unsigned char)title[end];
            int cl = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
            int cand = end + cl - pos;
            if (cand >= 120) break;
            char tmp[128];
            memcpy(tmp, title + pos, cand);
            tmp[cand] = '\0';
            if (r->get_text_width(tmp) > inner_w) break;
            end += cl;
            last_ok = end;
        }
        if (last_ok == pos)
        {
            unsigned char c = (unsigned char)title[pos];
            int cl = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
            if (pos + cl > n) cl = n - pos;
            last_ok = pos + cl;
        }
        lines[li].start = pos;
        lines[li].len = last_ok - pos;
        li++;
        pos = last_ok;
    }

    char buf[128];
    const int total_h = li * lh;
    int y0 = cy + (cover_h - total_h) / 2;
    r->set_text_fg(0);
    for (int i = 0; i < li; i++)
    {
        int len = lines[i].len;
        memcpy(buf, title + lines[i].start, len);
        buf[len] = '\0';
        bool last = (i == li - 1);
        if (last && pos < n && len + 3 < (int)sizeof(buf))
        {
            /* 还有剩余：末行收窄，给省略号留位置 */
            const int ew = r->get_text_width("…");
            while (len > 1 && r->get_text_width(buf) + ew > inner_w)
            {
                len--;
                while (len > 1 && ((unsigned char)buf[len] & 0xC0) == 0x80) len--;
                buf[len] = '\0';
            }
            strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
        }
        int w = r->get_text_width(buf);
        ui_text(r, cx + (cover_w - w) / 2, y0 + i * lh, buf, true);
    }
    if (saved_px != px) epd_font_ft_set_size(saved_px);
}

// ===========================================================================
// 书架管理：批量清理进度 / 重新扫描
// ===========================================================================
class ShelfManagePage : public UiPage
{
public:
  const char *name() const override { return "shelf-manage"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  static const int ROWS = 8;
  bool m_sel[64] = {0};
  int m_count = 0;

  enum
  {
    ID_BACK = 2600,
    ID_SELECT_ALL,
    ID_ROW_BASE = 2610,
    ID_CLEAR = 2680,
    ID_RESCAN,
    ID_PATH = 2690,
  };
};

void ShelfManagePage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  const int saved = epd_font_ft_get_size();
  ui_gray_begin();
  const int M = Kk::MARGIN;
  const int CW = Kk::W - M * 2;
  m_count = epub_list_state.num_epubs;
  if (m_count > 64) m_count = 64;

  Kk::icon_button(renderer, M + 26, 88, 52, Kk::IC_CHEVRON_L, 24, true, Kk::INK);
  g_ui_controls.add(M, 62, 52, 52, ID_BACK, UI_CTL_TAP);
  Kk::text_c(renderer, Kk::W / 2, 70, "书架管理", 30, false, Kk::INK);

  bool all = m_count > 0;
  for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
  Kk::text_r(renderer, Kk::W - M, 76, all ? "取消全选" : "全选", Kk::PX_SMALL, false, Kk::INK);
  g_ui_controls.add(Kk::W - M - 90, 62, 90, 48, ID_SELECT_ALL, UI_CTL_TAP);

  if (m_count == 0)
  {
    Kk::text_c(renderer, Kk::W / 2, 420, "书架是空的", Kk::PX_BODY, false, Kk::SUBTLE);
  }

  /* 扫描目录（用户指定）：点击循环内置候选目录 */
  {
    const int py = 108, ph = 42;
    Kk::card(renderer, M, py, CW, ph, 16);
    char pb[160];
    rt_snprintf(pb, sizeof(pb), "扫描目录：%s", ui_settings().shelf_path);
    Kk::text_fit(renderer, M + 16, py + (ph - Kk::PX_TINY) / 2 - 1, CW - 120, pb,
                 Kk::PX_TINY, false, Kk::INK);
    Kk::text_r(renderer, Kk::W - M - 16, py + (ph - Kk::PX_TINY) / 2 - 1, "切换",
               Kk::PX_TINY, false, Kk::SUBTLE);
    g_ui_controls.add(M, py, CW, ph, ID_PATH, UI_CTL_TAP);
  }

  const int LY = 160, RH = 82, GAPY = 6;
  for (int i = 0; i < ROWS; i++)
  {
    if (i >= m_count) break;
    const EpubListItem &it = epub_list_state.epub_list[i];
    int ry = LY + i * (RH + GAPY);
    Kk::card(renderer, M, ry, CW, RH, Kk::R_ROW);
    int ccx = M + 32, ccy = ry + RH / 2;
    if (m_sel[i])
    {
      renderer->fill_circle(ccx, ccy, 16, Kk::INK);
      Kk::icon(renderer, Kk::IC_CHECK, ccx, ccy, 18, Kk::PAPER);
    }
    else
    {
      ui_round_stroke(renderer, ccx - 16, ccy - 16, 32, 32, 16, 3, Kk::INK);
    }
    Kk::text_fit(renderer, M + 62, ry + 12, CW - 62 - 110, it.title, 24, false, Kk::INK);
    char sub[48];
    int pct = 0;
    if (it.pages_in_current_section)
      pct = (int)it.current_page * 100 / (int)it.pages_in_current_section;
    rt_snprintf(sub, sizeof(sub), "第 %d 章 · %d%%", it.current_section + 1, pct);
    Kk::text(renderer, M + 62, ry + 48, sub, Kk::PX_TINY, false, Kk::SUBTLE);
    g_ui_controls.add(M, ry, CW, RH, ID_ROW_BASE + i, UI_CTL_TAP);
  }

  /* 底部操作 */
  const int AH = 72;
  const int AY = 900;
  static const char *acts[4] = {"重命名", "移出书架", "清理进度", "重新扫描"};
  const int aw = (CW - 3 * 12) / 4;
  for (int i = 0; i < 4; i++)
  {
    int x = M + i * (aw + 12);
    bool enabled = (i >= 2);
    Kk::card(renderer, x, AY, aw, AH, Kk::R_ROW);
    Kk::text_c(renderer, x + aw / 2, AY + (AH - Kk::PX_SMALL) / 2 - 2, acts[i], Kk::PX_SMALL,
               false, enabled ? Kk::INK : Kk::SUBTLE);
    if (i == 2) g_ui_controls.add(x, AY, aw, AH, ID_CLEAR, UI_CTL_TAP);
    if (i == 3) g_ui_controls.add(x, AY, aw, AH, ID_RESCAN, UI_CTL_TAP);
  }

  epd_font_ft_set_size(saved);
  ui_gray_end();
}

UiEventResult ShelfManagePage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_SELECT_ALL)
  {
    bool all = m_count > 0;
    for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
    for (int i = 0; i < m_count; i++) m_sel[i] = !all;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_ROW_BASE && id < ID_ROW_BASE + ROWS)
  {
    int i = id - ID_ROW_BASE;
    if (i < m_count) m_sel[i] = !m_sel[i];
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_CLEAR)
  {
    for (int i = 0; i < m_count; i++)
    {
      if (!m_sel[i]) continue;
      EpubListItem &it = epub_list_state.epub_list[i];
      it.current_section = 0;
      it.current_page = 0;
      it.pages_in_current_section = 0;
      m_sel[i] = false;
    }
    save_reading_progress();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_PATH)
  {
    const char *cur = ui_settings().shelf_path;
    int idx = 0;
    for (int i = 0; i < kShelfPathCount; i++)
      if (!strcmp(kShelfPaths[i], cur)) { idx = i; break; }
    idx = (idx + 1) % kShelfPathCount;
    strncpy(ui_settings().shelf_path, kShelfPaths[idx],
            sizeof(ui_settings().shelf_path) - 1);
    ui_settings().shelf_path[sizeof(ui_settings().shelf_path) - 1] = 0;
    ui_settings_save();
    ui_covers_invalidate();
    shelf_scan_start();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_RESCAN)
  {
    /* 异步扫描：不在 UI 线程里同步扫卡（旧实现会卡住数秒）。 */
    ui_covers_invalidate();
    shelf_scan_start();
    memset(m_sel, 0, sizeof(m_sel));
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult ShelfManagePage::onInput(UiApp &app, const UiInput &input)
{
  (void)app; (void)input;
  return UiEventResult::IGNORED;
}

/* ---------------- 后台书架扫描（TF 读卡慢/卡住时不阻塞 UI） ---------------- */
namespace
{
class NullRenderer : public Renderer
{
public:
  void draw_pixel(int, int, uint8_t) override {}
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
  int get_page_width() override { return UiTheme::SCREEN_W; }
  int get_page_height() override { return UiTheme::SCREEN_H; }
  int get_space_width() override { return 0; }
  int get_line_height() override { return 0; }
};

EpubListState s_scan_state;
volatile int s_scan_phase = 0;   /* 0 空闲 1 扫描中 2 完成 */
volatile int s_covers_dirty = 0; /* 扫描完成后由 UI 线程统一失效封面缓存 */
rt_thread_t s_scan_thread = RT_NULL;

/* ---------------- 书架索引缓存（/shelf.idx） ---------------- */
#define SHELF_INDEX_PATH "/shelf.idx"

static void shelf_index_save()
{
  int fd = open(SHELF_INDEX_PATH, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0)
  {
    rt_kprintf("[shelf] index save open fail\n");
    return;
  }
  char hdr[16];
  int n = rt_snprintf(hdr, sizeof(hdr), "SHELF1\n");
  write(fd, hdr, n);
  int saved = 0;
  for (int i = 0; i < epub_list_state.num_epubs; i++)
  {
    const EpubListItem &it = epub_list_state.epub_list[i];
    char line[400];
    int l = rt_snprintf(line, sizeof(line), "%s\t%s\n", it.path, it.title);
    if (l > 0 && (int)write(fd, line, l) == l) saved++;
  }
  close(fd);
  rt_kprintf("[shelf] index saved n=%d\n", saved);
}

static bool shelf_index_load()
{
  int fd = open(SHELF_INDEX_PATH, O_RDONLY);
  if (fd < 0) return false;
  char *buf = (char *)rt_malloc(24576);
  if (!buf) { close(fd); return false; }
  int n = read(fd, buf, 24575);
  close(fd);
  if (n <= 0) { rt_free(buf); return false; }
  buf[n] = 0;
  if (strncmp(buf, "SHELF1", 6) != 0) { rt_free(buf); return false; }

  int count = 0;
  char *p = strchr(buf, '\n');
  if (!p) { rt_free(buf); return false; }
  p++;
  while (*p && count < MAX_EPUB_LIST_SIZE)
  {
    char *nl = strchr(p, '\n');
    if (nl) *nl = 0;
    char *tab = strchr(p, '\t');
    if (tab && tab[1])
    {
      *tab = 0;
      EpubListItem &it = epub_list_state.epub_list[count];
      strncpy(it.path, p, MAX_PATH_SIZE - 1);
      it.path[MAX_PATH_SIZE - 1] = 0;
      strncpy(it.title, tab + 1, MAX_TITLE_SIZE - 1);
      it.title[MAX_TITLE_SIZE - 1] = 0;
      it.current_section = 0;
      it.current_page = 0;
      it.pages_in_current_section = 0;
      count++;
    }
    if (!nl) break;
    p = nl + 1;
  }
  rt_free(buf);
  epub_list_state.num_epubs = count;
  epub_list_state.is_loaded = true;
  apply_saved_progress();
  rt_kprintf("[shelf] index loaded n=%d\n", count);
  return true;
}

static void shelf_cache_ensure()
{
  if (epub_list_state.is_loaded) return;
  if (!shelf_index_load())
  {
    epub_list_state.num_epubs = 0;
    epub_list_state.is_loaded = true;
    rt_kprintf("[shelf] no cache, waiting for manual scan\n");
  }
}
void shelf_scan_worker(void *param)
{
  (void)param;
  static NullRenderer nr;
  for (;;)
  {
    if (s_scan_phase != 1)
    {
      rt_thread_mdelay(100);
      continue;
    }
    EpubList *list = new EpubList(&nr, s_scan_state);
    if (list)
    {
      const char *root = ui_settings().shelf_path;
      if (!root[0]) root = "/sdcard/Documents";
      list->load(root);
      delete list;
    }
    rt_enter_critical();
    memcpy(&epub_list_state, &s_scan_state, sizeof(EpubListState));
    rt_exit_critical();
    apply_saved_progress();
    shelf_index_save();
    s_covers_dirty = 1;
    s_scan_phase = 2;
    ui_request_redraw = 1;
    rt_kprintf("[shelf] scan done n=%d\n", epub_list_state.num_epubs);
  }
}

void shelf_scan_start(void)
{
  if (s_scan_phase == 1) return;
  memset(&s_scan_state, 0, sizeof(s_scan_state));
  s_scan_phase = 1;
  if (!s_scan_thread)
  {
    s_scan_thread = rt_thread_create("shscan", shelf_scan_worker, RT_NULL, 12288, 25, 20);
    if (s_scan_thread) rt_thread_startup(s_scan_thread);
    else s_scan_phase = 0;
  }
  rt_kprintf("[shelf] scan start\n");
}
}

class LibraryTab
{
public:
  LibraryTab() : m_page(0), m_loaded(false) { m_rows = 12; }
  void invalidate()
  {
    m_loaded = false;
    if (s_scan_phase != 1)
    {
      epub_list_state.is_loaded = false;
      s_scan_phase = 0;
    }
  }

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
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    const int saved_size = epd_font_ft_get_size();

    const int M = Kk::MARGIN;
    const int CW = Kk::W - M * 2;
    const int count = bookCount();

    /* 标题行：大标题 + 排序箭头；右侧圆钮（搜索/重扫） */
    Kk::text(renderer, M, 66, "书架", Kk::PX_TITLE, true, Kk::INK);
    int tw = renderer->get_text_width("书架", true);
    Kk::icon(renderer, Kk::IC_CHEVRON_D, M + tw + 26, 88, 22, Kk::INK);
    g_ui_controls.add(M + tw + 4, 62, 48, 52, ID_LIB_VIEW, UI_CTL_TAP);
    Kk::icon_button(renderer, Kk::W - M - 26, 88, 52, Kk::IC_SEARCH, 28, true, Kk::INK);
    g_ui_controls.add(Kk::W - M - 52, 62, 52, 52, ID_LIB_RESCAN, UI_CTL_TAP);

    if (count == 0 && s_scan_phase == 1)
    {
      Kk::icon(renderer, Kk::IC_SHELF, Kk::W / 2, 400, 96, Kk::GHOST);
      Kk::text_c(renderer, Kk::W / 2, 470, "正在扫描书籍", Kk::PX_H1, false, Kk::INK);
      Kk::text_c(renderer, Kk::W / 2, 512, "TF 卡较慢时会多等一会儿，界面仍可操作", Kk::PX_SMALL,
                 false, Kk::SUBTLE);
      epd_font_ft_set_size(saved_size);
      return;
    }
    if (count == 0)
    {
      Kk::icon(renderer, Kk::IC_SHELF, Kk::W / 2, 400, 96, Kk::GHOST);
      Kk::text_c(renderer, Kk::W / 2, 470, "未找到书籍", Kk::PX_H1, false, Kk::SUBTLE);
      Kk::text_c(renderer, Kk::W / 2, 512, "插入 TF 卡，把 EPUB 放在 books 目录", Kk::PX_SMALL,
                 false, Kk::SUBTLE);
      epd_font_ft_set_size(saved_size);
      return;
    }

    const bool list_view = ui_settings().shelf_list != 0;
    const int PER_PAGE = list_view ? 7 : 12;
    m_rows = PER_PAGE;
    int pages = (count + PER_PAGE - 1) / PER_PAGE;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;
    int start_idx = m_page * PER_PAGE;

    if (list_view)
    {
      /* 列表视图：缩略封面 + 书名 + 进度 */
      const int LY = 152, RH = 92, GAPY = 6;
      for (int i = 0; i < PER_PAGE; i++)
      {
        int index = start_idx + i;
        if (index >= count) break;
        const EpubListItem &it = epub_list_state.epub_list[index];
        int ry = LY + i * (RH + GAPY);
        Kk::card(renderer, M, ry, CW, RH, Kk::R_ROW);
        int ix = M + 14, iy = ry + 8, iw = 56, ih = RH - 16;
        int ox, oy, ow, oh;
        ui_cover_prefetch(index);
        if (!ui_cover_blit_fit_cached(renderer, index, ix, iy, iw, ih, &ox, &oy, &ow, &oh))
        {
          draw_cover_initial(renderer, ix, iy, iw, ih, renderer->get_line_height(), it.title);
        }
        Kk::text_fit(renderer, M + 86, ry + 14, CW - 86 - 60, it.title, 22, false, Kk::INK);
        char sub[48];
        int pct = 0;
        if (it.pages_in_current_section)
          pct = (int)it.current_page * 100 / (int)it.pages_in_current_section;
        rt_snprintf(sub, sizeof(sub), "第 %d 章 · %d%%", it.current_section + 1, pct);
        Kk::text(renderer, M + 86, ry + 52, sub, 22, false, Kk::SUBTLE);
        Kk::icon(renderer, Kk::IC_CHEVRON_R, M + CW - 20, ry + RH / 2, 20, Kk::SUBTLE);
        g_ui_controls.add(M, ry, CW, RH, ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
    }
    else
    {
      /* 4x3 封面网格：每行一条浅灰书板 */
      const int COLS = 4, ROWS_N = 3;
      const int GX = M, GY = 148;
      const int GAP = 26;
      const int cw = (CW - GAP * (COLS - 1)) / COLS;   /* 150 */
      const int ch = 200;
      const int row_pitch = 222;
      for (int r = 0; r < ROWS_N; r++)
      {
        int ry = GY + r * row_pitch;
        /* 书板改成一条实线，不再铺浅灰底 */
        ui_round_fill(renderer, GX, ry + ch + 6, CW, 3, 2, Kk::INK);
      }
      for (int i = 0; i < PER_PAGE; i++)
      {
        int index = start_idx + i;
        if (index >= count) break;
        const EpubListItem &it = epub_list_state.epub_list[index];
        int col = i % COLS, row = i / COLS;
        int bx = GX + col * (cw + GAP);
        int by = GY + row * row_pitch;
        int ox, oy, ow, oh;
        ui_cover_prefetch(index);
        if (!ui_cover_blit_fit_cached(renderer, index, bx, by, cw, ch, &ox, &oy, &ow, &oh))
        {
          draw_cover_initial(renderer, bx, by, cw, ch, renderer->get_line_height(), it.title);
        }
        g_ui_controls.add(bx, by, cw, ch, ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
    }

    /* 页码圆钮（滑动窗口，当前页黑底白字） */
    int shown = pages < 5 ? pages : 5;
    int first = m_page - shown / 2;
    if (first < 0) first = 0;
    if (first + shown > pages) first = pages - shown;
    const int d = 36, gap = 10;
    int total = shown * d + (shown - 1) * gap;
    int px0 = Kk::W / 2 - total / 2;
    int cy = 868;
    for (int k = 0; k < shown; k++)
    {
      int pgidx = first + k;
      int cx = px0 + k * (d + gap) + d / 2;
      char nb[8];
      rt_snprintf(nb, sizeof(nb), "%d", pgidx + 1);
      if (pgidx == m_page)
      {
        renderer->fill_circle(cx, cy, d / 2, Kk::INK);
        int nw = renderer->get_text_width(nb, false);
        renderer->set_text_fg(15);
        epd_font_ft_set_size(20);
        ui_text(renderer, cx - nw / 2, cy - 10, nb);
        renderer->set_text_fg(0);
      }
      else
      {
        renderer->fill_circle(cx, cy, d / 2, Kk::PAPER);
        ui_round_stroke(renderer, cx - d / 2, cy - d / 2, d, d, d / 2, 2, Kk::INK);
        epd_font_ft_set_size(20);
        int nw = renderer->get_text_width(nb, false);
        ui_text(renderer, cx - nw / 2, cy - 10, nb);
      }
      g_ui_controls.add(cx - d / 2, cy - d / 2, d, d, ID_LIB_PAGE_BASE + k, UI_CTL_TAP);
    }
    epd_font_ft_set_size(saved_size);
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)x; (void)y;
    int count = bookCount();
    if (gesture == UiGesture::LONG && id >= ID_LIB_ROW_BASE && id < ID_LIB_ROW_BASE + m_rows)
    {
      app.push(new ShelfManagePage());
      return UiEventResult::HANDLED;
    }

    if (id == ID_LIB_VIEW)
    {
      ui_settings().shelf_list = !ui_settings().shelf_list;
      ui_settings_save();
      m_page = 0;
      return UiEventResult::HANDLED;
    }
    if (id == ID_LIB_RESCAN)
    {
      /* 用户手动扫描：只扫设置里的书架目录，扫描完成后重建索引与封面缓存。 */
      if (s_scan_phase != 1)
      {
        ui_covers_invalidate();
        shelf_scan_start();
        m_page = 0;
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_LIB_PAGE_BASE && id < ID_LIB_PAGE_BASE + 5)
    {
      int pages = count > 0 ? (count + m_rows - 1) / m_rows : 1;
      int shown = pages < 5 ? pages : 5;
      int first = m_page - shown / 2;
      if (first < 0) first = 0;
      if (first + shown > pages) first = pages - shown;
      int target = first + (id - ID_LIB_PAGE_BASE);
      if (target >= 0 && target < pages) m_page = target;
      return UiEventResult::HANDLED;
    }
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
  int m_rows = 12;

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
    /* 开机只读索引缓存（毫秒级），不再自动全盘扫描；扫描只由用户手动触发。 */
    shelf_cache_ensure();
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

/* 胶囊进度条：白底黑描边轨道，已读实心 */
static void home_progress(Renderer *r, int x, int y, int w, int h, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  ui_round_fill(r, x, y, w, h, h / 2, Kk::PAPER);
  int fw = w * pct / 100;
  if (fw > 0)
  {
    if (fw < h) fw = h;
    r->needs_gray(UiTheme::G_ACCENT);
    ui_round_fill(r, x, y, fw, h, h / 2, UiTheme::G_ACCENT);
  }
  ui_round_stroke(r, x, y, w, h, h / 2, 2, Kk::INK);
}

/* 环形进度：轨道 + 弧。逐 3° 打点，纯灰度，无 alpha。 */
static void home_ring(Renderer *r, int cx, int cy, int rad, int thick, int pct)
{
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  const int dot = thick / 2;
  r->needs_gray(UiTheme::G_AUX);
  for (int d = 0; d < 360; d += 3)
  {
    float a = (float)(d - 90) * 3.14159265f / 180.0f;
    r->fill_circle(cx + (int)(cosf(a) * rad), cy + (int)(sinf(a) * rad), dot,
                   UiTheme::G_AUX);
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
    /* 首页：点阵时钟 + 续读封面两张组件卡、续读胶囊、最近阅读书夹。 */
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    const int saved_size = epd_font_ft_get_size();

    const int M = Kk::MARGIN;
    const int CW = Kk::W - M * 2;      /* 678 */
    const int count = epub_list_state.num_epubs;

    int hh = -1, mm = 0, mon = 0, day = 0, wd = 0;
    home_now(&hh, &mm, &mon, &day, &wd);

    int last = g_last_read_index;
    bool has_last = (last >= 0 && last < count);

    /* ---- 组件行：左点阵时钟 / 右续读封面 ---- */
    {
      const int WY = 96, WH = 304;
      const int LW = 364;
      const int RX = M + LW + 16, RW = Kk::W - M - RX;   /* 298 */
      Kk::card(renderer, M, WY, LW, WH, Kk::R_WIDGET);
      Kk::dot_clock(renderer, M, WY, LW, WH, hh < 0 ? 0 : hh, mm);
      if (hh < 0)
      {
        Kk::text_c(renderer, M + LW / 2, WY + WH - 34, "时间未校准", Kk::PX_TINY, false,
                   Kk::SUBTLE);
      }

      Kk::card(renderer, RX, WY, RW, WH, Kk::R_WIDGET);
      if (has_last)
      {
        const EpubListItem &it = epub_list_state.epub_list[last];
        int ix = RX + 26, iy = WY + 26, iw = RW - 52, ih = WH - 52;
        int ox, oy, ow, oh;
        ui_cover_prefetch(last);
        if (ui_cover_blit_fit_cached(renderer, last, ix, iy, iw, ih, &ox, &oy, &ow, &oh))
        {
          /* 封面下方压一条白边，模拟纸书放在浅灰垫上 */
          renderer->fill_rect(ox - 3, oy + oh, ow + 6, 3, Kk::PAPER);
        }
        else
        {
          draw_cover_initial(renderer, ix, iy, iw, ih, renderer->get_line_height(),
                             book_title(it));
        }
        g_ui_controls.add(RX, WY, RW, WH, ID_HOME_CONTINUE, UI_CTL_TAP);
      }
      else
      {
        Kk::icon(renderer, Kk::IC_READER, RX + RW / 2, WY + WH / 2 - 22, 76, Kk::GHOST);
        Kk::text_c(renderer, RX + RW / 2, WY + WH / 2 + 34, "尚未开始阅读", Kk::PX_SMALL,
                   false, Kk::SUBTLE);
        g_ui_controls.add(RX, WY, RW, WH, ID_NAV_BASE + 1, UI_CTL_TAP);
      }
    }

    /* ---- 继续阅读胶囊 ---- */
    {
      const int PY = 420, PH = 88;
      Kk::card(renderer, M, PY, CW, PH, PH / 2);
      renderer->fill_circle(M + 44, PY + PH / 2, 28, has_last ? Kk::MID : Kk::GHOST);
      Kk::icon(renderer, Kk::IC_CHEVRON_R, M + 44, PY + PH / 2, 26, Kk::PAPER);
      if (has_last)
      {
        const EpubListItem &it = epub_list_state.epub_list[last];
        const int pct = book_pct(it);
        char title[128];
        rt_snprintf(title, sizeof(title), "继续阅读《%s》", book_title(it));
        Kk::text_fit(renderer, M + 88, PY + 16, CW - 88 - 132, title, 24, false, Kk::INK);
        Kk::progress(renderer, M + 88, PY + 56, CW - 88 - 132, 6, pct);
        char pb[8];
        rt_snprintf(pb, sizeof(pb), "%d%%", pct);
        Kk::text_r(renderer, Kk::W - M - 22, PY + 44, pb, 24, false, Kk::INK);
        g_ui_controls.add(M, PY, CW, PH, ID_HOME_CONTINUE, UI_CTL_TAP);
      }
      else
      {
        Kk::text(renderer, M + 88, PY + 30, "去书架选一本书开始阅读", 24, false, Kk::SUBTLE);
        g_ui_controls.add(M, PY, CW, PH, ID_NAV_BASE + 1, UI_CTL_TAP);
      }
    }

    /* ---- 最近阅读书夹 ---- */
    {
      const int RY = 528, RH = 372;
      Kk::card(renderer, M, RY, CW, RH, Kk::R_WIDGET);
      Kk::text(renderer, M + 26, RY + 24, "最近阅读", 28, true, Kk::INK);

      int pick[4] = {-1, -1, -1, -1};
      int np = 0;
      for (int i = 0; i < count && np < 4; i++)
      {
        int p = book_pct(epub_list_state.epub_list[i]);
        if (p > 0 && p < 100) pick[np++] = i;
      }
      for (int i = 0; i < count && np < 4; i++)
      {
        bool dup = false;
        for (int k = 0; k < np; k++) if (pick[k] == i) dup = true;
        if (!dup) pick[np++] = i;
      }
      for (int k = 0; k < 4; k++) m_shelf_pick[k] = pick[k];

      if (np == 0)
      {
        Kk::text_c(renderer, Kk::W / 2, RY + RH / 2, "书架还是空的，插入 TF 卡导入书籍",
                   Kk::PX_SMALL, false, Kk::SUBTLE);
      }
      else
      {
        /* 四本书微微错位叠成一排，像靠在书架上的实体书 */
        const int CW0 = 156, CH0 = 218;
        const int overlap = 34;
        int total = CW0 + (np - 1) * (CW0 - overlap);
        int x0 = (Kk::W - total) / 2;
        const int dy[4] = {14, 2, 8, 20};
        for (int k = 0; k < np; k++)
        {
          const int idx = pick[k];
          const EpubListItem &it = epub_list_state.epub_list[idx];
          int bx = x0 + k * (CW0 - overlap);
          int by = RY + 66 + dy[k];
          int ox, oy, ow, oh;
          ui_cover_prefetch(idx);
          if (!ui_cover_blit_fit_cached(renderer, idx, bx, by, CW0, CH0, &ox, &oy, &ow, &oh))
          {
            draw_cover_initial(renderer, bx, by, CW0, CH0, renderer->get_line_height(),
                               book_title(it));
          }
          g_ui_controls.add(bx, by, CW0, CH0, ID_SHELF_ROW_BASE + k, UI_CTL_TAP);
        }
      }
    }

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
    /* 首页只读索引缓存（毫秒级），不主动扫卡。 */
    if (m_loaded) return;
    shelf_cache_ensure();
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
  void invalidate() { m_loaded = false; m_stats_ms = 0; }
  FilesTab() : m_count(0), m_page(0), m_loaded(false), m_no_card(false),
               m_mode(0), m_cat(0), m_stats_ms(0), m_total_kb(0), m_free_kb(0),
               m_book_n(0), m_font_n(0), m_wall_n(0)
  {
    strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = '\0';
  }

  void enter(UiApp &app)
  {
    (void)app;
    if (!m_loaded) rescan();
    refresh_stats();
  }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    if (!m_loaded) rescan();
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    const int saved_size = epd_font_ft_get_size();
    if (m_mode == 0)
      draw_launcher(renderer);
    else
      draw_list(renderer);
    epd_font_ft_set_size(saved_size);
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;

    if (id == ID_FILES_BACK)
    {
      m_mode = 0;
      return UiEventResult::HANDLED;
    }
    if (id >= ID_FILES_CAT_BASE && id < ID_FILES_CAT_BASE + 3)
    {
      m_cat = id - ID_FILES_CAT_BASE;
      m_mode = 1;
      m_page = 0;
      strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
      m_path[sizeof(m_path) - 1] = '\0';
      rescan();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_ALBUM)
    {
      app.push(new PageAlbum());
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_USB)
    {
      ui_usb_mode_request = 1;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_REFRESH)
    {
      rescan();
      refresh_stats();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_UP)
    {
      if (m_mode == 1)
        goUp();
      else
      {
        m_cat = 0;
        m_mode = 1;
        m_page = 0;
        strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
        m_path[sizeof(m_path) - 1] = '\0';
        rescan();
      }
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
    if (m_mode != 1) return UiEventResult::IGNORED;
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
  static const int MAX_ROWS = 7;
  int m_rows = 7;
  static const int MAX_ENTRIES = 96;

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
    if (a.dir != b.dir) return a.dir ? -1 : 1;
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
      if (ent->d_name[0] == '.') continue;
      if (m_count >= MAX_ENTRIES) break;
      Entry &e = m_entries[m_count];
      memset(&e, 0, sizeof(e));
      strncpy(e.name, ent->d_name, sizeof(e.name) - 1);
      e.dir = (ent->d_type == DT_DIR) ? 1 : 0;
      if (!e.dir)
      {
        char full[256];
        joinPath(full, sizeof(full), e.name);
        struct stat st;
        if (stat(full, &st) == 0) e.size = (uint32_t)st.st_size;
        if (m_mode == 1 && !ext_match(e.name)) continue;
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

  bool ext_match(const char *name) const
  {
    int n = strlen(name);
    auto endswith = [&](const char *ext) {
      int e = strlen(ext);
      return n >= e && !strcasecmp(name + n - e, ext);
    };
    if (m_cat == 0) return endswith(".epub") || endswith(".txt");
    if (m_cat == 1) return endswith(".ttf") || endswith(".otf");
    return endswith(".jpg") || endswith(".jpeg") || endswith(".png") ||
           endswith(".bmp");
  }

  void enterDir(const char *name)
  {
    char next[160];
    rt_snprintf(next, sizeof(next), "%s/%s", m_path, name);
    strncpy(m_path, next, sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = '\0';
    rescan();
  }

  void goUp()
  {
    if (!strcmp(m_path, kFilesRoot)) return;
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

  static void fmt_size(uint32_t kb, char *out, int cap)
  {
    if (kb >= 1024u * 1024u) rt_snprintf(out, cap, "%.1f GB", kb / 1048576.0f);
    else if (kb >= 1024u) rt_snprintf(out, cap, "%.1f MB", kb / 1024.0f);
    else rt_snprintf(out, cap, "%u KB", (unsigned)kb);
  }

  void refresh_stats()
  {
    rt_tick_t now = rt_tick_get_millisecond();
    if (m_stats_ms && now - m_stats_ms < 15000) return;
    m_stats_ms = now;
    struct statfs st;
    memset(&st, 0, sizeof(st));
    if (statfs(kFilesRoot, &st) == 0 && st.f_blocks)
    {
      m_total_kb = (uint32_t)((uint64_t)st.f_blocks * st.f_bsize / 1024);
      m_free_kb = (uint32_t)((uint64_t)st.f_bfree * st.f_bsize / 1024);
    }
    /* 分类数量不再在 UI 线程递归扫卡（TF 慢会卡死），
     * 书籍数直接取书架结果，字体/壁纸暂显示 0。 */
    m_book_n = epub_list_state.num_epubs;
    m_font_n = 0;
    m_wall_n = 0;
  }

  int count_ext(const char *base, int cat, int depth)
  {
    if (depth < 0) return 0;
    DIR *d = opendir(base);
    if (!d) return 0;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL)
    {
      if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
      if (ent->d_name[0] == '.') continue;
      char p[192];
      rt_snprintf(p, sizeof(p), "%s/%s", base, ent->d_name);
      if (ent->d_type == DT_DIR)
      {
        n += count_ext(p, cat, depth - 1);
        if (n > 999) break;
      }
      else
      {
        int len = strlen(ent->d_name);
        auto endswith = [&](const char *ext) {
          int e = strlen(ext);
          return len >= e && !strcasecmp(ent->d_name + len - e, ext);
        };
        bool hit = cat == 0 ? (endswith(".epub") || endswith(".txt"))
                 : cat == 1 ? (endswith(".ttf") || endswith(".otf"))
                            : (endswith(".jpg") || endswith(".jpeg") || endswith(".png") ||
                               endswith(".bmp"));
        if (hit) n++;
      }
    }
    closedir(d);
    return n;
  }

  void draw_launcher(Renderer *renderer)
  {
    const int M = Kk::MARGIN;
    const int CW = Kk::W - M * 2;
    Kk::text(renderer, M, 66, "文件管理", Kk::PX_TITLE, true, Kk::INK);

    {
      const int SY = 136, SH = 150;
      Kk::card(renderer, M, SY, CW, SH);
      Kk::icon(renderer, Kk::IC_FILES, M + 30, SY + 42, 30, Kk::INK);
      Kk::text(renderer, M + 58, SY + 26, "存储卡", Kk::PX_BODY, true, Kk::INK);
      Kk::text_r(renderer, Kk::W - M - 24, SY + 28, "查看卡内文件夹 ›", Kk::PX_SMALL, false,
                 Kk::INK);

      char a[48], b[32], c[64];
      int pct = 0;
      if (m_total_kb)
      {
        char t[24];
        fmt_size(m_total_kb, t, sizeof(t));
        rt_snprintf(a, sizeof(a), "总容量 %s", t);
        uint32_t used = m_total_kb - m_free_kb;
        fmt_size(used, b, sizeof(b));
        pct = (int)((uint64_t)used * 100 / m_total_kb);
        rt_snprintf(c, sizeof(c), "已用 %s · %d%%", b, pct);
      }
      else
      {
        rt_snprintf(a, sizeof(a), "TF 卡未挂载");
        c[0] = '\0';
      }
      Kk::text(renderer, M + 24, SY + 76, a, Kk::PX_SMALL, false, Kk::INK);
      if (c[0]) Kk::text_r(renderer, Kk::W - M - 24, SY + 76, c, Kk::PX_SMALL, false, Kk::SUBTLE);
      Kk::progress(renderer, M + 24, SY + 116, CW - 48, 8, pct, Kk::INK, Kk::TRACK);
      g_ui_controls.add(M, SY, CW, SH, ID_FILES_UP, UI_CTL_TAP);
    }

    {
      const int GY = 310, GH = 166, GAP = 16;
      const int w = (CW - GAP * 2) / 3;
      static const Kk::Icon icons[3] = {Kk::IC_BOOK, Kk::IC_FONT, Kk::IC_IMAGE};
      static const char *labels[3] = {"书籍", "字体", "壁纸"};
      int counts[3] = {m_book_n, m_font_n, m_wall_n};
      for (int i = 0; i < 3; i++)
      {
        int x = M + i * (w + GAP);
        Kk::card(renderer, x, GY, w, GH, Kk::R_CARD);
        Kk::icon(renderer, icons[i], x + w / 2, GY + 42, 46, Kk::INK);
        Kk::text_c(renderer, x + w / 2, GY + 82, labels[i], Kk::PX_BODY, true, Kk::INK);
        char cb[16];
        rt_snprintf(cb, sizeof(cb), "%d 项", counts[i]);
        Kk::text_c(renderer, x + w / 2, GY + 124, cb, Kk::PX_TINY, false, Kk::SUBTLE);
        g_ui_controls.add(x, GY, w, GH, ID_FILES_CAT_BASE + i, UI_CTL_TAP);
      }
    }

    Kk::text(renderer, M, 512, "传输", Kk::PX_H1, true, Kk::INK);
    {
      const int TY = 556, RH = 82;
      Kk::card(renderer, M, TY, CW, RH * 2, Kk::R_CARD);
      Kk::row(renderer, M, TY, CW, RH, Kk::IC_USB, "U 盘模式", "连电脑传书", true, false);
      char bv[32];
      rt_snprintf(bv, sizeof(bv), "%s",
                  !bluetooth_ui_enabled ? "未开启"
                                        : (g_bluetooth_connected ? "PAN 在线" : "已配对"));
      Kk::row(renderer, M, TY + RH, CW, RH, Kk::IC_BT, "蓝牙联网", bv, false, true);
      g_ui_controls.add(M, TY, CW, RH, ID_FILES_USB, UI_CTL_TAP);
    }
  }

  void draw_list(Renderer *renderer)
  {
    const int M = Kk::MARGIN;
    const int CW = Kk::W - M * 2;
    static const char *titles[3] = {"书籍", "字体", "壁纸"};

    Kk::icon_button(renderer, M + 26, 88, 52, Kk::IC_CHEVRON_L, 24, true, Kk::INK);
    g_ui_controls.add(M, 62, 52, 52, ID_FILES_BACK, UI_CTL_TAP);
    Kk::text_c(renderer, Kk::W / 2, 70, titles[m_cat], 30, false, Kk::INK);

    const char *shown = (strcmp(m_path, kFilesRoot) == 0) ? "存储卡 /" : m_path + sizeof(kFilesRoot);
    Kk::text(renderer, M, 138, shown, Kk::PX_SMALL, false, Kk::SUBTLE);

    int pages = m_count > 0 ? (m_count + m_rows - 1) / m_rows : 1;
    char pg[24];
    rt_snprintf(pg, sizeof(pg), "%d / %d", m_page + 1, pages);
    Kk::text_r(renderer, Kk::W - M, 138, pg, Kk::PX_SMALL, false, Kk::SUBTLE);

    if (m_count == 0)
    {
      Kk::text_c(renderer, Kk::W / 2, 430, m_no_card ? "TF 卡不可用" : "这里还没有文件",
                 Kk::PX_BODY, false, Kk::SUBTLE);
      return;
    }

    const int LY = 176, RH = 88, GAPY = 10;
    for (int row = 0; row < m_rows; row++)
    {
      int index = m_page * m_rows + row;
      if (index >= m_count) break;
      Entry &e = m_entries[index];
      int ry = LY + row * (RH + GAPY);
      Kk::card(renderer, M, ry, CW, RH, Kk::R_ROW);
      int icx = M + 42, icy = ry + RH / 2;
      Kk::icon(renderer, e.dir ? Kk::IC_FILES : Kk::IC_BOOK, icx, icy, 34, Kk::INK);
      char sub[48];
      if (e.dir)
        rt_snprintf(sub, sizeof(sub), "文件夹");
      else
        fmt_size((e.size + 1023) / 1024, sub, sizeof(sub));
      Kk::text_fit(renderer, M + 74, ry + 12, CW - 74 - 60, e.name, 24, false, Kk::INK);
      Kk::text(renderer, M + 74, ry + 46, sub, 24, false, Kk::SUBTLE);
      Kk::icon(renderer, Kk::IC_CHEVRON_R, M + CW - 18, icy, 20, Kk::SUBTLE);
      g_ui_controls.add(M, ry, CW, RH, ID_FILES_ROW_BASE + row, UI_CTL_TAP);
    }
  }

  Entry m_entries[MAX_ENTRIES];
  int m_count;
  int m_page;
  bool m_loaded;
  bool m_no_card;
  int m_mode;
  int m_cat;
  rt_tick_t m_stats_ms;
  uint32_t m_total_kb, m_free_kb;
  int m_book_n, m_font_n, m_wall_n;
  char m_path[128];
};
// ===========================================================================
// 系统设置
// ===========================================================================
class SettingsTab
{
public:
  SettingsTab() : m_page(0) {}

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    const int saved_size = epd_font_ft_get_size();
    const int M = Kk::MARGIN;
    const int CW = Kk::W - M * 2;
    static const char *cats[4] = {"个性化", "连接与通用", "锁屏与电源", "维护"};

    Kk::text(renderer, M, 66, "设置", Kk::PX_TITLE, true, Kk::INK);
    Kk::text(renderer, M, 128, cats[m_page], Kk::PX_SMALL, false, Kk::SUBTLE);

    if (m_page == 0) draw_personal(renderer, M, CW);
    else if (m_page == 1) draw_connect(renderer, M, CW);
    else if (m_page == 2) draw_lock(renderer, M, CW);
    else draw_service(renderer, M, CW);

    draw_pager(renderer);
    epd_font_ft_set_size(saved_size);
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;
    UiSettingsData &s = ui_settings();

    if (id >= ID_SET_PAGE_BASE && id < ID_SET_PAGE_BASE + 3)
    {
      int target = m_window_first + (id - ID_SET_PAGE_BASE);
      if (target >= 0 && target < 4) m_page = target;
      return UiEventResult::HANDLED;
    }

    switch (id)
    {
    case ID_SET_PCT:
      s.pct_badge = !s.pct_badge;
      ui_settings_save();
      break;
    case ID_SET_BATT:
      s.batt_pct = !s.batt_pct;
      ui_settings_save();
      break;
    case ID_SET_SOUND:
      s.sound = !s.sound;
      ui_settings_save();
      break;
    case ID_SET_DOUBLE:
      s.double_unlock = !s.double_unlock;
      ui_settings_save();
      break;
    case ID_SET_BT_READER:
    case ID_SET_PAN:
      /* 未开启时点“蓝牙联网”直接启动蓝牙；已开启则仅刷新状态。 */
      if (!bluetooth_ui_enabled) bluetooth_pending_toggle = true;
      break;
    case ID_SET_REFRESH:
      screen_cycle_full_refresh_period(true);
      ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
      screen_save_full_refresh_period();
      break;
    case ID_SET_SLEEP:
    case ID_SET_SHUTDOWN:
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
      s.timeout_min = next;
      screen_init(next);
      ui_settings_save();
      break;
    }
    case ID_SET_READING:
      app.push(new ReadingSettingsPage());
      break;
    case ID_SET_FULL:
      ui_board_epd_request_full();
      app.markDirty();
      break;
    case ID_SET_FACTORY:
      break;
    case ID_SET_LOCK_STYLE:
      s.lock_style = (s.lock_style + 1) % 4;
      ui_settings_save();
      break;
    case ID_SET_SHELF_STYLE:
      s.shelf_list = !s.shelf_list;
      ui_settings_save();
      break;
    default:
      return UiEventResult::IGNORED;
    }
    return UiEventResult::HANDLED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app;
    if (input.gesture == UiGesture::SWIPE_LEFT)
    {
      if (m_page < 3) m_page++;
      return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_RIGHT)
    {
      if (m_page > 0) m_page--;
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  enum
  {
    ID_SET_ROW_BASE = 1210,
    ID_SET_PAGE_BASE = 1240,
    ID_SET_PCT = 1250,
    ID_SET_BATT,
    ID_SET_SOUND,
    ID_SET_DOUBLE,
    ID_SET_BT_READER,
    ID_SET_PAN,
    ID_SET_REFRESH,
    ID_SET_SLEEP,
    ID_SET_SHUTDOWN,
    ID_SET_READING,
    ID_SET_FULL,
    ID_SET_FACTORY,
    ID_SET_LOCK_STYLE,
    ID_SET_SHELF_STYLE,
  };

  int m_page;
  int m_window_first = 0;

  void draw_pager(Renderer *renderer)
  {
    const int shown = 3;
    int first = m_page - 1;
    if (first > 4 - shown) first = 4 - shown;
    if (first < 0) first = 0;
    m_window_first = first;
    const int d = 40, gap = 12;
    int total = shown * d + (shown - 1) * gap;
    int x0 = Kk::W / 2 - total / 2;
    int cy = 862;
    for (int k = 0; k < shown; k++)
    {
      int idx = first + k;
      int cx = x0 + k * (d + gap) + d / 2;
      char nb[8];
      rt_snprintf(nb, sizeof(nb), "%d", idx + 1);
      Kk::set_size(20);
      int nw = renderer->get_text_width(nb, false);
      if (idx == m_page)
      {
        renderer->fill_circle(cx, cy, d / 2, Kk::INK);
        renderer->set_text_fg(15);
        ui_text(renderer, cx - nw / 2, cy - 10, nb);
        renderer->set_text_fg(0);
      }
      else
      {
        renderer->fill_circle(cx, cy, d / 2, Kk::PAPER);
        ui_round_stroke(renderer, cx - d / 2, cy - d / 2, d, d, d / 2, 2, Kk::INK);
        ui_text(renderer, cx - nw / 2, cy - 10, nb);
      }
      g_ui_controls.add(cx - d / 2, cy - d / 2, d, d, ID_SET_PAGE_BASE + k, UI_CTL_TAP);
    }
  }

  void draw_row(Renderer *renderer, int M, int CW, int idx, int row_h,
                Kk::Icon ic, const char *label, const char *value,
                int kind, int id, bool on, bool last)
  {
    int ry = 164 + idx * row_h;
    Kk::icon(renderer, ic, M + 32, ry + row_h / 2, Kk::IC_MD, Kk::INK);
    Kk::set_size(Kk::PX_BODY);
    int right = M + CW - (kind == 0 ? 26 : 24);
    if (kind == 1)
    {
      Kk::toggle(renderer, right, ry + row_h / 2, on);
    }
    else
    {
      if (value && value[0])
      {
        Kk::text_r(renderer, right, ry + (row_h - 24) / 2 - 2, value,
                   24, false, Kk::SUBTLE);
        right -= renderer->get_text_width(value, false) + 14;
      }
      Kk::icon(renderer, Kk::IC_CHEVRON_R, M + CW - 16, ry + row_h / 2, Kk::IC_SM, Kk::SUBTLE);
    }
    Kk::text_fit(renderer, M + 62, ry + (row_h - 24) / 2 - 2,
                 right - (M + 62) - 10, label, 24, false, Kk::INK);
    if (!last)
    {
      renderer->fill_rect(M + 62, ry + row_h - 1, CW - 86, 2, Kk::PAPER);
    }
    g_ui_controls.add(M, ry, CW, row_h, id, UI_CTL_TAP);
  }

  void draw_card_bg(Renderer *renderer, int M, int CW, int rows)
  {
    const int row_h = 72;
    Kk::card(renderer, M, 164, CW, rows * row_h + 8, Kk::R_CARD);
  }

  void draw_personal(Renderer *renderer, int M, int CW)
  {
    const int rh = 72;
    draw_card_bg(renderer, M, CW, 4);
    draw_row(renderer, M, CW, 0, rh, Kk::IC_SHELF, "书架样式",
             ui_settings().shelf_list ? "列表" : "封面视图", 0, ID_SET_SHELF_STYLE,
             false, false);
    draw_row(renderer, M, CW, 1, rh, Kk::IC_STATS, "书籍百分比显示", "", 1,
             ID_SET_PCT, ui_settings().pct_badge, false);
    draw_row(renderer, M, CW, 2, rh, Kk::IC_BOOKMARK, "电池百分比", "", 1, ID_SET_BATT,
             ui_settings().batt_pct, false);
    draw_row(renderer, M, CW, 3, rh, Kk::IC_CLOCK, "屏幕刷新", refresh_mode_text(), 0,
             ID_SET_REFRESH, false, true);
  }

  void draw_connect(Renderer *renderer, int M, int CW)
  {
    const int rh = 72;
    draw_card_bg(renderer, M, CW, 5);
    /* 只保留本机真实具备的能力：蓝牙 / 蓝牙 PAN 联网。Wi-Fi 与第三方 APP 入口已移除。 */
    draw_row(renderer, M, CW, 0, rh, Kk::IC_BT, "蓝牙",
             bluetooth_ui_enabled ? "已开启" : "已关闭", 1, ID_SET_BT_READER,
             bluetooth_ui_enabled, false);
    char pan[32];
    rt_snprintf(pan, sizeof(pan), "%s",
                !bluetooth_ui_enabled ? "未开启"
                                      : (g_bluetooth_connected ? "PAN 在线" : "已配对"));
    draw_row(renderer, M, CW, 1, rh, Kk::IC_HOTSPOT, "蓝牙联网", pan, 0, ID_SET_PAN,
             false, false);
    draw_row(renderer, M, CW, 2, rh, Kk::IC_CLOCK, "日期与时间", "", 0,
             ID_SET_ROW_BASE + 3, false, false);
    draw_row(renderer, M, CW, 3, rh, Kk::IC_TOC, "语言", "简体中文", 0,
             ID_SET_ROW_BASE + 4, false, false);
    draw_row(renderer, M, CW, 4, rh, Kk::IC_MORE, "声音反馈", "", 1, ID_SET_SOUND,
             ui_settings().sound, true);
  }

  void draw_lock(Renderer *renderer, int M, int CW)
  {
    const int rh = 72;
    draw_card_bg(renderer, M, CW, 4);
    static const char *kLockStyles[4] = {"阅读票根", "书封", "书架拼贴", "纯色"};
    int ls = ui_settings().lock_style;
    if (ls < 0 || ls > 3) ls = 0;
    draw_row(renderer, M, CW, 0, rh, Kk::IC_BOOKMARK, "锁屏样式", kLockStyles[ls], 0,
             ID_SET_LOCK_STYLE, false, false);
    draw_row(renderer, M, CW, 1, rh, Kk::IC_CLOCK, "自动休眠锁屏",
             sleep_text(screen_get_timeout_shutdown_minutes()), 0, ID_SET_SLEEP,
             false, false);
    draw_row(renderer, M, CW, 2, rh, Kk::IC_SHELF, "双击解锁", "", 1, ID_SET_DOUBLE,
             ui_settings().double_unlock, false);
    draw_row(renderer, M, CW, 3, rh, Kk::IC_SETTINGS, "关机休眠",
             sleep_text(screen_get_timeout_shutdown_minutes()), 0, ID_SET_SHUTDOWN,
             false, true);
  }

  void draw_service(Renderer *renderer, int M, int CW)
  {
    const int rh = 72;
    draw_card_bg(renderer, M, CW, 2);
    draw_row(renderer, M, CW, 0, rh, Kk::IC_SETTINGS, "系统修复", "强制全刷", 0,
             ID_SET_FULL, false, false);
    draw_row(renderer, M, CW, 1, rh, Kk::IC_MINUS, "恢复出厂设置", "", 0,
             ID_SET_FACTORY, false, true);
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
  /* USB 传书结束：自动重扫书架目录（这是用户明确的传输动作，允许自动扫）。 */
  shelf_scan_start();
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
  if (s_covers_dirty)
  {
    s_covers_dirty = 0;
    ui_covers_invalidate();
  }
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

  /* 页面自己的手势优先（设置页左右滑切分类；文件列表上下滑翻页）。 */
  UiEventResult own = UiEventResult::IGNORED;
  switch (m_tab)
  {
  case 0: own = m_home->onInput(app, input); break;
  case 1: own = m_lib->onInput(app, input); break;
  case 2: own = m_files->onInput(app, input); break;
  case 3: own = m_settings->onInput(app, input); break;
  default: break;
  }
  if (own != UiEventResult::IGNORED) return own;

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
  return UiEventResult::IGNORED;
}
