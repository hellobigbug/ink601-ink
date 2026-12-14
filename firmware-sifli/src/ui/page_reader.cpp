#include "page_reader.h"

#include <rtthread.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "EpubList/EpubReader.h"
#include "Renderer/Renderer.h"
#include "epub_screen.h"
#include "reading_settings.h"
#include "page_reading_settings.h"
#include "overlay_quick.h"
#include "overlay_reader_toolbar.h"
#include "ui_board.h"
#include "ui_settings.h"

extern EpubListState epub_list_state;
extern int g_last_read_index;
extern void save_reading_progress(void);

namespace
{
  EpubReader *s_active_reader = nullptr;
  bool s_settings_changed = false;

  const int ID_BG = 299;
  const int ID_PREV = 301;
  const int ID_NEXT = 302;
  const int ID_MENU = 303;
  const int ID_BACK = 304;
  const int ID_OVERLAY_BASE = 310;

  /* 阅读页顶部留白。renderer 的 draw_rect/fill_rect 会把 margin_top 叠加到绘制坐标，
   * 而 overlay_get_rect 返回的是内容坐标；控件表需屏幕坐标，故注册时补同一常量，
   * 保证绘制与命中基于同一基准（避免魔法数字 +24 漂移）。 */
  const int kReaderTopInset = 24;
}

EpubReader *ui_reader_active(void)
{
  return s_active_reader;
}

int PageReader::fontBold() const
{
  return reading_settings_get_bold();
}

int PageReader::uiFontSize() const
{
  return reading_settings_get_size();
}

float PageReader::uiLineSpacing() const
{
  return reading_settings_get_spacing() / 10.0f;
}

bool ui_reader_pending_layout(void)
{
  return s_active_reader && s_active_reader->has_pending_layout();
}

void ui_reader_persist(void)
{
  if (s_active_reader)
  {
    save_reading_progress();
  }
}

void ui_reader_quiesce(void)
{
  /* P0-4：可靠停排版线程（阻塞到退出信号）+ 停字体预热，
   * 返回后后台线程不再访问文件系统，dfs_unmount 才安全。 */
  if (s_active_reader)
  {
    s_active_reader->quiesce_layout();
  }
}

static int uzones(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  EpubReader *r = ui_reader_active();
  if (!r)
  {
    rt_kprintf("uzones: no active reader\n");
    return 0;
  }
  for (int i = 0; i < 12; i++)
  {
    int x, y, w, h;
    if (!r->overlay_get_rect(i, x, y, w, h)) break;
    rt_kprintf("zone %d: x %d..%d y %d..%d (screen +%d)\n",
               i, x, x + w, y, y + h, kReaderTopInset);
  }
  return 0;
}
MSH_CMD_EXPORT(uzones, print overlay control zones);

PageReader::PageReader(int index)
    : m_index(index), m_reader(nullptr), m_need_clear(true),
      m_restore_anchor(false), m_anchor_block(0), m_anchor_line(0),
      m_sv_valid(false), m_sv_idx(-1), m_sv_sec(0), m_sv_page(0)
{
  m_session_start = rt_tick_get_millisecond();
}

PageReader::~PageReader()
{
  if (m_reader)
  {
    if (s_active_reader == m_reader)
    {
      s_active_reader = nullptr;
    }
    delete m_reader;
    m_reader = nullptr;
  }
}

void PageReader::enter(UiApp &app)
{
  app.resetMargins();
  /* 进入阅读：先切到用户字体（否则排版用内置字体度量、绘制用用户字体，行高会错）。 */
  reading_settings_use_reader_face(1);
  if (m_index < 0 || m_index >= epub_list_state.num_epubs)
  {
    rt_kprintf("[ui] reader: invalid book index %d\n", m_index);
    return;
  }
  epub_list_state.selected_item = m_index;
  g_last_read_index = m_index;
  m_session_start = rt_tick_get_millisecond();
  m_turns = 0;
  applyReaderMargins();
  openReader(epub_list_state.epub_list[m_index].current_section);
  /* 记住打开时的位置：否则开书后第一次翻页会被误判成“换了章节”而做 GC16 全刷 */
  {
    const EpubListItem &it0 = epub_list_state.epub_list[m_index];
    m_turn_sec = it0.current_section;
    m_turn_page = it0.current_page;
  }
  /* 进入书籍直接全刷：把书架/设置留下的残影彻底清掉再显示正文 */
  app.requestFullRefresh();
}

