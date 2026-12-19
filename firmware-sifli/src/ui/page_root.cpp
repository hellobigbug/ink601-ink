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
#include "boards/battery/Battery.h"
#include "epub_screen.h"
#include "page_reader.h"
#include "reader_session.h"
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
extern "C" int book_epub_metadata_cached(const char *path, char *title, size_t title_cap,
                                         char *author, size_t author_cap);

namespace
{
/* 打开书籍前先立即刷一页“正在打开”提示：EPD 扫描在后台进行，用户点下去
 * 几十毫秒内就能看到反馈，不再对着旧页面干等几秒。 */
void show_opening_hint(UiApp &app, const char *title)
{
  Renderer *r = app.renderer();
  if (!r) return;
  for (int i = 0; i < 200 && r->flush_pending(); ++i)
  {
    r->poll_rescan();
    if (r->flush_pending()) rt_thread_mdelay(5);
  }
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::set_bw(true);
  r->clear_screen();
  Kk::text_c(r, Kk::W / 2, 418, "正在打开", 38, true, Kk::INK);
  if (title && title[0])
  {
    char shown[48];
    size_t n = strlen(title);
    if (n >= sizeof(shown)) n = sizeof(shown) - 1;
    while (n > 0 && ((unsigned char)title[n] & 0xC0) == 0x80) --n;
    memcpy(shown, title, n);
    shown[n] = 0;
    Kk::text_c(r, Kk::W / 2, 492, shown, Kk::PX_BODY, false, Kk::INK);
  }
  Kk::text_c(r, Kk::W / 2, 560, "请稍候…", Kk::PX_SMALL, false, Kk::SUBTLE);
  ui_board_epd_request_partial();
  r->flush_display();
}

  // 底栏 / 书库
  const int ID_NAV_BASE = 1;        // 1..3
  const int ID_LIB_VIEW = 10;
  const int ID_LIB_RESCAN = 11;
  const int ID_HOME_CONTINUE = 13;
  const int ID_ALL_TAG = 14;
  const int ID_LIB_ROW_BASE = 20;
  const int ID_LIB_ROWS = 12;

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
  const int ID_SET_LIGHT = 126;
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
  const int ID_MG_DELETE = 223;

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

  /* “全部书籍”标签与书架面板连成一体：逐行扫描填充合并后的轮廓，
   * 顶部 18px 圆角、左侧衔接内凹 R28、右侧 R160 大圆弧平滑收进面板右边，
   * 底部与面板同色无缝衔接，无凸角、无缝隙。 */
  void draw_all_tag_merged(Renderer *r)
  {
    const int cx = 628, top = 84, jt = 144, bh = 98;
    const float slope = 0.176327f;
    const float th = bh - (jt - top) * slope;            /* 87.42 */
    const float topLx = cx - th, topRx = cx + th;        /* 540.58 / 715.42 */
    const float cLx = topLx + 18.0f * 0.8391f, cLy = top + 18.0f; /* 左侧顶部圆角圆心 */
    const float cRx = topRx - 18.0f * 0.8391f;           /* 右侧顶部圆角圆心 */
    const float fLx = (cx - bh) - 28.0f * 0.8391f, fLy = jt - 28.0f;
    const float rCx = 566.0f, rCy = 158.0f;              /* 右侧 R160 圆弧圆心 */
    for (int y = top; y <= 158; y++)
    {
      float l, rr;
      if (y < jt)
      {
        if (y <= 98) l = cLx - sqrtf(324.0f - (float)(y - 102) * (y - 102));
        else if (y <= 120) l = topLx - (float)(y - top) * slope;
        else l = fLx + sqrtf(784.0f - (float)(y - (int)fLy) * (y - (int)fLy));
        if (y <= 98) rr = cRx + sqrtf(324.0f - (float)(y - 102) * (y - 102));
        else if (y <= 130) rr = topRx + (float)(y - top) * slope;
        else rr = rCx + sqrtf(25600.0f - (float)(y - 158) * (y - 158));
      }
      else
      {
        l = 530.0f;
        rr = rCx + sqrtf(25600.0f - (float)(y - 158) * (y - 158));
      }
      int x0 = (int)floorf(l + 0.5f);
      int x1 = (int)floorf(rr + 0.5f);
      if (x0 < 32) x0 = 32;
      if (x1 > 725) x1 = 725;
      if (x1 >= x0) r->fill_rect(x0, y, x1 - x0 + 1, 1, Kk::G_CARD);
    }
  }

  void draw_cover(Renderer *r, int index, const EpubListItem &it, int x, int y, int w, int h)
  {
    ui_cover_prefetch(index);
    if (!ui_cover_blit_cover_cached(r, index, x, y, w, h))
      ui_cover_draw_generated(r, x, y, w, h, book_title(it), it.path);
    ui_cover_round_corners(r, x, y, w, h, 5, Kk::G_CARD);
  }

