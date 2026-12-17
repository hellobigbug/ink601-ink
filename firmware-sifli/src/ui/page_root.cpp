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
#include <sys/stat.h>
#include <dfs_posix.h>

#include "EpubList/EpubList.h"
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

extern bool bluetooth_ui_enabled;
extern volatile int g_bluetooth_connected;

namespace
{
  // 底栏 / 书库
  const int ID_NAV_BASE = 1;        // 1..3
  const int ID_LIB_VIEW = 10;
  const int ID_LIB_RESCAN = 11;
  const int ID_HOME_CONTINUE = 13;
  const int ID_LIB_ROW_BASE = 20;
  const int ID_LIB_ROWS = 8;

  // 文件
  const int ID_FILES_BACK = 30;
  const int ID_FILES_BROWSE = 31;
  const int ID_FILES_ALBUM = 32;
  const int ID_FILES_USB = 33;
  const int ID_FILES_PAN = 34;
  const int ID_FILES_ROW_BASE = 40;
  const int ID_FILES_CAT_BASE = 60;   // 60..63

  // 设置
  const int ID_SET_ROW_BASE = 70;     // 设置首页的行
  const int ID_SET_BACK = 90;
  const int ID_SET_BT = 100;
  const int ID_SET_AA = 101;
  const int ID_SET_REFRESH = 120;
  const int ID_SET_LOCK_STYLE = 121;
  const int ID_SET_SLEEP = 122;
  const int ID_SET_FULL = 123;
  const int ID_SET_PAN = 124;
  const int ID_SET_OFFICIAL = 125;
  const int ID_SET_COLD_MINUS = 140, ID_SET_COLD_PLUS = 141, ID_SET_COLD_BAR = 142;
  const int ID_SET_WARM_MINUS = 143, ID_SET_WARM_PLUS = 144, ID_SET_WARM_BAR = 145;

  // 书库管理
  const int ID_MG_BACK = 200;
  const int ID_MG_SELECT_ALL = 201;
  const int ID_MG_ROW_BASE = 210;
  const int ID_MG_ROWS = 5;
  const int ID_MG_CLEAR = 220;
  const int ID_MG_RESCAN = 221;
  const int ID_MG_PATH = 222;

  const char *refresh_mode_text(void)
  {
    int v = screen_get_full_refresh_period();
    static char buf[40];
    if (v < 0) rt_snprintf(buf, sizeof(buf), "极速黑白");
    else if (v == 0) rt_snprintf(buf, sizeof(buf), "普通刷新清屏");
    else rt_snprintf(buf, sizeof(buf), "驱动周期 %d 次", v);
    return buf;
  }

  const char *sleep_text(int minutes)
  {
    static char buf[32];
    if (minutes <= 0) rt_snprintf(buf, sizeof(buf), "不自动");
    else if (minutes < 60) rt_snprintf(buf, sizeof(buf), "%d 分钟", minutes);
    else rt_snprintf(buf, sizeof(buf), "%d 小时", minutes / 60);
    return buf;
  }

  void shelf_scan_start();
  void shelf_cycle_path();
  void draw_cover_initial(Renderer *r, int cx, int cy, int cover_w, int cover_h, int lh,
                          const char *title);

  int book_pct(const EpubListItem &it)
  {
    /* 全书进度由阅读会话按章节字节累计得到；大章节分段后页码不再代表进度。 */
    return it.progress_pct > 100 ? 100 : (int)it.progress_pct;
  }

  const char *book_title(const EpubListItem &it)
  {
    if (it.title[0]) return it.title;
    const char *slash = strrchr(it.path, '/');
    return slash ? slash + 1 : it.path;
  }

  void draw_cover(Renderer *r, int index, const EpubListItem &it, int x, int y, int w, int h)
  {
    int ox, oy, ow, oh;
    ui_cover_prefetch(index);
    if (!ui_cover_blit_fit_cached(r, index, x, y, w, h, &ox, &oy, &ow, &oh))
    {
      draw_cover_initial(r, x, y, w, h, r->get_line_height(), book_title(it));
    }
  }

  // ---------------------------------------------------------------------------
  // 分组列表：顶/底发丝线 + 行间发丝线，无卡片外框。
  // 墨水屏上粗描边会在局刷后留一圈残影，层次交给留白与字重。
  // ---------------------------------------------------------------------------
  struct Row
  {
    Kk::Icon ic;
    const char *label;
    const char *value;   // 右侧数值（可为空）
    bool toggle;         // 右侧是开关
    bool on;
    bool chevron;        // 右侧是箭头
    int id;              // 0 = 不可点
  };

  /* 无框分组列表（Apple inset grouped 的墨水屏版）：
   * 不再画整圈黑描边，行首用无底板细线图标，靠留白 + 发丝分隔线分组。 */
  void draw_group(Renderer *r, int y, const Row *rows, int n, bool icons = true)
  {
    const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
    const int rh = icons ? Kk::ROW_H : Kk::ROW_H_PLAIN;
    for (int i = 0; i < n; i++)
    {
      const Row &row = rows[i];
      const int ry = y + i * rh;
      const int cy = ry + rh / 2;
      const int lx = M + (icons ? 60 : 20);
      if (icons) Kk::icon(r, row.ic, M + 28, cy, 28, Kk::INK);
      int right = M + CW - 24;
      if (row.toggle)
      {
        Kk::toggle(r, right, cy, row.on);
        right -= 84;
      }
      else
      {
        if (row.chevron)
        {
          Kk::icon(r, Kk::IC_CHEVRON_R, M + CW - 24, cy, 22, Kk::INK);
          right -= 30;
        }
        if (row.value && row.value[0])
        {
          Kk::text_r(r, right, cy - Kk::T_CALLOUT / 2, row.value, Kk::T_CALLOUT, false, Kk::INK);
          right -= Kk::text_width(r, row.value, Kk::T_CALLOUT) + 16;
        }
      }
      Kk::text_fit(r, lx, cy - Kk::T_BODY / 2, right - lx, row.label, Kk::T_BODY, false, Kk::INK);
      if (i < n - 1) Kk::separator(r, M, ry + rh - 2, CW, icons ? 60 : 20);
      if (row.id) g_ui_controls.add(M, ry, CW, rh, row.id, UI_CTL_TAP);
    }
    r->fill_rect(M, y + rh * n - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
  }

  // 分组之间的固定节奏
  const int GROUP_HEAD_GAP = 32;
  const int GROUP_TAIL_GAP = 32;

  // Root tabs use the paper concept's inset rules and unboxed navigation.
  const int ROOT_M = 32;
  const int ROOT_W = Kk::W - ROOT_M * 2;

  void root_rule(Renderer *r, int y, int inset = 0)
  {
    /* 降低分隔线视觉权重；黑白快速刷新时保持 2px 清晰分隔线。 */
    const uint8_t color = Kk::is_bw() ? Kk::INK : 187;
    r->fill_rect(ROOT_M + inset, y, ROOT_W - inset, Kk::HAIR, color);
  }

  void root_title(Renderer *r, const char *title)
  {
    Kk::text(r, ROOT_M, 56, title, Kk::T_LARGETITLE, true, Kk::INK);
    r->fill_rect(ROOT_M, 122, ROOT_W, 2, Kk::INK);
  }

  void root_progress(Renderer *r, int x, int y, int w, int pct)
  {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    r->fill_rect(x, y, w, Kk::HAIR, Kk::INK);
    const int filled = w * pct / 100;
    if (filled > 0) r->fill_rect(x, y - 1, filled, 4, Kk::INK);
  }
}
// ===========================================================================
// 书库管理：选择书籍 / 清理进度 / 重新扫描 / 切换扫描目录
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
  bool m_sel[64] = {0};
  int m_count = 0;
  int m_page = 0;
};