void PageReader::leave(UiApp &app)
{
  (void)app;
  /* 回到 UI：立刻切回内置字体，避免书架/设置用 30MB 字体重绘（单次可达数秒）。 */
  reading_settings_use_reader_face(0);
  if (m_reader)
  {
    save_reading_progress();
    if (s_active_reader == m_reader)
    {
      s_active_reader = nullptr;
    }
    delete m_reader;
    m_reader = nullptr;
  }
}

void PageReader::openReader(uint16_t section)
{
  Renderer *r = UiServices::renderer();
  if (!r || m_index < 0 || m_index >= epub_list_state.num_epubs)
  {
    return;
  }
  if (m_reader)
  {
    delete m_reader;
    m_reader = nullptr;
  }
  EpubListItem &item = epub_list_state.epub_list[m_index];
  m_chapter_clean_pending = false;
  m_reader = new EpubReader(item, r);
  m_reader->set_state_section(section);
  if (!m_reader->load())
  {
    rt_kprintf("[reader] load failed: %s\n", item.path);
    delete m_reader;
    m_reader = nullptr;
    s_active_reader = nullptr;
    return;
  }
  s_active_reader = m_reader;
}

int PageReader::tocCount()
{
  return m_reader ? m_reader->toc_count() : 0;
}

const char *PageReader::tocTitle(int index)
{
  return m_reader ? m_reader->toc_title(index) : "";
}

int PageReader::tocSpine(int index)
{
  return m_reader ? m_reader->toc_spine(index) : -1;
}

int PageReader::currentSection() const
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].current_section;
}

int PageReader::currentPage() const
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].current_page;
}

int PageReader::bookProgressPct() const
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  const EpubListItem &it = epub_list_state.epub_list[m_index];
  if (!it.pages_in_current_section) return 0;
  int p = (int)it.current_page * 100 / (int)it.pages_in_current_section;
  return p < 0 ? 0 : p > 100 ? 100 : p;
}

const char *PageReader::bookTitle() const
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return "";
  return epub_list_state.epub_list[m_index].title;
}

void PageReader::jumpToSection(int section)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs || section < 0) return;
  EpubListItem &it = epub_list_state.epub_list[m_index];
  it.current_section = (uint16_t)section;
  it.current_page = 0;
  it.pages_in_current_section = 0;
  openReader((uint16_t)section);
  m_need_clear = true;
  save_reading_progress();
}

void PageReader::jumpToBookmark(int section, int page)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  EpubListItem &it = epub_list_state.epub_list[m_index];
  it.current_section = (uint16_t)(section < 0 ? 0 : section);
  it.current_page = (uint16_t)(page < 0 ? 0 : page);
  openReader(it.current_section);
  if (m_reader && page > 0) m_reader->jump_to_page(page);
  m_need_clear = true;
  save_reading_progress();
}

int PageReader::sessionMinutes() const
{
  rt_tick_t now = rt_tick_get_millisecond();
  if (!m_session_start || now < m_session_start) return 0;
  return (int)((now - m_session_start) / 60000);
}

int PageReader::pagesTurned() const
{
  return m_turns;
}

void ui_reader_mark_settings_changed(void)
{
  s_settings_changed = true;
}

/* 排版和显示必须用同一套边距。从设置页返回时会在绘制之前重新排版整章，
 * 而那时渲染器的边距还是设置页留下的 0，不先设好就会按“无边距”排版，
 * 回到阅读页后文字冲出右边界。 */
void PageReader::applyReaderMargins()
{
  Renderer *r = UiServices::renderer();
  if (!r) return;
  r->set_margin_top(kReaderTopInset);
  /* 左右边距由 reading_settings 统一管理（get_page_width 依赖它排版/页码居中） */
  const int reader_margin = reading_settings_get_margin();
  r->set_margin_left(reader_margin);
  r->set_margin_right(reader_margin);
  r->set_margin_bottom(40);
}