  void draw_title_fit_c(Renderer *r, int cx, int y, int max_w, const char *title, int px,
                        bool bold, uint8_t color)
  {
    if (Kk::text_width(r, title, px, bold) <= max_w)
    {
      Kk::text_c(r, cx, y, title, px, bold, color);
      return;
    }
    char buf[96];
    int n = 0;
    while (title[n] && n < (int)sizeof(buf) - 4)
    {
      unsigned char c = (unsigned char)title[n];
      int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
      memcpy(buf + n, title + n, len);
      n += len;
      buf[n] = 0;
      if (Kk::text_width(r, buf, px, bold) + Kk::text_width(r, "…", px, bold) > max_w) { n -= len; break; }
    }
    buf[n] = 0;
    strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
    Kk::text_c(r, cx, y, buf, px, bold, color);
  }

  void draw_cover_tag(Renderer *r, int x, int y, int w, int h, int pct)
  {
    char buf[12];
    rt_snprintf(buf, sizeof(buf), "%d%%", pct);
    const int tw = Kk::text_width(r, buf, 20, true) + 12;
    const int th = 30;
    const int tx = x + w - 6 - tw, ty = y + h - 6 - th;
    Kk::fill(r, tx, ty, tw, th, 4, Kk::PAPER);
    ui_round_stroke(r, tx, ty, tw, th, 4, 1, 136);
    Kk::text_c(r, tx + tw / 2, ty + 4, buf, 20, true, Kk::INK);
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
    (void)icons;
    const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
    const int rh = 84;
    Kk::panel(r, M, y, CW, rh * n, 8, Kk::G_CARD);
    for (int i = 0; i < n; i++)
    {
      const Row &row = rows[i];
      const int ry = y + i * rh;
      const int cy = ry + rh / 2;
      const int lx = M + 40;
      int right = M + CW - 40;
      if (row.toggle)
      {
        Kk::toggle(r, right, cy, row.on);
        right -= 84;
      }
      else
      {
        if (row.chevron)
        {
          Kk::icon(r, Kk::IC_CHEVRON_R, M + CW - 38, cy, 22, Kk::INK);
          right -= 30;
        }
        if (row.value && row.value[0])
        {
          Kk::text_r(r, right, cy - 9, row.value, 22, false, Kk::G_MUTE);
          right -= Kk::text_width(r, row.value, 18) + 16;
        }
      }
      Kk::text_fit(r, lx, cy - 12, right - lx, row.label, 22, true, Kk::INK);
      if (i < n - 1) Kk::rule_full(r, M, ry + rh - 1, CW, Kk::G_RULE);
      if (row.id) g_ui_controls.add(M, ry, CW, rh, row.id, UI_CTL_TAP);
    }
  }

  // 分组之间的固定节奏
  const int GROUP_HEAD_GAP = 32;
  const int GROUP_TAIL_GAP = 32;

  // Root tabs use the paper concept's inset rules and unboxed navigation.
  const int ROOT_M = 32;
  const int ROOT_W = Kk::W - ROOT_M * 2;

  void root_rule(Renderer *r, int y, int inset = 0)
  {
    Kk::rule_full(r, ROOT_M + inset, y, ROOT_W - inset, Kk::G_RULE);
  }

  void root_title(Renderer *r, const char *title)
  {
    Kk::text(r, ROOT_M, 56, title, 44, true, Kk::INK);
  }

  void root_dots(Renderer *r)
  {
    /* 页眉右侧点阵装饰 */
    for (int j = 0; j < 3; j++)
      for (int i = 0; i < 6; i++)
        r->fill_rect(602 + i * 16, 48 + j * 16, 1, 1, Kk::G_TRACK);
    for (int j = 0; j < 3; j++)
      for (int i = 0; i < 6; i++)
      {
        if ((i * 3 + j * 2) % 7 == 0)
          r->fill_circle(602 + i * 16, 48 + j * 16, 2, Kk::G_RULE);
        else if ((i + j) % 2 == 0)
          r->fill_circle(602 + i * 16, 48 + j * 16, 1, Kk::G_RULE);
      }
    r->fill_rect(710, 54, 7, 2, Kk::G_RULE);
    r->fill_rect(712, 52, 2, 7, Kk::G_RULE);
  }