void ShelfManagePage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  ui_gray_begin();
  const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
  m_count = epub_list_state.num_epubs;
  if (m_count > 64) m_count = 64;

  Kk::nav_bar(renderer, "管理书库", ID_MG_BACK);
  const int pages = (m_count + ID_MG_ROWS - 1) / ID_MG_ROWS;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;

  bool all = m_count > 0;
  for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
  Kk::text_r(renderer, Kk::W - M, (Kk::NAV_H - Kk::T_BODY) / 2, all ? "取消全选" : "全选",
             Kk::T_BODY, false, Kk::INK);
  g_ui_controls.add(Kk::W - M - 150, 0, 150, Kk::NAV_H, ID_MG_SELECT_ALL, UI_CTL_TAP);

  /* 扫描目录 */
  {
    const int py = Kk::NAV_H + 16;
    Row row = {Kk::IC_FILES, "扫描目录", ui_settings().shelf_path, false, false, true, ID_MG_PATH};
    draw_group(renderer, py, &row, 1);
  }

  if (m_count == 0)
  {
    Kk::text_c(renderer, Kk::W / 2, 300, "书库是空的", Kk::T_TITLE2, true, Kk::INK);
    Kk::text_c(renderer, Kk::W / 2, 346, "把 EPUB 放到存储卡后重新扫描", Kk::T_FOOTNOTE, false,
               Kk::INK);
  }

  const int LY = Kk::NAV_H + 16 + Kk::ROW_H + GROUP_TAIL_GAP;
  const int rh = Kk::ROW_H_PLAIN;
  const int shown = m_count - m_page * ID_MG_ROWS;
  const int n = shown < ID_MG_ROWS ? (shown < 0 ? 0 : shown) : ID_MG_ROWS;
  if (n > 0)
  {
    for (int i = 0; i < n; i++)
    {
      const int idx = m_page * ID_MG_ROWS + i;
      const EpubListItem &it = epub_list_state.epub_list[idx];
      const int ry = LY + i * rh;
      const int cy = ry + rh / 2;
      const int ccx = M + 28;
      if (m_sel[idx])
      {
        renderer->fill_circle(ccx, cy, 14, Kk::INK);
        Kk::icon(renderer, Kk::IC_CHECK, ccx, cy, 16, Kk::PAPER);
      }
      else
      {
        renderer->fill_circle(ccx, cy, 14, Kk::PAPER);
        ui_round_stroke(renderer, ccx - 14, cy - 14, 28, 28, 14, Kk::HAIR, Kk::INK);
      }
      Kk::text_fit(renderer, M + 64, ry + 8, CW - 64 - 20, it.title, Kk::T_BODY, false,
                   Kk::INK);
      char sub[48];
      rt_snprintf(sub, sizeof(sub), "第 %d 章 · 已读 %d%%", it.current_section + 1, book_pct(it));
      Kk::text(renderer, M + 64, ry + 36, sub, Kk::T_FOOTNOTE, false, Kk::INK);
      if (i < n - 1) Kk::separator(renderer, M, ry + rh - 2, CW, 64);
      g_ui_controls.add(M, ry, CW, rh, ID_MG_ROW_BASE + i, UI_CTL_TAP);
    }
    renderer->fill_rect(M, LY + rh * n - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
  }
  Kk::page_dots(renderer, LY + rh * n + 20, pages, m_page, 0);

  /* 底部操作 */
  const int BH = 60;
  const int BY = Kk::CONTENT_BOTTOM - BH;
  const int bw = (CW - Kk::SP_3) / 2;
  Kk::button(renderer, M, BY, bw, BH, "清理进度", false);
  Kk::button(renderer, M + bw + Kk::SP_3, BY, bw, BH, "重新扫描", true);
  g_ui_controls.add(M, BY, bw, BH, ID_MG_CLEAR, UI_CTL_TAP);
  g_ui_controls.add(M + bw + Kk::SP_3, BY, bw, BH, ID_MG_RESCAN, UI_CTL_TAP);
  ui_gray_end();
}

UiEventResult ShelfManagePage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_MG_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_SELECT_ALL)
  {
    bool all = m_count > 0;
    for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
    for (int i = 0; i < m_count; i++) m_sel[i] = !all;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_MG_ROW_BASE && id < ID_MG_ROW_BASE + ID_MG_ROWS)
  {
    int i = m_page * ID_MG_ROWS + (id - ID_MG_ROW_BASE);
    if (i < m_count) m_sel[i] = !m_sel[i];
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_CLEAR)
  {
    for (int i = 0; i < m_count; i++)
    {
      if (!m_sel[i]) continue;
      EpubListItem &it = epub_list_state.epub_list[i];
      it.current_section = 0;
      it.current_page = 0;
      it.pages_in_current_section = 0;
      it.current_offset = 0;
      it.progress_pct = 0;
      m_sel[i] = false;
    }
    save_reading_progress();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_PATH)
  {
    shelf_cycle_path();
    ui_covers_invalidate();
    shelf_scan_start();
    memset(m_sel, 0, sizeof(m_sel));
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_RESCAN)
  {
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
  (void)app;
  int pages = (m_count + ID_MG_ROWS - 1) / ID_MG_ROWS;
  if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages) { m_page++; return UiEventResult::HANDLED; }
  if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0) { m_page--; return UiEventResult::HANDLED; }
  return UiEventResult::IGNORED;
}

// ===========================================================================
// 后台书架扫描 + 索引缓存
// ===========================================================================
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
  int get_page_width() override { return Kk::W; }
  int get_page_height() override { return Kk::H; }
  int get_space_width() override { return 0; }
  int get_line_height() override { return 0; }
};

EpubListState s_scan_state;
volatile int s_scan_phase = 0;   /* 0 空闲 1 扫描中 2 完成 */
volatile int s_covers_dirty = 0;
rt_thread_t s_scan_thread = RT_NULL;