void PageReader::resume(UiApp &app)
{
  applyReaderMargins();
  const bool s_settings_changed_relayout = s_settings_changed;
  if (s_settings_changed)
  {
    s_settings_changed = false;
    rebuildWithAnchor();
  }
  else if (m_restore_anchor && m_reader)
  {
    m_restore_anchor = false;
    EpubListItem &item = epub_list_state.epub_list[m_index];
    delete m_reader;
    m_reader = new EpubReader(item, UiServices::renderer());
    m_reader->set_state_section(item.current_section);
    m_reader->load();
    m_reader->restore_by_anchor(m_anchor_block, m_anchor_line);
    s_active_reader = m_reader;
    m_need_clear = true;
  }
  /* 只有排版真的变了（改字号/边距/字体）才做 GC16 全刷清屏；
   * 单纯从工具栏/快捷面板返回只需 GL16 把被遮住的正文补回来，快约一倍且不闪。 */
  /* 从阅读设置回到阅读页：一律全刷，把设置页留下的残影清干净 */
  app.requestFullRefresh();
  app.markDirty();
}

void PageReader::afterTurn()
{
  /* P2-2：仅书号/章节/页号实际变化才全量重写 progress.cfg，
   * 移植 legacy sv_idx/sv_sec/sv_page 变化检测，降低 FAT 磨损与翻页延迟。
   * 强制落盘路径（leave/USB/休眠 ui_reader_persist）不受此限制。 */
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  const EpubListItem &it = epub_list_state.epub_list[m_index];
  bool sec_changed = (it.current_section != m_turn_sec);
  if (it.current_section != m_turn_sec || it.current_page != m_turn_page)
  {
    m_turn_sec = it.current_section;
    m_turn_page = it.current_page;
    m_turns++;
    /* 翻页波形：默认走官方 GL16 灰阶差分（不闪、无残影），
     * 每 N 页插一次 GC16 清屏；换章时不再 GC16 全刷（会整屏黑闪），
     * 先按普通 GL16 显示，排版完成知道本章总页数后：
     *   >15 页 → 做一次隐形全刷（reinforce，清残影但不黑屏）
     *   ≤15 页 → 不做强制全刷。 */
    int period = screen_get_full_refresh_period();
    bool need_full = sec_changed || period == 0 ||
                     (period > 0 ? (m_turns % period == 0) : (m_turns % 10 == 0));
    bool handled = false;
    if (!sec_changed && m_chapter_clean_pending && m_reader && m_reader->pages_known())
    {
      int total = m_reader->total_pages();
      m_chapter_clean_pending = false;
      if (total > 15)
        ui_board_epd_request_reinforce();   /* 长章节：隐形全刷一次清残影，不黑屏 */
      else
        ui_board_epd_request_gl16();        /* 短章节（≤15 页）：不强行全刷 */
      handled = true;
    }
    if (sec_changed)
    {
      ui_board_epd_request_gl16();          /* 换章：普通灰阶局刷，不闪 */
      m_chapter_clean_pending = true;       /* 等排版知道总页数后再决定是否清 */
      handled = true;
    }
    if (!handled)
    {
      if (need_full)
        ui_board_epd_request_reinforce();   /* 周期清屏：隐形全刷，不黑屏 */
      else if (ui_settings().official_refresh)
        ui_board_epd_request_gl16();        /* 全局官方刷新：翻页一律用官方局刷波形 */
      else if (period < 0 && !m_reader->current_page_has_image())
        ui_board_epd_request_partial();     /* “极速黑白”：12 帧局刷翻页，最快 */
      else if (period < 0)
        ui_board_epd_request_gl16();        /* 极速模式下遇插图页：黑白波形不刷新灰色像素，改用 GL16 */
      else
        ui_board_epd_request_gl16();
    }
  }
  if (m_sv_valid && m_sv_idx == m_index &&
      m_sv_sec == it.current_section && m_sv_page == it.current_page)
  {
    return;
  }
  save_reading_progress();
  m_sv_valid = true;
  m_sv_idx = m_index;
  m_sv_sec = it.current_section;
  m_sv_page = it.current_page;
}

void PageReader::quiesceLayout()
{
  if (m_reader)
  {
    m_reader->quiesce_layout();
  }
}

void PageReader::rebuildWithAnchor()
{
  if (!m_reader || m_index < 0 || m_index >= epub_list_state.num_epubs)
  {
    return;
  }
  int blk = 0, line = 0;
  m_reader->save_anchor(blk, line);
  EpubListItem &item = epub_list_state.epub_list[m_index];
  delete m_reader;
  m_reader = new EpubReader(item, UiServices::renderer());
  m_reader->set_state_section(item.current_section);
  m_reader->load();
  m_reader->restore_by_anchor(blk, line);
  s_active_reader = m_reader;
  m_need_clear = true;
}