  void root_progress(Renderer *r, int x, int y, int w, int pct)
  {
    Kk::progress_bar(r, x, y, w, pct, 16);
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
  Renderer *r = renderer;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  r->clear_screen();
  ui_gray_begin();
  m_count = epub_list_state.num_epubs;
  if (m_count > 64) m_count = 64;

  Kk::nav_bar(r, "管理书库", ID_MG_BACK);
  const int pages = (m_count + ID_MG_ROWS - 1) / ID_MG_ROWS;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;
  bool all = m_count > 0;
  for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
  Kk::text_r(r, 702, 60, all ? "取消全选" : "全选", 20, true, Kk::INK);
  g_ui_controls.add(Kk::W - 190, 40, 160, 56, ID_MG_SELECT_ALL, UI_CTL_TAP);

  /* 扫描目录 */
  Kk::panel(r, 32, 128, 694, 84, 8, Kk::G_CARD);
  Kk::text(r, 72, 156, "扫描目录", 22, true, Kk::INK);
  Kk::text_r(r, 658, 160, ui_settings().shelf_path, 22, false, Kk::G_MUTE);
  Kk::icon(r, Kk::IC_CHEVRON_R, 688, 170, 22, Kk::INK);
  g_ui_controls.add(32, 128, 694, 84, ID_MG_PATH, UI_CTL_TAP);

  if (m_count == 0)
  {
    Kk::text_c(r, Kk::W / 2, 340, "书库是空的", 28, true, Kk::INK);
    Kk::text_c(r, Kk::W / 2, 390, "把 EPUB 放到存储卡后重新扫描", 20, false, Kk::G_MUTE);
  }

  const int LY = 244, rh = 86;
  const int shown = m_count - m_page * ID_MG_ROWS;
  const int n = shown < 0 ? 0 : (shown < ID_MG_ROWS ? shown : ID_MG_ROWS);
  if (n > 0)
  {
    Kk::panel(r, 32, LY, 694, rh * n, 8, Kk::G_CARD);
    for (int i = 0; i < n; i++)
    {
      const int idx = m_page * ID_MG_ROWS + i;
      if (idx >= m_count) break;
      const EpubListItem &it = epub_list_state.epub_list[idx];
      const int ry = LY + i * rh, cy = ry + rh / 2;
      if (m_sel[idx])
      {
        Kk::fill(r, 52, cy - 14, 28, 28, 8, Kk::G_ACCENT);
        Kk::icon(r, Kk::IC_CHECK, 66, cy, 16, Kk::PAPER);
      }
      else
      {
        Kk::fill(r, 52, cy - 14, 28, 28, 8, Kk::PAPER);
        ui_round_stroke(r, 52, cy - 14, 28, 28, 8, 2, Kk::INK);
      }
      Kk::text_fit(r, 96, cy - 22, 560, it.title, 22, true, Kk::INK);
      char sub[48];
      rt_snprintf(sub, sizeof(sub), "第 %d 章 · 已读 %d%%", it.current_section + 1, book_pct(it));
      Kk::text(r, 96, cy + 6, sub, 20, false, Kk::G_SUB);
      if (i < n - 1) Kk::rule_full(r, 32, ry + rh - 1, 694, Kk::G_RULE);
      g_ui_controls.add(32, ry, 694, rh, ID_MG_ROW_BASE + i, UI_CTL_TAP);
    }
  }
  if (pages > 1) Kk::page_dots(r, 794, pages, m_page, 0);

  /* 底部操作：清理进度 / 删除所选 / 重新扫描 */
  const int BH = 64, BY = 892;
  Kk::button(r, 32, BY, 220, BH, "清理进度", false);
  Kk::button(r, 269, BY, 220, BH, "删除所选", true);
  Kk::button(r, 506, BY, 220, BH, "重新扫描", false);
  g_ui_controls.add(32, BY, 220, BH, ID_MG_CLEAR, UI_CTL_TAP);
  g_ui_controls.add(269, BY, 220, BH, ID_MG_DELETE, UI_CTL_TAP);
  g_ui_controls.add(506, BY, 220, BH, ID_MG_RESCAN, UI_CTL_TAP);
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
  if (id == ID_MG_DELETE)
  {
    bool any = false;
    for (int i = m_count - 1; i >= 0; i--)
    {
      if (!m_sel[i]) continue;
      EpubListItem &it = epub_list_state.epub_list[i];
      if (it.path[0]) unlink(it.path);
      m_sel[i] = false;
      any = true;
    }
    if (any)
    {
      ui_covers_invalidate();
      shelf_scan_start();
      app.requestReinforce();
      app.markDirty();
    }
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
      /* 有 EPUB 元数据缓存时用书内书名覆盖索引里的文件名标题。 */
      {
        const char *ext = strrchr(it.path, '.');
        if (ext && !strcasecmp(ext, ".epub"))
        {
          char meta_title[MAX_TITLE_SIZE] = {0};
          char author[64];
          if (book_epub_metadata_cached(it.path, meta_title, sizeof(meta_title),
                                        author, sizeof(author)) == 0 && meta_title[0])
          {
            strncpy(it.title, meta_title, MAX_TITLE_SIZE - 1);
            it.title[MAX_TITLE_SIZE - 1] = 0;
          }
        }
      }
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

  /* 首页带“继续阅读”卡片：网格放 4×2 = 8 本；后续“全部图书”整页放 4×3 = 12 本。
   * 列表模式每行信息多，仍保持首页 4 行、后续页 8 行。 */
  bool hasLast() const { int last = g_last_read_index; return last >= 0 && last < bookCount(); }
  int firstPer() const
  {
    const bool list_view = ui_settings().shelf_list != 0;
    if (list_view) return 7;
    return hasLast() ? 8 : 12;
  }
  int pageStep() const { return ui_settings().shelf_list != 0 ? 7 : 12; }
  int perOnPage(int p) const { return p <= 0 ? firstPer() : pageStep(); }
  int pageStart(int p) const
  {
    const int first = firstPer(), step = pageStep();
    return p <= 0 ? 0 : first + (p - 1) * step;
  }
  int pageCount() const
  {
    const int count = bookCount();
    const int first = firstPer(), step = pageStep();
    if (count <= first) return 1;
    return 1 + (count - first + step - 1) / step;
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
    Renderer *r = renderer;
    const int W = Kk::W, M = Kk::MARGIN, CW = Kk::CONTENT_W;
    const int count = bookCount();
    const bool list_view = ui_settings().shelf_list != 0;

    if (count == 0)
    {
      root_title(r, "书库");
      root_dots(r);
      if (s_scan_phase == 1)
      {
        Kk::text_c(r, W / 2, 380, "正在扫描书籍", 28, true, Kk::INK);
        Kk::text_c(r, W / 2, 430, "存储卡较慢时需要多等一会儿", 20, false, Kk::G_MUTE);
      }
      else
      {
        Kk::text_c(r, W / 2, 380, "书库是空的", 28, true, Kk::INK);
        Kk::text_c(r, W / 2, 430, "把 EPUB 放到存储卡的书籍目录，然后扫描", 20, false, Kk::G_MUTE);
        Kk::button(r, (W - 320) / 2, 500, 320, 64, "扫描存储卡", true);
        g_ui_controls.add((W - 320) / 2, 500, 320, 64, ID_LIB_RESCAN, UI_CTL_TAP);
      }
      ui_gray_end();
      return;
    }

    int pages = pageCount();
    if (pages < 1) pages = 1;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;
    int last = g_last_read_index;
    const bool has_last = (last >= 0 && last < count);
    const int start = pageStart(m_page);

    if (list_view)
    {
      root_title(r, "书库");
      root_dots(r);
      const int rh = 108;
      Kk::panel(r, M, 144, CW, rh * 7, 8, Kk::G_CARD);
      const int per = perOnPage(m_page);
      for (int i = 0; i < per; i++)
      {
        const int index = start + i;
        if (index >= count) break;
        const int ry = 144 + i * rh;
        const EpubListItem &it = epub_list_state.epub_list[index];
        draw_cover(r, index, it, 56, ry + 15, 56, 78);
        Kk::text_fit(r, 130, ry + 26, 460, book_title(it), 22, true, Kk::INK);
        char sub[64];
        rt_snprintf(sub, sizeof(sub), "第 %d 章 · 已读 %d%%", it.current_section + 1, book_pct(it));
        Kk::text(r, 130, ry + 58, sub, 20, false, Kk::G_MUTE);
        char pb[16];
        rt_snprintf(pb, sizeof(pb), "%d%%", book_pct(it));
        Kk::text_r(r, 702, ry + 42, pb, 24, true, Kk::INK);
        if (i < per - 1 && index + 1 < count)
          Kk::rule_full(r, M, ry + rh - 1, CW, Kk::G_RULE);
        g_ui_controls.add(M, ry, CW, rh, ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
      for (int i = 0; i < count; i++) ui_cover_prefetch(i);
      ui_gray_end();
      return;
    }

    const int COLS = 4;
    const int cw = 125, ch = 175, side = 26;
    const int gap = (CW - 2 * side - 4 * cw) / 3;
    const int centers[4] = {M + side + cw / 2, M + side + cw / 2 + (cw + gap),
                            M + side + cw / 2 + (cw + gap) * 2,
                            M + side + cw / 2 + (cw + gap) * 3};

    if (m_page == 0 && has_last)
    {
      root_title(r, "书库");
      root_dots(r);
      Kk::panel(r, M, 144, CW, 508, 8, Kk::G_CARD);
      const int ys[2] = {170, 416};
      for (int i = 0; i < 8; i++)
      {
        const int index = start + i;
        if (index >= count) break;
        const int row = i / COLS, col = i % COLS;
        const int cx = centers[col], by = ys[row];
        const EpubListItem &it = epub_list_state.epub_list[index];
        draw_cover(r, index, it, cx - cw / 2, by, cw, ch);
        draw_cover_tag(r, cx - cw / 2, by, cw, ch, book_pct(it));
        draw_title_fit_c(r, cx, by + ch + 14, 158, book_title(it), 20, true, Kk::INK);
        g_ui_controls.add(cx - cw / 2 - 4, by, cw + 8, ch + 32,
                          ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
      /* 全部书籍：与书架面板同底色一体化圆角标签（顶部圆角18、左侧内凹R28、右侧大圆弧R160） */
      draw_all_tag_merged(r);
      Kk::text_c(r, 628, 96, "全部书籍", 23, true, Kk::INK);
      g_ui_controls.add(530, 70, 196, 84, ID_ALL_TAG, UI_CTL_TAP);

      /* 继续阅读卡片：参考稿布局，左文右封面，封面左缘自然过渡到浅色底，无点阵 */
      const EpubListItem &it = epub_list_state.epub_list[last];
      const int CY = 689, CH = 210;
      Kk::fill(r, M, CY, CW, CH, 16, Kk::G_CARD);
      const int cov_w = 190, cov_x = M + CW - cov_w;
      ui_cover_prefetch(last);
      if (!ui_cover_blit_cover_cached(r, last, cov_x, CY, cov_w, CH))
        ui_cover_draw_generated(r, cov_x, CY, cov_w, CH, book_title(it), it.path);
      ui_cover_round_corners(r, cov_x, CY, cov_w, CH, 5, Kk::G_CARD);
      /* 去掉封面外扩描边 */
      r->fill_rect(cov_x - 2, CY - 2, cov_w + 4, 2, Kk::G_CARD);
      r->fill_rect(cov_x - 2, CY + CH, cov_w + 4, 2, 255);
      r->fill_rect(cov_x - 2, CY, 2, CH, Kk::G_CARD);
      r->fill_rect(cov_x + cov_w, CY, 2, CH, 255);
      /* 左侧渐隐到卡片底色（棋盘抖动） */
      const int fade_w = 112;
      for (int dy = 0; dy < CH; dy += 2)
      {
        for (int dx = 0; dx < fade_w; dx += 2)
        {
          const float t = (float)dx / (float)fade_w;
          const float dens = (1.0f - t) * (1.0f - t);
          const int pat = ((dx >> 1) + (dy >> 1)) & 3;
          if (pat < (int)(dens * 4.0f))
            r->fill_rect(cov_x + dx, CY + dy, 2, 2, Kk::G_CARD);
        }
      }
      /* 右侧两角按卡片圆角遮白 */
      for (int i = 0; i < 16; i++)
      {
        const int d = 16 - i;
        int ext = (int)sqrtf((float)(256 - d * d));
        int inset = 16 - ext;
        if (inset > 0)
        {
          r->fill_rect(M + CW - inset, CY + i, inset, 1, 255);
          r->fill_rect(M + CW - inset, CY + CH - 1 - i, inset, 1, 255);
        }
      }
      /* 左侧文字：书名 / 章节+进度（上）/ 书摘（下） */
      Kk::text_fit(r, 64, 710, cov_x - 64 - 80, book_title(it), 32, true, Kk::INK);
      char chp[32];
      if (it.pages_in_current_section > 0)
        rt_snprintf(chp, sizeof(chp), "第 %d 章 · 第 %d 页", it.current_section + 1, it.current_page + 1);
      else
        rt_snprintf(chp, sizeof(chp), "第 %d 章", it.current_section + 1);
      char pb[16];
      rt_snprintf(pb, sizeof(pb), "%d%%", book_pct(it));
      Kk::text(r, 64, 752, chp, 22, true, Kk::INK);
      Kk::text(r, 64 + Kk::text_width(r, chp, 22, true) + 16, 752, pb, 22, true, Kk::INK);
      const char *ex = ui_book_excerpt_for(it.path);
      if (!ex || !ex[0]) ex = "继续上次的阅读，回到故事里。";
      int starts[4], lens[4];
      char line[200];
      int nlines = Kk::wrap_lines(r, ex, cov_x - 64 - 96, 22, false, starts, 2, lens);
      for (int q = 0; q < nlines; q++)
      {
        int len = lens[q];
        if (len >= (int)sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, ex + starts[q], len);
        line[len] = 0;
        Kk::text(r, 64, 790 + q * 28, line, 22, false, Kk::G_MUTE);
      }
      g_ui_controls.add(M, CY, CW, CH, ID_HOME_CONTINUE, UI_CTL_TAP);
    }
    else
    {
      /* 全部书籍 / 书架页 */
      root_title(r, "书架");
      char hint[48];
      rt_snprintf(hint, sizeof(hint), "上下滑动翻页 · %d / %d", m_page + 1, pages);
      Kk::text_r(r, W - M, 64, hint, 20, false, Kk::G_SUB);
      Kk::panel(r, M, 144, CW, 762, 8, Kk::G_CARD);
      const int ys[3] = {170, 410, 650};
      const int per = perOnPage(m_page);
      for (int i = 0; i < per; i++)
      {
        const int index = start + i;
        if (index >= count) break;
        const int row = i / COLS, col = i % COLS;
        const int cx = centers[col], by = ys[row];
        const EpubListItem &it = epub_list_state.epub_list[index];
        draw_cover(r, index, it, cx - cw / 2, by, cw, ch);
        draw_cover_tag(r, cx - cw / 2, by, cw, ch, book_pct(it));
        draw_title_fit_c(r, cx, by + ch + 14, 158, book_title(it), 20, true, Kk::INK);
        g_ui_controls.add(cx - cw / 2 - 4, by, cw + 8, ch + 32,
                          ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
      }
    }
    for (int i = 0; i < count; i++) ui_cover_prefetch(i);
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
    if (id == ID_ALL_TAG)
    {
      if (m_page + 1 < pageCount())
      {
        m_page++;
        app.requestReinforce();
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_HOME_CONTINUE)
    {
      int last = g_last_read_index;
      if (last >= 0 && last < count)
      {
        epub_list_state.selected_item = last;
        show_opening_hint(app, book_title(epub_list_state.epub_list[last]));
        app.push(new PageReader(last));
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_LIB_ROW_BASE && id < ID_LIB_ROW_BASE + ID_LIB_ROWS)
    {
      int index = pageStart(m_page) + (id - ID_LIB_ROW_BASE);
      if (index >= 0 && index < count)
      {
        if (gesture == UiGesture::LONG)
        {
          app.push(new ShelfManagePage());
          return UiEventResult::HANDLED;
        }
        epub_list_state.selected_item = index;
        show_opening_hint(app, book_title(epub_list_state.epub_list[index]));
        app.push(new PageReader(index));
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    int pages = pageCount();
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
  static const int FILES_ROWS = 7;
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
    (void)endswith;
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
      if (title_len > 5 && !strcasecmp(base + title_len - 5, ".epub"))
      {
        char meta_title[MAX_TITLE_SIZE] = {0};
        char author[64];
        if (book_epub_metadata_cached(full, meta_title, sizeof(meta_title),
                                      author, sizeof(author)) == 0 && meta_title[0])
        {
          strncpy(it.title, meta_title, MAX_TITLE_SIZE - 1);
          it.title[MAX_TITLE_SIZE - 1] = 0;
        }
      }
      epub_list_state.selected_item = index;
    }
    show_opening_hint(app, epub_list_state.epub_list[index].title);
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
    Renderer *r = renderer;
    root_title(r, "文件");
    root_dots(r);
    Kk::panel(r, 32, 144, 694, 206, 8, Kk::G_CARD);
    Kk::text(r, 72, 164, "存储卡", 20, false, Kk::G_SUB);
    if (m_total_kb)
    {
      const uint32_t used_kb = m_free_kb < m_total_kb ? m_total_kb - m_free_kb : 0;
      char used[32], total[32], detail[64];
      fmt_size(used_kb, used, sizeof(used));
      fmt_size(m_total_kb, total, sizeof(total));
      Kk::text(r, 72, 190, used, 46, true, Kk::INK);
      rt_snprintf(detail, sizeof(detail), "已用 / 共 %s", total);
      Kk::text(r, 72, 248, detail, 20, false, Kk::G_MUTE);
      root_progress(r, 72, 296, 614, (int)((uint64_t)used_kb * 100 / m_total_kb));
    }
    else
    {
      Kk::text(r, 72, 200, "存储卡不可用", 28, true, Kk::INK);
    }
    g_ui_controls.add(32, 144, 694, 206, ID_FILES_BROWSE, UI_CTL_TAP);

    Kk::panel(r, 32, 376, 694, 432, 8, Kk::G_CARD);
    const char *pan = !bluetooth_ui_enabled ? "已关闭" :
                      (g_bluetooth_connected ? "已连接" : "未连接");
    struct ToolRow { const char *title; const char *hint; const char *value; int id; };
    const ToolRow rows[] = {
        {"存储空间", "浏览文件与目录", "", ID_FILES_BROWSE},
        {"相册", "查看存储卡里的图片", "", ID_FILES_ALBUM},
        {"U 盘模式", "连接电脑，传输文件", "", ID_FILES_USB},
        {"蓝牙联网", "通过手机代理联网", pan, ID_FILES_PAN}};
    for (int i = 0; i < 4; i++)
    {
      const int ry = 376 + i * 108;
      Kk::text(r, 72, ry + 28, rows[i].title, 24, true, Kk::INK);
      Kk::text(r, 72, ry + 62, rows[i].hint, 20, false, Kk::G_MUTE);
      if (rows[i].value[0])
        Kk::text_r(r, 658, ry + 36, rows[i].value, 22, false, Kk::G_MUTE);
      Kk::icon(r, Kk::IC_CHEVRON_R, 688, ry + 54, 22, Kk::INK);
      if (i < 3) Kk::rule_full(r, 32, ry + 107, 694, Kk::G_RULE);
      g_ui_controls.add(32, ry, 694, 108, rows[i].id, UI_CTL_TAP);
    }
  }

  void draw_browser(Renderer *renderer)
  {
    Renderer *r = renderer;
    Kk::nav_bar(r, "存储卡", ID_FILES_BACK);
    int pages = (m_count + FILES_ROWS - 1) / FILES_ROWS;
    if (pages < 1) pages = 1;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;
    if (m_count == 0)
    {
      Kk::text_c(r, Kk::W / 2, 360, m_no_card ? "存储卡不可用" : "这里还没有文件",
                 28, true, Kk::INK);
      return;
    }
    const int rh = 104;
    const int LY = 128;
    const int rows = m_count - m_page * FILES_ROWS > FILES_ROWS ? FILES_ROWS : m_count - m_page * FILES_ROWS;
    Kk::panel(r, 32, LY, 694, rh * rows, 8, Kk::G_CARD);
    for (int i = 0; i < rows; i++)
    {
      Entry &e = m_entries[m_page * FILES_ROWS + i];
      const int ry = LY + i * rh;
      const int cy = ry + rh / 2;
      Kk::icon(r, e.dir ? Kk::IC_FILES : Kk::IC_BOOK, 80, cy, 28, Kk::INK);
      char sub[32];
      if (e.dir) rt_snprintf(sub, sizeof(sub), "文件夹");
      else fmt_size((e.size + 1023) / 1024, sub, sizeof(sub));
      Kk::text_fit(r, 118, cy - 26, 520, e.name, 22, true, Kk::INK);
      Kk::text(r, 118, cy + 2, sub, 20, false, Kk::G_MUTE);
      Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 22, Kk::INK);
      if (i < rows - 1) Kk::rule_full(r, 32, ry + rh - 1, 694, Kk::G_RULE);
      g_ui_controls.add(32, ry, 694, rh, ID_FILES_ROW_BASE + i, UI_CTL_TAP);
    }
    if (pages > 1)
    {
      char pg[24];
      rt_snprintf(pg, sizeof(pg), "第 %d / %d 页", m_page + 1, pages);
      Kk::text_c(r, Kk::W / 2, 888, pg, 20, false, Kk::G_MUTE);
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
    Renderer *r = renderer;
    ui_gray_begin();
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    root_title(r, "设置");
    root_dots(r);
    Kk::text(r, 64, 118, "阅读", 20, true, Kk::G_SUB);
    Kk::text(r, 64, 344, "设备", 20, true, Kk::G_SUB);
    Kk::text(r, 64, 664, "信息", 20, true, Kk::G_SUB);
    struct SettingRow { int y; int h; const char *label; const char *value; int id; };
    const SettingRow rows[] = {
        {144, 184, "阅读设置", "字体 · 字号 · 排版", ID_SET_ROW_BASE, },
        {378, 276, "显示与亮度", "前光 · 刷新", ID_SET_ROW_BASE + 2},
        {698, 92, "关于本机", "", ID_SET_ROW_BASE + 5}};
    (void)rows;
    /* 阅读 */
    Kk::panel(r, 32, 144, 694, 184, 8, Kk::G_CARD);
    {
      const char *labels[2] = {"阅读设置", "书库显示"};
      const char *vals[2] = {"字体 · 字号 · 排版", ui_settings().shelf_list ? "列表" : "封面网格"};
      const int ids[2] = {ID_SET_ROW_BASE, ID_SET_ROW_BASE + 1};
      for (int i = 0; i < 2; i++)
      {
        const int ry = 144 + i * 92, cy = ry + 46;
        Kk::text(r, 72, cy - 13, labels[i], 24, true, Kk::INK);
        Kk::text_r(r, 658, cy - 9, vals[i], 22, false, Kk::G_MUTE);
        Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 22, Kk::INK);
        if (i == 0) Kk::rule_full(r, 32, ry + 91, 694, Kk::G_RULE);
        g_ui_controls.add(32, ry, 694, 92, ids[i], UI_CTL_TAP);
      }
    }
    /* 设备 */
    Kk::panel(r, 32, 378, 694, 276, 8, Kk::G_CARD);
    {
      const char *labels[3] = {"显示与亮度", "蓝牙与联网", "锁屏与电源"};
      char pan[32];
      rt_snprintf(pan, sizeof(pan), "%s",
                  !bluetooth_ui_enabled ? "已关闭" : (g_bluetooth_connected ? "已连接" : "未连接"));
      const char *vals[3] = {"前光 · 刷新", pan, sleep_text(screen_get_timeout_shutdown_minutes())};
      const int ids[3] = {ID_SET_ROW_BASE + 2, ID_SET_ROW_BASE + 3, ID_SET_ROW_BASE + 4};
      for (int i = 0; i < 3; i++)
      {
        const int ry = 378 + i * 92, cy = ry + 46;
        Kk::text(r, 72, cy - 13, labels[i], 24, true, Kk::INK);
        Kk::text_r(r, 658, cy - 9, vals[i], 22, false, Kk::G_MUTE);
        Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 22, Kk::INK);
        if (i < 2) Kk::rule_full(r, 32, ry + 91, 694, Kk::G_RULE);
        g_ui_controls.add(32, ry, 694, 92, ids[i], UI_CTL_TAP);
      }
    }
    /* 信息 */
    Kk::panel(r, 32, 698, 694, 92, 8, Kk::G_CARD);
    {
      const int ry = 698, cy = ry + 46;
      Kk::text(r, 72, cy - 13, "关于本机", 24, true, Kk::INK);
      Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 22, Kk::INK);
      g_ui_controls.add(32, ry, 694, 92, ID_SET_ROW_BASE + 5, UI_CTL_TAP);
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
    const int pct = Kk::level_bar_value_at(180, 506, x);
    if (pct < 0) return;
    *value = pct;
  }
  if (ui_settings().light_on)
    ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
  else
    ui_board_frontlight_apply(0, 0);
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

  auto row = [&](int y, int h, const char *label, const char *value, const char *sub,
                 bool chevron, int id, int toggle_state, bool rule) {
    const int cy = y + h / 2;
    if (sub && sub[0])
    {
      Kk::text(r, 72, cy - 27, label, 22, true, Kk::INK);
      Kk::text(r, 72, cy + 6, sub, 20, false, Kk::G_SUB);
    }
    else Kk::text(r, 72, cy - 12, label, 22, true, Kk::INK);
    if (toggle_state >= 0)
    {
      Kk::toggle(r, 686, cy, toggle_state != 0);
    }
    else
    {
      if (value && value[0]) Kk::text_r(r, chevron ? 658 : 686, cy - 9, value, 22, false, Kk::G_MUTE);
      if (chevron) Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, 22, Kk::INK);
    }
    if (rule) Kk::rule_full(r, 32, y + h - 1, 694, Kk::G_RULE);
    if (id) g_ui_controls.add(32, y, 694, h, id, UI_CTL_TAP);
  };

  if (m_kind == 0)
  {
    UiSettingsData &s = ui_settings();
    Kk::text(r, 64, 136, "前光", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 168, 694, 340, 8, Kk::G_CARD);
    row(168, 96, "灯光开关", nullptr, "关闭后背光与暖色同时熄灭", false, ID_SET_LIGHT,
        s.light_on ? 1 : 0, true);
    if (!s.light_on) Kk::text_r(r, 600, 206, "已关闭", 20, false, Kk::G_SUB);
    else Kk::text_r(r, 600, 206, "已开启", 20, false, Kk::G_SUB);
    struct { const char *label; int value; int minus; int plus; int bar; } sl[2] = {
        {"背光", s.cold, ID_SET_COLD_MINUS, ID_SET_COLD_PLUS, ID_SET_COLD_BAR},
        {"暖色", s.warm, ID_SET_WARM_MINUS, ID_SET_WARM_PLUS, ID_SET_WARM_BAR}};
    for (int i = 0; i < 2; i++)
    {
      const int y = 264 + i * 122, cy = y + 61;
      Kk::text(r, 72, cy - 24, sl[i].label, 24, true, Kk::INK);
      char vb[16];
      rt_snprintf(vb, sizeof(vb), "%d%%", sl[i].value);
      Kk::text(r, 72, cy + 6, vb, 22, true, Kk::G_MUTE);
      Kk::level_bar(r, 180, cy, 506, sl[i].value, sl[i].minus, sl[i].plus, sl[i].bar);
      if (i == 1)
      {
        Kk::text(r, 232, cy + 30, "冷", 20, false, Kk::G_SUB);
        Kk::text_r(r, 634, cy + 30, "暖", 20, false, Kk::G_SUB);
      }
      else Kk::rule_full(r, 32, y + 122 - 1, 694, Kk::G_RULE);
    }
    Kk::text(r, 64, 528, "屏幕", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 562, 694, 252, 8, Kk::G_CARD);
    row(562, 84, "刷新模式", "官方波形（默认）", nullptr, false, 0, -1, true);
    row(646, 84, "界面灰阶抗锯齿", nullptr, nullptr, false, ID_SET_AA,
        s.ui_gray_aa ? 1 : 0, true);
    row(730, 84, "清除残影", "立即全刷", nullptr, true, ID_SET_FULL, -1, false);
    Kk::text(r, 64, 860, "全局使用官方刷新模式；水波纹间隔在快捷面板调整。", 20, false, Kk::G_SUB);
  }
  else if (m_kind == 1)
  {
    char pan[32];
    rt_snprintf(pan, sizeof(pan), "%s", !bluetooth_ui_enabled ? "未开启" :
                (g_bluetooth_connected ? "已联网" : "已开启"));
    Kk::text(r, 64, 136, "蓝牙", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 168, 694, 168, 8, Kk::G_CARD);
    row(168, 84, "蓝牙", nullptr, nullptr, false, ID_SET_BT,
        bluetooth_ui_enabled ? 1 : 0, true);
    row(252, 84, "蓝牙联网", pan, nullptr, true, ID_SET_PAN, -1, false);
    Kk::text(r, 72, 376, "通过蓝牙连接手机热点上网。", 20, false, Kk::G_SUB);
    Kk::text(r, 64, 430, "通用", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 462, 694, 168, 8, Kk::G_CARD);
    row(462, 84, "日期与时间", "自动", nullptr, true, 0, -1, true);
    row(546, 84, "语言", "简体中文", nullptr, true, 0, -1, false);
  }
  else if (m_kind == 2)
  {
    static const char *kLockStyles[4] = {"阅读票根", "书封", "书架拼贴", "纯色"};
    int ls = ui_settings().lock_style;
    if (ls < 0 || ls > 3) ls = 0;
    Kk::text(r, 64, 136, "锁屏", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 168, 694, 84, 8, Kk::G_CARD);
    row(168, 84, "锁屏样式", kLockStyles[ls], nullptr, true, ID_SET_LOCK_STYLE, -1, false);
    Kk::text(r, 64, 282, "电源", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 314, 694, 168, 8, Kk::G_CARD);
    row(314, 84, "自动休眠", sleep_text(screen_get_timeout_shutdown_minutes()), nullptr, true,
        ID_SET_SLEEP, -1, true);
    row(398, 84, "清除残影", "立即全刷", nullptr, true, ID_SET_FULL, -1, false);
    Kk::text(r, 72, 532, "无操作达到设定时间后自动锁屏休眠。", 20, false, Kk::G_SUB);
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
    Kk::text(r, 64, 136, "设备", 20, true, Kk::G_SUB);
    Kk::panel(r, 32, 168, 694, 336, 8, Kk::G_CARD);
    row(168, 84, "型号", "ink601", nullptr, false, 0, -1, true);
    row(252, 84, "屏幕", "6 寸 · 16 灰阶", nullptr, false, 0, -1, true);
    row(336, 84, "电池", batt, nullptr, false, 0, -1, true);
    row(420, 84, "存储卡", stor, nullptr, false, 0, -1, false);
    Kk::text(r, 72, 568, "自研固件 · RT-Thread · SiFli SF32LB52X", 20, false, Kk::G_SUB);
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
  case ID_SET_LIGHT:
    s.light_on = s.light_on ? 0 : 1;
    if (s.light_on) ui_board_frontlight_apply(s.cold, s.warm);
    else ui_board_frontlight_apply(0, 0);
    ui_settings_save_deferred();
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