const char *const kShelfPaths[] = {"/sdcard/Documents", "/sdcard/Books", "/sdcard/books",
                                   "/sdcard", "/"};
const int kShelfPathCount = sizeof(kShelfPaths) / sizeof(kShelfPaths[0]);

void shelf_cycle_path()
{
  const char *cur = ui_settings().shelf_path;
  int idx = 0;
  for (int i = 0; i < kShelfPathCount; i++)
    if (!strcmp(kShelfPaths[i], cur)) { idx = i; break; }
  idx = (idx + 1) % kShelfPathCount;
  strncpy(ui_settings().shelf_path, kShelfPaths[idx], sizeof(ui_settings().shelf_path) - 1);
  ui_settings().shelf_path[sizeof(ui_settings().shelf_path) - 1] = 0;
  ui_settings_save_deferred();
}

#define SHELF_INDEX_PATH "/shelf.idx"

void shelf_index_save()
{
  int fd = open(SHELF_INDEX_PATH, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) { rt_kprintf("[shelf] index save open fail\n"); return; }
  /* 扫描结果为空多半是目录配置出了问题：不要用空结果覆盖原来的索引 */
  if (epub_list_state.num_epubs <= 0)
  {
    rt_kprintf("[shelf] scan found no books: keep the previous index\n");
    close(fd);
    return;
  }
  const char *hdr = "SHELF1\n";
  write(fd, hdr, 7);
  for (int i = 0; i < epub_list_state.num_epubs; i++)
  {
    const EpubListItem &it = epub_list_state.epub_list[i];
    char line[400];
    int l = rt_snprintf(line, sizeof(line), "%s\t%s\n", it.path, it.title);
    if (l > 0) write(fd, line, l);
  }
  close(fd);
  rt_kprintf("[shelf] index saved n=%d\n", epub_list_state.num_epubs);
}

bool shelf_index_load()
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
      it.current_offset = 0;
      it.progress_pct = 0;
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

void shelf_cache_ensure()
{
  if (epub_list_state.is_loaded) return;
  bool loaded = shelf_index_load();
  if (loaded && epub_list_state.num_epubs > 0) return;
  if (!loaded)
  {
    epub_list_state.num_epubs = 0;
    epub_list_state.is_loaded = true;
  }
  /* 索引不存在或为空：自动在书架目录里扫描一次（只扫该目录，不是全盘扫描） */
  rt_kprintf("[shelf] index empty: scanning %s\n", ui_settings().shelf_path);
  shelf_scan_start();
}