void PageReader::onStorageExit()
{
  /* New-4：USB 期间 PC 可能删除正在读的书；文件不在则失效阅读器，
   * 主循环退出守卫检测到 ui_reader_active()==null 会 popToRoot。 */
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  struct stat st;
  if (stat(epub_list_state.epub_list[m_index].path, &st) != 0)
  {
    if (m_reader)
    {
      if (s_active_reader == m_reader) s_active_reader = nullptr;
      delete m_reader;
      m_reader = nullptr;
    }
  }
}

void PageReader::startJumpOverlay()
{
  if (m_reader)
  {
    m_reader->start_overlay();
  }
}

int PageReader::tocLevel(int index)
{
  EpubReader *r = ui_reader_active();
  return r ? r->toc_level(index) : 0;
}

int PageReader::pagesInSection() const
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].pages_in_current_section;
}

void PageReader::toolbarTurn(int delta)
{
  if (!m_reader) return;
  for (int i = 0; i < (delta < 0 ? -delta : delta); i++)
  {
    if (delta > 0) m_reader->next();
    else m_reader->prev();
  }
  afterTurn();
}

void PageReader::toolbarJump(int page)
{
  if (!m_reader || page < 0) return;
  m_reader->jump_to_page(page);
  afterTurn();
}

UiEventResult PageReader::onKey(UiApp &app, UIAction key)
{
  if (!m_reader)
  {
    /* 加载失败的阅读页：任意实体键都返回书架，避免用户被困在白屏。 */
    (void)key;
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (m_reader->is_overlay_active())
  {
    return UiEventResult::IGNORED;
  }
  if (key == DOWN)   /* PA30 下翻页键 */
  {
    m_reader->next();
    afterTurn();
    return UiEventResult::HANDLED;
  }
  if (key == UP)     /* PA38 上翻页键 */
  {
    m_reader->prev();
    afterTurn();
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

void PageReader::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  /* 沉浸全屏：无状态栏/返回栏。顶部小留白，底部留页码区。
   * 返回与设置只在呼出工具栏时出现。 */
  applyReaderMargins();

  if (!m_reader)
  {
    /* 不再只清屏留白：那会变成“白屏且退不出”。给出原因 + 全屏点击返回。 */
    renderer->clear_screen();
    const int W = UiTheme::SCREEN_W, H = UiTheme::SCREEN_H;
    const char *msg = "无法打开本书";
    const char *hint = "文件可能损坏或读取失败，轻触返回书架";
    renderer->set_text_fg(0);
    int tw = renderer->get_text_width(msg);
    renderer->draw_text((W - tw) / 2, H / 2 - 60, msg, false, false);
    tw = renderer->get_text_width(hint);
    renderer->draw_text((W - tw) / 2, H / 2, hint, false, false);
    g_ui_controls.add(0, 0, W, H, ID_BACK, UI_CTL_TAP);
    return;
  }

  if (m_need_clear)
  {
    renderer->clear_screen();
    m_need_clear = false;
  }

  m_reader->render();

  /* 显示时自动跳过了空白章节（没有经过翻页流程）：这里补上换章的刷新处理 */
  if (currentSection() != m_turn_sec) afterTurn();

  if (m_reader->is_overlay_active())
  {
    // 跳页覆盖层：点击浮层外区域关闭
    g_ui_controls.add(0, 0, UiTheme::SCREEN_W, UiTheme::SCREEN_H, ID_BG, UI_CTL_TAP);
    for (int i = 0; i < 12; i++)
    {
      int x, y, w, h;
      if (!m_reader->overlay_get_rect(i, x, y, w, h)) break;
      if (w > 0 && h > 0)
      {
        g_ui_controls.add(x, y + kReaderTopInset, w, h,
                          ID_OVERLAY_BASE + i, UI_CTL_TAP);
      }
    }
    return;
  }

  // 页码由 EpubReader 统一绘制（"x页/y页"，位于版心内）。
  // 此处不再重复画页码：旧实现画在 SCREEN_H-34 叠加 margin_top 后被底部裁切。

  /* 点击分区：
   *   上面 2/3 —— 左 / 中 / 右三栏：左=上一页，中=阅读设置，右=下一页；
   *   下面 1/3 —— 整条只按左右两半划分：左半=上一页，右半=下一页（没有中间区）。 */
  const int w = UiTheme::SCREEN_W;
  const int h = UiTheme::SCREEN_H;
  const int split = h * 2 / 3;
  g_ui_controls.add(0, 0, w / 3, split, ID_PREV, UI_CTL_TAP);
  g_ui_controls.add(w / 3, 0, w / 3, split, ID_MENU, UI_CTL_TAP);
  g_ui_controls.add(w * 2 / 3, 0, w - w * 2 / 3, split, ID_NEXT, UI_CTL_TAP);
  g_ui_controls.add(0, split, w / 2, h - split, ID_PREV, UI_CTL_TAP);
  g_ui_controls.add(w / 2, split, w - w / 2, h - split, ID_NEXT, UI_CTL_TAP);
}

void PageReader::handleOverlay(UiApp &app, int button)
{
  if (!m_reader)
  {
    return;
  }

  switch (button)
  {
  case 0:
    screen_cycle_full_refresh_period(false);
    ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
    screen_save_full_refresh_period();
    break;
  case 1:
  case 2:
    screen_cycle_full_refresh_period(true);
    ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
    screen_save_full_refresh_period();
    break;
  case 3:
    m_reader->overlay_adjust_target_page(-5);
    break;
  case 4:
    m_reader->overlay_adjust_target_page(-1);
    break;
  case 6:
    m_reader->overlay_adjust_target_page(1);
    break;
  case 7:
    m_reader->overlay_adjust_target_page(5);
    break;
  case 8:
  {
    int target = m_reader->overlay_get_target_page();
    if (target < 1)
    {
      target = 1;
    }
    epub_list_state.epub_list[m_index].current_page = (uint16_t)(target - 1);
    m_reader->jump_to_page(target - 1);
    m_reader->overlay_reset_jump();
    m_reader->stop_overlay();
    afterTurn();
    break;
  }
  case 9:
    // 目录：Phase 3 接入
    m_reader->stop_overlay();
    break;
  case 10:
    m_reader->stop_overlay();
    app.requestPop(1);
    break;
  case 11:
    m_reader->save_anchor(m_anchor_block, m_anchor_line);
    m_restore_anchor = true;
    m_reader->stop_overlay();
    app.push(new ReadingSettingsPage(reading_settings_get_size()));
    break;
  default:
    break;
  }
}

UiEventResult PageReader::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture;
  (void)x;
  (void)y;

  if (!m_reader)
  {
    if (id == ID_BACK)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  if (id == ID_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_PREV)
  {
    m_reader->prev();
    afterTurn();
    return UiEventResult::HANDLED;
  }
  if (id == ID_NEXT)
  {
    m_reader->next();
    afterTurn();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MENU)
  {
    if (m_reader->is_overlay_active())
    {
      m_reader->stop_overlay();
    }
    else
    {
      /* 上半部分中间：直接进入阅读设置（工具栏仍可用“上滑”呼出） */
      app.push(new ReadingSettingsPage(reading_settings_get_size()));
    }
    return UiEventResult::HANDLED;
  }
  if (id == ID_BG)
  {
    if (m_reader->is_overlay_active())
    {
      m_reader->stop_overlay();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }
  if (id >= ID_OVERLAY_BASE && id < ID_OVERLAY_BASE + 12)
  {
    handleOverlay(app, id - ID_OVERLAY_BASE);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult PageReader::onInput(UiApp &app, const UiInput &input)
{
  (void)input;
  if (!m_reader)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }

  if (m_reader->is_overlay_active())
  {
    if (input.gesture == UiGesture::SWIPE_DOWN)
    {
      m_reader->stop_overlay();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  if (input.gesture == UiGesture::SWIPE_DOWN && input.start_y < 60)
  {
    app.push(new QuickPanelPage(reading_settings_get_size()));
    return UiEventResult::HANDLED;
  }

  switch (input.gesture)
  {
  case UiGesture::SWIPE_LEFT:
    m_reader->next();
    afterTurn();
    return UiEventResult::HANDLED;
  case UiGesture::SWIPE_RIGHT:
    m_reader->prev();
    afterTurn();
    return UiEventResult::HANDLED;
  case UiGesture::SWIPE_UP:
  case UiGesture::LONG:
    app.push(new ReaderToolbarPage(this));
    return UiEventResult::HANDLED;
  default:
    return UiEventResult::IGNORED;
  }
}