void shelf_scan_worker(void *param)
{
  (void)param;
  static NullRenderer nr;
  for (;;)
  {
    if (s_scan_phase != 1) { rt_thread_mdelay(100); continue; }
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

void shelf_scan_start()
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

// ===========================================================================
// 书库：继续阅读 + 全部图书（封面网格 / 列表）
// ===========================================================================
class LibraryTab
{
public:
  void invalidate() { m_loaded = false; }
  void enter(UiApp &app)
  {
    (void)app;
    ensureLoaded();
    /* 第一页始终展示继续阅读；书籍入口仍位于全部图书里。 */
    m_page = 0;
  }

  /* 保持每页四本，让真实封面有与设计稿接近的尺寸。 */
  int perPage() const { return 4; }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    ensureLoaded();
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    const int W = Kk::W, M = Kk::MARGIN, CW = Kk::CONTENT_W;
    const int count = bookCount();
    const bool list_view = ui_settings().shelf_list != 0;

    root_title(renderer, "书库");
    const int bcx = W - ROOT_M - 20, bcy = Kk::LARGETITLE_Y + 20;
    Kk::icon_button(renderer, bcx - 60, bcy, 56, list_view ? Kk::IC_GRID : Kk::IC_LIST, 26, false);
    g_ui_controls.add(bcx - 88, bcy - 28, 56, 56, ID_LIB_VIEW, UI_CTL_TAP);
    Kk::icon_button(renderer, bcx, bcy, 56, Kk::IC_REFRESH, 26, false);
    g_ui_controls.add(bcx - 28, bcy - 28, 56, 56, ID_LIB_RESCAN, UI_CTL_TAP);

    if (count == 0)
    {
      if (s_scan_phase == 1)
      {
        Kk::icon(renderer, Kk::IC_SHELF, W / 2, 280, 80, Kk::INK);
        Kk::text_c(renderer, W / 2, 366, "正在扫描书籍", Kk::T_TITLE2, true, Kk::INK);
        Kk::text_c(renderer, W / 2, 412, "存储卡较慢时需要多等一会儿", Kk::T_FOOTNOTE, false,
                   Kk::INK);
      }
      else
      {
        Kk::icon(renderer, Kk::IC_SHELF, W / 2, 280, 80, Kk::INK);
        Kk::text_c(renderer, W / 2, 366, "书库是空的", Kk::T_TITLE2, true, Kk::INK);
        Kk::text_c(renderer, W / 2, 412, "把 EPUB 放到存储卡的书籍目录，然后扫描", Kk::T_FOOTNOTE,
                   false, Kk::INK);
        const int bw = 320, bx = (W - bw) / 2;
        Kk::button(renderer, bx, 468, bw, 60, "扫描存储卡", true);
        g_ui_controls.add(bx, 468, bw, 60, ID_LIB_RESCAN, UI_CTL_TAP);
      }
      ui_gray_end();
      return;
    }

    const int per = perPage();
    int pages = (count + per - 1) / per;
    if (pages < 1) pages = 1;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;

    int last = g_last_read_index;
    const bool has_last = (last >= 0 && last < count);
    /* 为封面留下更充裕的高度，继续阅读只在书库第一页显示；翻页查看全部书。 */
    const bool show_last = has_last && m_page == 0;
    int section_y = 150;

    if (show_last)
    {
      const EpubListItem &it = epub_list_state.epub_list[last];
      Kk::text(renderer, ROOT_M, 138, "继续阅读", Kk::T_FOOTNOTE, false, Kk::INK);
      Kk::text_r(renderer, Kk::W - ROOT_M, 138, "点击继续  →", Kk::T_FOOTNOTE, false, Kk::INK);
      draw_cover(renderer, last, it, ROOT_M, 168, 138, 196);
      const int tx = 194, tw = Kk::W - ROOT_M - tx;
      Kk::text_fit(renderer, tx, 180, tw, book_title(it), Kk::T_TITLE1, true, Kk::INK);
      char chapter[64];
      if (it.pages_in_current_section > 0)
        rt_snprintf(chapter, sizeof(chapter), "第 %d 章 · 第 %d 页",
                    it.current_section + 1, it.current_page + 1);
      else
        rt_snprintf(chapter, sizeof(chapter), "第 %d 章", it.current_section + 1);
      Kk::text(renderer, tx, 230, chapter, Kk::T_SUBHEAD, false, Kk::INK);
      Kk::text(renderer, tx, 296, "阅读进度", Kk::T_SUBHEAD, false, Kk::INK);
      char pb[16];
      rt_snprintf(pb, sizeof(pb), "%d%%", book_pct(it));
      Kk::text_r(renderer, Kk::W - ROOT_M, 296, pb, Kk::T_SUBHEAD, true, Kk::INK);
      root_progress(renderer, tx, 330, tw, book_pct(it));
      g_ui_controls.add(M, 126, CW, 248, ID_HOME_CONTINUE, UI_CTL_TAP);
      section_y = 394;
    }

    Kk::text(renderer, ROOT_M, section_y, "全部图书", Kk::T_TITLE3, true, Kk::INK);
    char pg[24];
    rt_snprintf(pg, sizeof(pg), "%d / %d", m_page + 1, pages);
    Kk::text_r(renderer, Kk::W - ROOT_M, section_y + 4, pg, Kk::T_FOOTNOTE, false, Kk::INK);
    root_rule(renderer, section_y + 34);
    const int gy = section_y + 48;
    const int start = m_page * per;
    if (list_view)
    {
      const int rh = (862 - gy) / per;
      for (int i = 0; i < per; i++)
      {
        const int index = start + i;
        if (index >= count) break;
        const EpubListItem &it = epub_list_state.epub_list[index];
        const int ry = gy + i * rh;
        const int ch = rh - 16 < 112 ? rh - 16 : 112;
        draw_cover(renderer, index, it, ROOT_M, ry + 8, ch * 2 / 3, ch);
        const int tx = ROOT_M + ch * 2 / 3 + 20;
        Kk::text_fit(renderer, tx, ry + 18, Kk::W - ROOT_M - tx, book_title(it),
                     Kk::T_BODY, true, Kk::INK);
        char sub[48];
        rt_snprintf(sub, sizeof(sub), "第 %d 章 · 已读 %d%%", it.current_section + 1, book_pct(it));
        Kk::text(renderer, tx, ry + 52, sub, Kk::T_FOOTNOTE, false, Kk::INK);
        if (i + 1 < per && index + 1 < count) root_rule(renderer, ry + rh - 1);
        g_ui_controls.add(M, ry, CW, rh, ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
    }
    else
    {
      const int COLS = 4, gap = 16;
      const int cell = (ROOT_W - gap * (COLS - 1)) / COLS;
      const int ch = 218;
      const int cover_w = 154;
      for (int i = 0; i < per; i++)
      {
        const int index = start + i;
        if (index >= count) break;
        const EpubListItem &it = epub_list_state.epub_list[index];
        const int bx = ROOT_M + (i % COLS) * (cell + gap);
        const int by = gy;
        draw_cover(renderer, index, it, bx, by, cover_w, ch);
        Kk::text_fit(renderer, bx, by + ch + 12, cell, book_title(it), Kk::T_SUBHEAD, true, Kk::INK);
        char progress[32];
        rt_snprintf(progress, sizeof(progress), "已读 %d%%", book_pct(it));
        Kk::text(renderer, bx, by + ch + 42, progress, Kk::T_FOOTNOTE, false, Kk::INK);
        const int hit_x = i % COLS == 0 ? M : bx;
        const int hit_end = i % COLS == COLS - 1 ? Kk::W - M : bx + cell + gap;
        g_ui_controls.add(hit_x, by, hit_end - hit_x, ch + 72,
                          ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
    }
    /* 留白区提供手势提示，无需在底部再叠加第二条长线。 */
    Kk::text(renderer, ROOT_M, 877, "长按书籍管理", Kk::T_FOOTNOTE, false, Kk::INK);
    if (pages > 1)
      Kk::text_r(renderer, Kk::W - ROOT_M, 877, "上下滑动翻页", Kk::T_FOOTNOTE, false, Kk::INK);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)x; (void)y;
    int count = bookCount();
    if (id == ID_LIB_VIEW)
    {
      ui_settings().shelf_list = !ui_settings().shelf_list;
      ui_settings_save_deferred();
      m_page = 0;
      app.requestReinforce();
      return UiEventResult::HANDLED;
    }
    if (id == ID_LIB_RESCAN)
    {
      if (s_scan_phase != 1)
      {
        ui_covers_invalidate();
        shelf_scan_start();
        m_page = 0;
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_HOME_CONTINUE)
    {
      int last = g_last_read_index;
      if (last >= 0 && last < count)
      {
        epub_list_state.selected_item = last;
        app.push(new PageReader(last));
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_LIB_ROW_BASE && id < ID_LIB_ROW_BASE + ID_LIB_ROWS)
    {
      int index = m_page * perPage() + (id - ID_LIB_ROW_BASE);
      if (index >= 0 && index < count)
      {
        if (gesture == UiGesture::LONG)
        {
          app.push(new ShelfManagePage());
          return UiEventResult::HANDLED;
        }
        epub_list_state.selected_item = index;
        app.push(new PageReader(index));
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    int pages = (bookCount() + perPage() - 1) / perPage();
    if (pages < 1) pages = 1;
    if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages)
    {
      m_page++;
      app.requestReinforce();
      return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0)
    {
      m_page--;
      app.requestReinforce();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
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
    shelf_cache_ensure();   // 开机只读索引缓存；扫描只由用户手动触发
    m_loaded = true;
  }

  int m_page = 0;
  bool m_loaded = false;
};

// ===========================================================================
// 无封面时：白底圆角框 + 书名折行
// ===========================================================================
namespace
{
void draw_cover_initial(Renderer *r, int cx, int cy, int cover_w, int cover_h,
                        int lh, const char *title)
{
  Kk::outline(r, cx, cy, cover_w, cover_h, Kk::R_SMALL, Kk::HAIR);
  if (!title || !title[0]) title = "?";
  const int saved_px = epd_font_ft_get_size();
  const int saved_b = epd_font_ft_get_bold();
  const int px = cover_w >= 220 ? 24 : cover_w >= 110 ? 18 : 14;
  epd_font_ft_set_size(px);
  epd_font_ft_set_bold(0);
  lh = r->get_line_height();
  if (lh < 8) lh = 8;
  const int pad = cover_w >= 100 ? 10 : 6;
  const int inner_w = cover_w - pad * 2;
  int max_lines = (cover_h - pad * 2) / lh;
  if (max_lines > 10) max_lines = 10;
  if (inner_w > 8 && max_lines > 0)
  {
    int starts[10], lens[10];
    int li = Kk::wrap_lines(r, title, inner_w, px, false, starts, max_lines, lens);
    char buf[128];
    const int total_h = li * lh;
    int y0 = cy + (cover_h - total_h) / 2;
    for (int i = 0; i < li; i++)
    {
      int len = lens[i];
      if (len >= (int)sizeof(buf)) len = sizeof(buf) - 1;
      memcpy(buf, title + starts[i], len);
      buf[len] = '\0';
      bool truncated = (i == li - 1) && (starts[i] + len < (int)strlen(title));
      Kk::text_fit(r, cx + pad, y0 + i * lh, inner_w, buf, px, false, Kk::INK);
      (void)truncated;
    }
  }
  epd_font_ft_set_bold(saved_b);
  epd_font_ft_set_size(saved_px);
}
}

// ===========================================================================
// 文件：存储信息 + 工具；可进入目录浏览
// ===========================================================================
static const char kFilesRoot[] = "/sdcard";

class FilesTab
{
public:
  void invalidate() { m_loaded = false; m_stats_ms = 0; }
  FilesTab() : m_count(0), m_page(0), m_mode(0), m_cat(0), m_stats_ms(0), m_total_kb(0),
               m_free_kb(0), m_no_card(false)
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
    if (m_mode == 0) draw_launcher(renderer);
    else draw_browser(renderer);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_FILES_BACK) { m_mode = 0; return UiEventResult::HANDLED; }
    if (id == ID_FILES_BROWSE)
    {
      m_mode = 1; m_page = 0;
      strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
      m_path[sizeof(m_path) - 1] = '\0';
      rescan();
      return UiEventResult::HANDLED;
    }
    if (id >= ID_FILES_CAT_BASE && id < ID_FILES_CAT_BASE + 4)
    {
      m_cat = id - ID_FILES_CAT_BASE;
      m_page = 0;
      rescan();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_ALBUM) { app.push(new PageAlbum()); return UiEventResult::HANDLED; }
    if (id == ID_FILES_USB) { ui_usb_mode_request = 1; app.markDirty(); return UiEventResult::HANDLED; }
    if (id == ID_FILES_PAN)
    {
      if (!bluetooth_ui_enabled) bluetooth_pending_toggle = true;
      return UiEventResult::HANDLED;
    }
    if (id >= ID_FILES_ROW_BASE && id < ID_FILES_ROW_BASE + FILES_ROWS)
    {
      int index = m_page * FILES_ROWS + (id - ID_FILES_ROW_BASE);
      if (index >= 0 && index < m_count)
      {
        Entry &e = m_entries[index];
        if (e.dir) enterDir(e.name);
        else
        {
          int n = strlen(e.name);
          const bool is_epub = n > 5 && !strcasecmp(e.name + n - 5, ".epub");
          const bool is_txt = n > 4 && !strcasecmp(e.name + n - 4, ".txt");
          if (is_epub || is_txt)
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
    int pages = (m_count + FILES_ROWS - 1) / FILES_ROWS;
    if (pages < 1) pages = 1;
    if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages) { m_page++; return UiEventResult::HANDLED; }
    if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0) { m_page--; return UiEventResult::HANDLED; }
    return UiEventResult::IGNORED;
  }

private:
  static const int FILES_ROWS = 6;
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

  bool ext_match(const char *name) const
  {
    int n = strlen(name);
    auto endswith = [&](const char *ext) {
      int e = strlen(ext);
      return n >= e && !strcasecmp(name + n - e, ext);
    };
    if (m_cat == 1) return endswith(".epub") || endswith(".txt");
    if (m_cat == 2) return endswith(".ttf") || endswith(".otf");
    if (m_cat == 3) return endswith(".jpg") || endswith(".jpeg") || endswith(".png") || endswith(".bmp");
    return true;
  }

  void rescan()
  {
    m_count = 0;
    m_page = 0;
    m_loaded = true;
    DIR *dir = opendir(m_path);
    if (!dir) { m_no_card = true; return; }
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
        if (!ext_match(e.name)) continue;
      }
      m_count++;
    }
    closedir(dir);
    for (int i = 1; i < m_count; i++)
    {
      Entry key = m_entries[i];
      int j = i - 1;
      while (j >= 0 && entry_cmp(m_entries[j], key) > 0) { m_entries[j + 1] = m_entries[j]; j--; }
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

  void openEpub(UiApp &app, const char *full)
  {
    int index = -1;
    for (int i = 0; i < epub_list_state.num_epubs; i++)
      if (!strcmp(epub_list_state.epub_list[i].path, full)) { index = i; break; }
    if (index < 0)
    {
      if (epub_list_state.num_epubs >= MAX_EPUB_LIST_SIZE) return;
      index = epub_list_state.num_epubs++;
      EpubListItem &it = epub_list_state.epub_list[index];
      memset(&it, 0, sizeof(it));
      strncpy(it.path, full, MAX_PATH_SIZE - 1);
      const char *base = strrchr(full, '/');
      base = base ? base + 1 : full;
      size_t title_len = strlen(base);
      if (title_len > 5 && !strcasecmp(base + title_len - 5, ".epub")) title_len -= 5;
      else if (title_len > 4 && !strcasecmp(base + title_len - 4, ".txt")) title_len -= 4;
      if (title_len >= MAX_TITLE_SIZE) title_len = MAX_TITLE_SIZE - 1;
      memcpy(it.title, base, title_len);
      it.title[title_len] = 0;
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
    else
    {
      m_total_kb = 0;
      m_free_kb = 0;
    }
  }

  void draw_launcher(Renderer *renderer)
  {
    root_title(renderer, "文件");
    Kk::text(renderer, ROOT_M, 144, "存储卡", Kk::T_FOOTNOTE, false, Kk::INK);
    if (m_total_kb)
    {
      const uint32_t used_kb = m_free_kb < m_total_kb ? m_total_kb - m_free_kb : 0;
      char used[32], total[32], detail[64];
      fmt_size(used_kb, used, sizeof(used));
      fmt_size(m_total_kb, total, sizeof(total));
      Kk::text(renderer, ROOT_M, 180, used, Kk::T_TITLE1, true, Kk::INK);
      rt_snprintf(detail, sizeof(detail), "已用 / 共 %s", total);
      int detail_x = ROOT_M + Kk::text_width(renderer, used, Kk::T_TITLE1, true) + 24;
      if (detail_x < ROOT_M + 190) detail_x = ROOT_M + 190;
      Kk::text_fit(renderer, detail_x, 194, Kk::W - ROOT_M - detail_x,
                   detail, Kk::T_FOOTNOTE, false, Kk::INK);
      root_progress(renderer, ROOT_M, 253, ROOT_W,
                    (int)((uint64_t)used_kb * 100 / m_total_kb));
    }
    else
      Kk::text(renderer, ROOT_M, 184, "存储卡不可用", Kk::T_TITLE2, true, Kk::INK);
    Kk::text(renderer, ROOT_M, 274, "书籍、字体与图片都在这里", Kk::T_FOOTNOTE, false, Kk::INK);
    root_rule(renderer, 326);
    // The storage summary and its row both open the existing browser.
    g_ui_controls.add(Kk::MARGIN, 136, Kk::CONTENT_W, 196, ID_FILES_BROWSE, UI_CTL_TAP);

    const char *pan = !bluetooth_ui_enabled ? "已关闭" :
                      (g_bluetooth_connected ? "已连接" : "未连接");
    struct ToolRow { Kk::Icon icon; const char *title; const char *hint; const char *value; int id; };
    const ToolRow rows[] = {
        {Kk::IC_FILES, "存储空间", "浏览文件与目录", "", ID_FILES_BROWSE},
        {Kk::IC_IMAGE, "相册", "查看存储卡里的图片", "", ID_FILES_ALBUM},
        {Kk::IC_USB, "U 盘模式", "连接电脑，传输文件", "", ID_FILES_USB},
        {Kk::IC_BT, "蓝牙联网", "通过手机代理联网", pan, ID_FILES_PAN}};
    for (int i = 0; i < 4; i++)
    {
      const int ry = 332 + i * 117;
      Kk::icon(renderer, rows[i].icon, ROOT_M + 14, ry + 48, 28, Kk::INK);
      Kk::text(renderer, ROOT_M + 54, ry + 28, rows[i].title, 24, true, Kk::INK);
      Kk::text(renderer, ROOT_M + 54, ry + 60, rows[i].hint, Kk::T_FOOTNOTE, false, Kk::INK);
      if (rows[i].value[0])
        Kk::text_r(renderer, Kk::W - ROOT_M - 51, ry + 32, rows[i].value,
                   Kk::T_FOOTNOTE, false, Kk::INK);
      Kk::icon(renderer, Kk::IC_CHEVRON_R, Kk::W - ROOT_M - 12, ry + 48, 24, Kk::INK);
      if (i < 3) root_rule(renderer, ry + 115, 54);
      g_ui_controls.add(Kk::MARGIN, ry, Kk::CONTENT_W, 117, rows[i].id, UI_CTL_TAP);
    }
  }

  void draw_browser(Renderer *renderer)
  {
    const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
    Kk::nav_bar(renderer, "存储卡", ID_FILES_BACK);
    static const char *labels[4] = {"全部", "书籍", "字体", "图片"};
    Kk::segmented(renderer, M, Kk::NAV_H + Kk::SP_3, CW, 48, labels, 4, m_cat,
                  ID_FILES_CAT_BASE);
    int pages = (m_count + FILES_ROWS - 1) / FILES_ROWS;
    if (pages < 1) pages = 1;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;
    const int LY = Kk::NAV_H + Kk::SP_3 + 48 + Kk::SP_4;
    if (m_count == 0)
    {
      Kk::text_c(renderer, Kk::W / 2, 320, m_no_card ? "存储卡不可用" : "这里还没有文件",
                 Kk::T_TITLE3, false, Kk::INK);
      return;
    }
    const int rh = Kk::ROW_H_PLAIN;
    const int n = m_count - m_page * FILES_ROWS;
    const int rows = n < FILES_ROWS ? n : FILES_ROWS;
    for (int i = 0; i < rows; i++)
    {
      Entry &e = m_entries[m_page * FILES_ROWS + i];
      const int ry = LY + i * rh;
      const int cy = ry + rh / 2;
      Kk::icon(renderer, e.dir ? Kk::IC_FILES : Kk::IC_BOOK, M + 28, cy, 28, Kk::INK);
      int right = M + CW - 24;
      if (e.dir)
      {
        Kk::icon(renderer, Kk::IC_CHEVRON_R, M + CW - 24, cy, 22, Kk::INK);
        right -= 30;
      }
      else
      {
        char sz[32];
        fmt_size((e.size + 1023) / 1024, sz, sizeof(sz));
        Kk::text_r(renderer, right, cy - Kk::T_FOOTNOTE / 2, sz, Kk::T_FOOTNOTE, false, Kk::INK);
        right -= Kk::text_width(renderer, sz, Kk::T_FOOTNOTE) + 14;
      }
      Kk::text_fit(renderer, M + 60, cy - Kk::T_BODY / 2, right - (M + 60) - 10, e.name,
                   Kk::T_BODY, false, Kk::INK);
      if (i < rows - 1) Kk::separator(renderer, M, ry + rh - 2, CW, 60);
      g_ui_controls.add(M, ry, CW, rh, ID_FILES_ROW_BASE + i, UI_CTL_TAP);
    }
    renderer->fill_rect(M, LY + rh * rows - Kk::HAIR, CW, Kk::HAIR, Kk::INK);
    if (pages > 1)
    {
      char pg[24];
      rt_snprintf(pg, sizeof(pg), "第 %d 页，共 %d 页 · 上下滑动翻页", m_page + 1, pages);
      Kk::group_footer(renderer, LY + rh * rows + Kk::SP_4, pg);
    }
  }

  Entry m_entries[MAX_ENTRIES];
  int m_count;
  int m_page;
  bool m_loaded = false;
  bool m_no_card;
  int m_mode;
  int m_cat;
  rt_tick_t m_stats_ms;
  uint32_t m_total_kb, m_free_kb;
  char m_path[128];
};

// ===========================================================================
// 设置：首页 + 子页（显示与亮度 / 蓝牙与联网 / 锁屏与电源 / 关于本机）
// ===========================================================================
class SettingsTab
{
public:
  void draw(Renderer *renderer)
  {
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    root_title(renderer, "设置");
    Kk::text(renderer, ROOT_M, 152, "阅读", Kk::T_FOOTNOTE, false, Kk::INK);
    Kk::text(renderer, ROOT_M, 335, "设备", Kk::T_FOOTNOTE, false, Kk::INK);
    Kk::text(renderer, ROOT_M, 590, "信息", Kk::T_FOOTNOTE, false, Kk::INK);
    struct SettingRow { int y; const char *label; const char *value; int id; bool separator; };
    const SettingRow rows[] = {
        {178, "阅读设置", "字体 · 字号 · 排版", ID_SET_ROW_BASE, true},
        {249, "书库显示", ui_settings().shelf_list ? "列表" : "封面网格", ID_SET_ROW_BASE + 1, false},
        {362, "显示与亮度", "前光 · 刷新", ID_SET_ROW_BASE + 2, true},
        {433, "蓝牙与联网", !bluetooth_ui_enabled ? "已关闭" :
         (g_bluetooth_connected ? "已连接" : "未连接"), ID_SET_ROW_BASE + 3, true},
        {504, "锁屏与电源", sleep_text(screen_get_timeout_shutdown_minutes()), ID_SET_ROW_BASE + 4, false},
        {617, "关于本机", "", ID_SET_ROW_BASE + 5, false}};
    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
    {
      const SettingRow &row = rows[i];
      Kk::text(renderer, ROOT_M, row.y + 15, row.label, 24, true, Kk::INK);
      if (row.value[0])
        Kk::text_r(renderer, Kk::W - ROOT_M - 42, row.y + 19, row.value,
                   Kk::T_FOOTNOTE, false, Kk::INK);
      Kk::icon(renderer, Kk::IC_CHEVRON_R, Kk::W - ROOT_M - 12, row.y + 30, 24, Kk::INK);
      if (row.separator) root_rule(renderer, row.y + 66);
      g_ui_controls.add(Kk::MARGIN, row.y, Kk::CONTENT_W, 68, row.id, UI_CTL_TAP);
    }
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_SET_ROW_BASE)
    {
      app.push(new ReadingSettingsPage());
      return UiEventResult::HANDLED;
    }
    if (id == ID_SET_ROW_BASE + 1)
    {
      ui_settings().shelf_list = !ui_settings().shelf_list;
      ui_settings_save_deferred();
      return UiEventResult::HANDLED;
    }
    if (id == ID_SET_ROW_BASE + 2) { app.push(new SettingsSubPage(0)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 3) { app.push(new SettingsSubPage(1)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 4) { app.push(new SettingsSubPage(2)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 5) { app.push(new SettingsSubPage(3)); return UiEventResult::HANDLED; }
    return UiEventResult::IGNORED;
  }
};

// ===========================================================================
// RootPage：三个标签页 + 状态栏/标签栏
// ===========================================================================
RootPage::RootPage() : m_tab(0)
{
  m_lib = new LibraryTab();
  m_files = new FilesTab();
  m_settings = new SettingsTab();
}

RootPage::~RootPage()
{
  delete m_lib;
  delete m_files;
  delete m_settings;
}

void RootPage::enter(UiApp &app)
{
  app.resetMargins();
  m_lib->enter(app);
}

void RootPage::onStorageExit()
{
  epub_list_state.is_loaded = false;
  ui_covers_invalidate();
  shelf_scan_start();
  m_lib->invalidate();
  m_files->invalidate();
}

void RootPage::switchTab(UiApp &app, int tab)
{
  if (tab < 0) tab = 0;
  if (tab > UiTheme::TAB_COUNT - 1) tab = UiTheme::TAB_COUNT - 1;
  const bool changed = (tab != m_tab);
  m_tab = tab;
  if (changed)
  {
    if (tab == 0) m_lib->enter(app);
    else if (tab == 1) m_files->enter(app);
    /* 封面到纯白页面属于大面积变化；重驱一次以减少照片中可见的旧封面残影。 */
    app.requestReinforce();
  }
  app.markDirty();
}

void RootPage::draw(UiApp &app, Renderer *renderer)
{
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  if (s_covers_dirty) { s_covers_dirty = 0; ui_covers_invalidate(); }

  switch (m_tab)
  {
  case 0: m_lib->draw(app, renderer); break;
  case 1: m_files->draw(app, renderer); break;
  default: m_settings->draw(renderer); break;
  }

  ui_gray_end();
  ui_draw_chrome(renderer, m_tab);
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
  case 0: return m_lib->onControl(app, id, gesture, x, y);
  case 1: return m_files->onControl(app, id, gesture, x, y);
  default: return m_settings->onControl(app, id, gesture, x, y);
  }
}

UiEventResult RootPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN && input.start_y < Kk::STATUS_H + 20)
  {
    app.push(new QuickPanelPage());
    return UiEventResult::HANDLED;
  }
  UiEventResult own = UiEventResult::IGNORED;
  switch (m_tab)
  {
  case 0: own = m_lib->onInput(app, input); break;
  case 1: own = m_files->onInput(app, input); break;
  default: break;
  }
  if (own != UiEventResult::IGNORED) return own;
  if (input.gesture == UiGesture::SWIPE_LEFT) { switchTab(app, m_tab + 1); return UiEventResult::HANDLED; }
  if (input.gesture == UiGesture::SWIPE_RIGHT) { switchTab(app, m_tab - 1); return UiEventResult::HANDLED; }
  return UiEventResult::IGNORED;
}

// ===========================================================================
// 设置子页
// ===========================================================================
void SettingsSubPage::applyLight(int id, int x)
{
  /* 与 draw() 里的档位条几何一致：左起 M+20，宽 CW-40。 */
  int *value = (id <= ID_SET_COLD_BAR) ? &ui_settings().cold : &ui_settings().warm;
  if (id == ID_SET_COLD_MINUS || id == ID_SET_WARM_MINUS)
  {
    if (*value > 0) --*value;
  }
  else if (id == ID_SET_COLD_PLUS || id == ID_SET_WARM_PLUS)
  {
    if (*value < 100) ++*value;
  }
  else
  {
    const int pct = Kk::level_bar_value_at(Kk::MARGIN + 20, Kk::CONTENT_W - 40, x);
    if (pct < 0) return;
    *value = pct;
  }
  ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
}

void SettingsSubPage::draw(UiApp &app, Renderer *r)
{
  (void)app;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  r->clear_screen();
  ui_gray_begin();
  static const char *titles[4] = {"显示与亮度", "蓝牙与联网", "锁屏与电源", "关于本机"};
  Kk::nav_bar(r, titles[m_kind], ID_SET_BACK);
  const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
  int y = Kk::NAV_H + Kk::SP_4;
  char pan[32];
  rt_snprintf(pan, sizeof(pan), "%s",
              !bluetooth_ui_enabled ? "未开启" : (g_bluetooth_connected ? "已联网" : "已开启"));

  if (m_kind == 0)
  {
    Kk::group_header(r, y, "前光");
    const int SY = y + GROUP_HEAD_GAP, RH = 88;
    struct { const char *label; int value; int minus; int plus; int bar; } sl[2] = {
        {"背光强度", ui_settings().cold, ID_SET_COLD_MINUS, ID_SET_COLD_PLUS, ID_SET_COLD_BAR},
        {"暖光", ui_settings().warm, ID_SET_WARM_MINUS, ID_SET_WARM_PLUS, ID_SET_WARM_BAR}};
    for (int i = 0; i < 2; i++)
    {
      const int ry = SY + i * RH;
      Kk::text(r, M + 20, ry + 12, sl[i].label, Kk::T_BODY, false, Kk::INK);
      char vb[16];
      rt_snprintf(vb, sizeof(vb), "%d%%", sl[i].value);
      Kk::text_r(r, M + CW - 20, ry + 14, vb, Kk::T_CALLOUT, false, Kk::INK);
      Kk::level_bar(r, M + 20, ry + 62, CW - 40, sl[i].value, sl[i].minus, sl[i].plus,
                    sl[i].bar);
      if (i == 0) Kk::separator(r, M, ry + RH - 2, CW, 20);
    }
    y = SY + RH * 2 + GROUP_TAIL_GAP;
    Kk::group_header(r, y, "屏幕");
    Row rows[4] = {
        {Kk::IC_REFRESH, "驱动刷新模式", refresh_mode_text(), false, false, true, ID_SET_REFRESH},
        {Kk::IC_CHECK, "全局官方波形", "", true, ui_settings().official_refresh != 0, false,
         ID_SET_OFFICIAL},
        {Kk::IC_IMAGE, "界面灰阶抗锯齿", "", true, ui_settings().ui_gray_aa != 0, false, ID_SET_AA},
        {Kk::IC_CHECK, "清除残影", "立即全刷", false, false, true, ID_SET_FULL}};
    draw_group(r, y + GROUP_HEAD_GAP, rows, 4);
  }
  else if (m_kind == 1)
  {
    Kk::group_header(r, y, "蓝牙");
    Row bt[2] = {
        {Kk::IC_BT, "蓝牙", "", true, bluetooth_ui_enabled != 0, false, ID_SET_BT},
        {Kk::IC_HOTSPOT, "蓝牙联网", pan, false, false, true, ID_SET_PAN}};
    draw_group(r, y + GROUP_HEAD_GAP, bt, 2);
    Kk::group_footer(r, y + GROUP_HEAD_GAP + Kk::ROW_H * 2 + Kk::SP_3,
                     "通过蓝牙连接手机的个人热点上网。");
    y += GROUP_HEAD_GAP + Kk::ROW_H * 2 + GROUP_TAIL_GAP + Kk::T_FOOTNOTE + Kk::SP_3;
    Kk::group_header(r, y, "通用");
    Row gen[2] = {
        {Kk::IC_CLOCK, "日期与时间", "自动", false, false, true, 0},
        {Kk::IC_FONT, "语言", "简体中文", false, false, true, 0}};
    draw_group(r, y + GROUP_HEAD_GAP, gen, 2);
  }
  else if (m_kind == 2)
  {
    static const char *kLockStyles[4] = {"阅读票根", "书封", "书架拼贴", "纯色"};
    int ls = ui_settings().lock_style;
    if (ls < 0 || ls > 3) ls = 0;
    Kk::group_header(r, y, "锁屏");
    Row lock[1] = {
        {Kk::IC_LOCK, "锁屏样式", kLockStyles[ls], false, false, true, ID_SET_LOCK_STYLE}};
    draw_group(r, y + GROUP_HEAD_GAP, lock, 1);
    y += GROUP_HEAD_GAP + Kk::ROW_H + GROUP_TAIL_GAP;
    Kk::group_header(r, y, "电源");
    Row power[2] = {
        {Kk::IC_MOON, "自动休眠", sleep_text(screen_get_timeout_shutdown_minutes()), false, false,
         true, ID_SET_SLEEP},
        {Kk::IC_REFRESH, "清除残影", "立即全刷", false, false, true, ID_SET_FULL}};
    draw_group(r, y + GROUP_HEAD_GAP, power, 2);
    Kk::group_footer(r, y + GROUP_HEAD_GAP + Kk::ROW_H * 2 + Kk::SP_3,
                     "无操作达到设定时间后自动锁屏休眠。");
  }
  else
  {
    Battery *b = UiServices::battery();
    char batt[32], stor[64];
    const int pct = b ? b->get_percentage() : -1;
    rt_snprintf(batt, sizeof(batt), "%d%% · %s", pct < 0 ? 0 : pct,
                (b && b->is_charging()) ? "充电中" : "使用电池");
    struct statfs st;
    memset(&st, 0, sizeof(st));
    if (statfs("/sdcard", &st) == 0 && st.f_blocks)
      rt_snprintf(stor, sizeof(stor), "%lu MB / %lu MB",
                  (unsigned long)(((uint64_t)st.f_blocks - st.f_bfree) * st.f_bsize / 1048576),
                  (unsigned long)((uint64_t)st.f_blocks * st.f_bsize / 1048576));
    else rt_snprintf(stor, sizeof(stor), "未插入存储卡");
    Kk::group_header(r, y, "设备");
    Row info[4] = {
        {Kk::IC_INFO, "型号", "ink601", false, false, false, 0},
        {Kk::IC_IMAGE, "屏幕", "6 寸 · 16 灰阶", false, false, false, 0},
        {Kk::IC_BT, "电池", batt, false, false, false, 0},
        {Kk::IC_FILES, "存储卡", stor, false, false, false, 0}};
    draw_group(r, y + GROUP_HEAD_GAP, info, 4);
    Kk::group_footer(r, y + GROUP_HEAD_GAP + Kk::ROW_H * 4 + Kk::SP_3,
                     "自研固件 · RT-Thread · SiFli SF32LB52X");
  }
  ui_gray_end();
}

UiEventResult SettingsSubPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)y;
  UiSettingsData &s = ui_settings();
  if (id == ID_SET_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
  if (id >= ID_SET_COLD_MINUS && id <= ID_SET_WARM_BAR)
  {
    /* 前光档位条：加减每次 1%，点方框直接跳到对应档位。 */
    applyLight(id, x);
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_SET_BT:
  case ID_SET_PAN:
    if (!bluetooth_ui_enabled) bluetooth_pending_toggle = true;
    break;
  case ID_SET_AA:
    s.ui_gray_aa = s.ui_gray_aa ? 0 : 1;
    ui_settings_save_deferred();
    break;
  case ID_SET_OFFICIAL:
    s.official_refresh = s.official_refresh ? 0 : 1;
    ui_board_epd_set_official_only(s.official_refresh);
    ui_settings_save_deferred();
    break;
  case ID_SET_REFRESH:
    screen_cycle_full_refresh_period(true);   /* 内部已保存 /refresh.cfg，不再重复写 */
    ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
    break;
  case ID_SET_FULL:
    ui_board_epd_request_full();
    break;
  case ID_SET_LOCK_STYLE:
    s.lock_style = (s.lock_style + 1) % 4;
    ui_settings_save_deferred();
    break;
  case ID_SET_SLEEP:
  {
    static const int opts[] = {0, 5, 10, 15, 30, 60};
    int cur = screen_get_timeout_shutdown_minutes();
    int next = opts[0];
    for (unsigned i = 0; i < sizeof(opts) / sizeof(opts[0]); i++)
      if (opts[i] == cur) { next = opts[(i + 1) % (sizeof(opts) / sizeof(opts[0]))]; break; }
    s.timeout_min = next;
    screen_init(next);
    ui_settings_save_deferred();
    break;
  }
  default:
    return UiEventResult::IGNORED;
  }
  app.markDirty();
  return UiEventResult::HANDLED;
}

UiEventResult SettingsSubPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
