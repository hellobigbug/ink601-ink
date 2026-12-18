#include "page_reader.h"

#include <rtthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "Renderer/Renderer.h"
#include "EpubList/EpubList.h"
#include "reader_session.h"
#include "epub_screen.h"
#include "reading_settings.h"
#include "page_reading_settings.h"
#include "overlay_quick.h"
#include "overlay_reader_toolbar.h"
#include "ui_board.h"
#include "ui_settings.h"

extern "C" void ttf_font_unload(void);

extern EpubListState epub_list_state;
extern int g_last_read_index;
extern void save_reading_progress(void);
extern volatile int g_progress_save_pending;

namespace
{
ReaderSession *s_active_reader = nullptr;
bool s_settings_changed = false;

inline void defer_progress_save()
{
  g_progress_save_pending = 1;
}

const int ID_PREV = 301;
const int ID_NEXT = 302;
const int ID_MENU = 303;
const int ID_BACK = 304;
}

bool ui_reader_active(void)
{
  return s_active_reader != nullptr;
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

/* msh: dumptext [all|字节数] 或 dumptext <offset> <字节数>
 * 打印正文 UTF-8 十六进制，用于核对“拆字”和排版取字。 */
static int dumptext(int argc, char **argv)
{
  if (!s_active_reader)
  {
    rt_kprintf("dumptext: no active reader\n");
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "all"))
  {
    int n = argc > 2 ? atoi(argv[2]) : 0x7fffffff;
    s_active_reader->debugDumpAll(0, n > 0 ? (size_t)n : (size_t)0x7fffffff);
  }
  else if (argc > 2)
  {
    int off = atoi(argv[1]);
    int n = atoi(argv[2]);
    if (off < 0) off = 0;
    s_active_reader->debugDumpAll((size_t)off, n > 0 ? (size_t)n : 480);
  }
  else
  {
    int n = argc > 1 ? atoi(argv[1]) : 480;
    s_active_reader->debugDumpText(n > 0 ? (size_t)n : 480);
  }
  return 0;
}
MSH_CMD_EXPORT(dumptext, dump text as hex: [all|bytes] or <off> <bytes>);

bool ui_reader_pending_layout(void)
{
  /* book2 排版在页面切换时同步完成，不需要主循环追后台任务。 */
  return false;
}

static int s_prefetch_state = -1;

void ui_reader_prefetch_idle(int max_ms)
{
  if (s_active_reader) s_prefetch_state = s_active_reader->prefetchStep(max_ms);
  else s_prefetch_state = -1;
}

bool ui_reader_prefetch_active(void)
{
  /* 开始下一页预绘后，主循环缩短等待间隔直到画完（通常在一次刷屏内完成）。 */
  return s_prefetch_state == 0 && s_active_reader != nullptr;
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
  /*
   * 释放会话持有的 ZIP、字体与章节缓存：U 盘模式卸载文件系统、深度休眠下电前
   * 必须先做这一步，否则悬空句柄会让 elm/dhara 在卸载后继续读写。
   * 阅读位置在挂起前已落盘，回到阅读页时按偏移恢复。
   */
  if (s_active_reader)
  {
    save_reading_progress();
    s_active_reader->suspend();
  }
  /* 已离开阅读页但系统字库仍常驻时也要释放，避免卸载文件系统/下电后悬空。 */
  ttf_font_unload();
}

void ui_reader_mark_settings_changed(void)
{
  s_settings_changed = true;
}

PageReader::PageReader(int index)
    : m_index(index), m_reader(nullptr),
      m_sv_valid(false), m_sv_idx(-1), m_sv_sec(0), m_sv_page(0), m_sv_offset(0)
{
  m_session_start = rt_tick_get_millisecond();
}

PageReader::~PageReader()
{
  if (m_reader)
  {
    if (s_active_reader == m_reader) s_active_reader = nullptr;
    delete m_reader;
    m_reader = nullptr;
  }
}

void PageReader::enter(UiApp &app)
{
  app.resetMargins();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs)
  {
    rt_kprintf("[ui] reader: invalid book index %d\n", m_index);
    return;
  }
  epub_list_state.selected_item = m_index;
  g_last_read_index = m_index;
  m_session_start = rt_tick_get_millisecond();
  m_turns = 0;
  m_wipe_turns = 0;
  m_wipe_interval_seen = ui_settings().page_wipe;
  m_wipe_due = false;
  m_wipe_completed_seen = app.renderer() ? app.renderer()->completed_page_wipes() : 0;
  s_prefetch_state = -1;
  m_sv_valid = false;
  m_sv_idx = -1;
  applyReaderMargins();

  EpubListItem &item = epub_list_state.epub_list[m_index];
  const rt_tick_t t_open = rt_tick_get_millisecond();
  /* 新进度带章节内偏移；旧进度只有页码，偏移为 0 时退回页码定位。 */
  if (item.current_offset > 0)
    openReaderAtOffset(item.current_section, item.current_offset);
  else
    openReader(item.current_section, item.current_page);
  rt_kprintf("[open] page enter open=%u ms\n", (unsigned)(rt_tick_get_millisecond() - t_open));

  m_turn_sec = item.current_section;
  m_turn_page = item.current_page;
  m_turn_offset = item.current_offset;
  app.requestFullRefresh();
}

void PageReader::leave(UiApp &app)
{
  (void)app;
  if (m_reader)
  {
    syncStateFromReader();
    save_reading_progress();
    if (s_active_reader == m_reader) s_active_reader = nullptr;
    delete m_reader;
    m_reader = nullptr;
  }
  reading_settings_use_reader_face(0);
}

void PageReader::openReader(int section, int page)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  if (m_reader)
  {
    if (s_active_reader == m_reader) s_active_reader = nullptr;
    delete m_reader;
    m_reader = nullptr;
  }

  EpubListItem &item = epub_list_state.epub_list[m_index];
  ReaderSession *reader = new ReaderSession();
  if (!reader || !reader->open(item.path, section, page))
  {
    rt_kprintf("[reader] load failed: %s\n", item.path);
    delete reader;
    s_active_reader = nullptr;
    return;
  }
  m_reader = reader;
  s_active_reader = reader;
  syncStateFromReader();
}

void PageReader::openReaderAtOffset(int section, unsigned int offset)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  if (m_reader)
  {
    if (s_active_reader == m_reader) s_active_reader = nullptr;
    delete m_reader;
    m_reader = nullptr;
  }

  EpubListItem &item = epub_list_state.epub_list[m_index];
  ReaderSession *reader = new ReaderSession();
  if (!reader || !reader->openAt(item.path, section, offset))
  {
    rt_kprintf("[reader] load failed: %s\n", item.path);
    delete reader;
    s_active_reader = nullptr;
    return;
  }
  m_reader = reader;
  s_active_reader = reader;
  syncStateFromReader();
}

void PageReader::syncStateFromReader()
{
  if (!m_reader || m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  EpubListItem &item = epub_list_state.epub_list[m_index];
  int chapter = m_reader->chapter();
  int page = m_reader->page();
  int pages = m_reader->pageCount();
  if (chapter < 0) chapter = 0;
  if (page < 0) page = 0;
  if (pages < 0) pages = 0;
  item.current_section = (uint16_t)chapter;
  item.current_page = (uint16_t)page;
  item.pages_in_current_section = (uint16_t)pages;
  item.current_offset = (uint32_t)m_reader->chapterOffset();
  item.progress_pct = (uint8_t)m_reader->bookProgressPct();
}

int PageReader::tocCount()
{
  return m_reader ? m_reader->navigationCount() : 0;
}

const char *PageReader::tocTitle(int index)
{
  return m_reader ? m_reader->navigationTitle(index) : "";
}

int PageReader::tocSpine(int index)
{
  return m_reader ? m_reader->navigationChapter(index) : -1;
}

int PageReader::tocLevel(int index)
{
  return m_reader ? m_reader->navigationLevel(index) : 0;
}

int PageReader::currentSection() const
{
  if (m_reader) return m_reader->chapter();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].current_section;
}

int PageReader::currentPage() const
{
  if (m_reader) return m_reader->page();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].current_page;
}

int PageReader::pagesInSection() const
{
  if (m_reader) return m_reader->pageCount();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].pages_in_current_section;
}

bool PageReader::chapterIsWindowed() const
{
  return m_reader && m_reader->chapterIsWindowed();
}

unsigned int PageReader::chapterOffset() const
{
  if (m_reader) return (unsigned int)m_reader->chapterOffset();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].current_offset;
}

int PageReader::bookProgressPct() const
{
  /* 全书进度按章节字节累计；大章节分段后页码不代表进度。 */
  if (m_reader) return m_reader->bookProgressPct();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].progress_pct;
}

const char *PageReader::bookTitle() const
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return "";
  return epub_list_state.epub_list[m_index].title;
}

void PageReader::jumpToSection(int section)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs || section < 0) return;
  if (m_reader)
  {
    (void)m_reader->goToChapter(section, 0);
    if (m_reader->pageCount() <= 0)
      openReader(section, 0);
    else
      syncStateFromReader();
  }
  else
  {
    openReader(section, 0);
  }
  EpubListItem &item = epub_list_state.epub_list[m_index];
  m_turn_sec = item.current_section;
  m_turn_page = item.current_page;
  m_turn_offset = item.current_offset;
  defer_progress_save();
}

void PageReader::jumpToToc(int index)
{
  if (!m_reader || index < 0) return;
  if (!m_reader->goToNavigation(index))
  {
    const int section = tocSpine(index);
    if (section >= 0) openReader(section, 0);
  }
  else
  {
    syncStateFromReader();
  }
  EpubListItem &item = epub_list_state.epub_list[m_index];
  m_turn_sec = item.current_section;
  m_turn_page = item.current_page;
  m_turn_offset = item.current_offset;
  defer_progress_save();
}

void PageReader::jumpToBookmark(int section, int page, unsigned int offset)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  const int target_section = section < 0 ? 0 : section;
  const int target_page = page < 0 ? 0 : page;
  if (m_reader)
  {
    const bool ok = offset > 0 ? m_reader->goToChapterOffset(target_section, offset)
                               : m_reader->goToChapter(target_section, target_page);
    if (!ok || m_reader->pageCount() <= 0)
    {
      if (offset > 0) openReaderAtOffset(target_section, offset);
      else openReader(target_section, target_page);
    }
    else
    {
      syncStateFromReader();
    }
  }
  else
  {
    if (offset > 0) openReaderAtOffset(target_section, offset);
    else openReader(target_section, target_page);
  }
  EpubListItem &item = epub_list_state.epub_list[m_index];
  m_turn_sec = item.current_section;
  m_turn_page = item.current_page;
  m_turn_offset = item.current_offset;
  defer_progress_save();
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

void PageReader::applyReaderMargins()
{
  Renderer *r = UiServices::renderer();
  if (!r) return;
  r->set_margin_top(24);
  const int reader_margin = reading_settings_get_margin();
  r->set_margin_left(reader_margin);
  r->set_margin_right(reader_margin);
  r->set_margin_bottom(40);
}

void PageReader::resume(UiApp &app)
{
  applyReaderMargins();
  /* 浮层/设置页返回后帧缓冲不一定是书页，先丢弃“屏幕上页”记录；
   * 本页重新绘制后会自动恢复记录。 */
  if (m_reader) m_reader->forgetShown();
  if (m_reader && m_reader->isSuspended())
  {
    /* 从 U 盘模式、深度休眠或改设置前的挂起中恢复。 */
    if (!m_reader->resume())
    {
      rt_kprintf("[reader] resume failed, reopen by saved progress\n");
      EpubListItem &item = epub_list_state.epub_list[m_index];
      if (item.current_offset > 0)
        openReaderAtOffset(item.current_section, item.current_offset);
      else
        openReader(item.current_section, item.current_page);
    }
    else
    {
      syncStateFromReader();
    }
  }

  if (m_reader && s_settings_changed)
  {
    s_settings_changed = false;
    const size_t offset = m_reader->partOffset();
    if (!m_reader->refreshLayout(offset))
    {
      rt_kprintf("[reader] relayout failed, reopen at saved offset\n");
      EpubListItem &item = epub_list_state.epub_list[m_index];
      if (item.current_offset > 0)
        openReaderAtOffset(item.current_section, item.current_offset);
      else
        openReader(item.current_section, item.current_page);
    }
    else
    {
      syncStateFromReader();
    }
  }

  if (m_index >= 0 && m_index < epub_list_state.num_epubs)
  {
    EpubListItem &item = epub_list_state.epub_list[m_index];
    m_turn_sec = item.current_section;
    m_turn_page = item.current_page;
    m_turn_offset = item.current_offset;
    defer_progress_save();
  }
  app.requestFullRefresh();
  app.markDirty();
}

void PageReader::syncWipeCompletion(Renderer *renderer)
{
  const uint32_t completed = renderer ? renderer->completed_page_wipes() : m_wipe_completed_seen;
  if (completed == m_wipe_completed_seen) return;
  m_wipe_completed_seen = completed;
  /* 扫描期间仍可翻页；只扣除一次周期，保守保留其后的翻页。 */
  const int period = m_wipe_interval_seen;
  if (period > 0 && m_wipe_turns >= period) m_wipe_turns -= period;
  m_wipe_due = period > 0 && m_wipe_turns >= period;
}

void PageReader::afterTurn()
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  syncWipeCompletion(UiServices::renderer());
  syncStateFromReader();
  EpubListItem &it = epub_list_state.epub_list[m_index];

  if (it.current_section != m_turn_sec || it.current_page != m_turn_page ||
      it.current_offset != m_turn_offset)
  {
    const bool sec_changed = (it.current_section != m_turn_sec);
    m_turn_sec = it.current_section;
    m_turn_page = it.current_page;
    m_turn_offset = it.current_offset;
    m_turns++;
    const int wipe_period = ui_settings().page_wipe;
    if (wipe_period != m_wipe_interval_seen)
    {
      m_wipe_interval_seen = wipe_period;
      m_wipe_turns = 0;
      m_wipe_due = false;
    }
    if (wipe_period > 0)
    {
      if (m_wipe_turns < 1000000) ++m_wipe_turns;
      m_wipe_due = m_wipe_turns >= wipe_period;
    }

    int period = screen_get_full_refresh_period();
    if (sec_changed)
    {
      /* 到期的水波纹留到稳定的下一次翻页；换章不能提前消耗清屏计数。 */
      ui_board_epd_request_gl16();
    }
    else if (ui_settings().official_refresh)
    {
      ui_board_epd_request_gl16();
    }
    else if (period < 0 && m_reader && !m_reader->currentPageHasImage())
    {
      ui_board_epd_request_partial();
    }
    else
    {
      ui_board_epd_request_gl16();
    }
  }

  if (m_sv_valid && m_sv_idx == m_index && m_sv_sec == it.current_section &&
      m_sv_page == it.current_page && m_sv_offset == it.current_offset)
  {
    return;
  }
  defer_progress_save();
  m_sv_valid = true;
  m_sv_idx = m_index;
  m_sv_sec = it.current_section;
  m_sv_page = it.current_page;
  m_sv_offset = it.current_offset;
}

void PageReader::quiesceLayout()
{
  if (!m_reader) return;
  syncStateFromReader();
  save_reading_progress();
  m_reader->suspend();
}

void PageReader::rebuildWithAnchor()
{
  if (!m_reader) return;
  const size_t offset = m_reader->partOffset();
  if (m_reader->refreshLayout(offset))
  {
    syncStateFromReader();
  }
}

void PageReader::onStorageExit()
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  struct stat st;
  if (stat(epub_list_state.epub_list[m_index].path, &st) != 0)
  {
    /* PC 在 U 盘模式下删了正在读的书：会话失效，主循环据此退回书架。 */
    if (m_reader)
    {
      if (s_active_reader == m_reader) s_active_reader = nullptr;
      delete m_reader;
      m_reader = nullptr;
    }
    return;
  }
  if (m_reader && m_reader->isSuspended() && !m_reader->resume())
  {
    rt_kprintf("[reader] resume after storage exit failed\n");
    if (s_active_reader == m_reader) s_active_reader = nullptr;
    delete m_reader;
    m_reader = nullptr;
  }
}

void PageReader::startJumpOverlay()
{
  /* 保留旧入口供外部调用；新阅读会话不使用旧跳页覆盖层。 */
}

void PageReader::toolbarTurn(int delta)
{
  if (!m_reader || delta == 0) return;
  bool changed = false;
  for (int i = 0; i < (delta < 0 ? -delta : delta); ++i)
  {
    if (delta > 0) changed = m_reader->next() || changed;
    else changed = m_reader->prev() || changed;
  }
  if (changed) afterTurn();
}

void PageReader::toolbarJump(int page)
{
  if (!m_reader || page < 0) return;
  if (m_reader->goToPage(page)) afterTurn();
}

void PageReader::turnOne(UiApp &app, int direction)
{
  if (!m_reader) return;
  const bool old_image = m_reader->currentPageHasImage();
  const int old_section = m_reader->chapter();
  const int old_page = m_reader->page();
  const size_t old_offset = m_reader->chapterOffset();
  const rt_tick_t t_turn = rt_tick_get_millisecond();
  if (!(direction > 0 ? m_reader->next() : m_reader->prev())) return;
  const rt_tick_t t_next = rt_tick_get_millisecond();
  const bool same_part = m_reader->chapter() == old_section &&
                         m_reader->page() == old_page + (direction > 0 ? 1 : -1) &&
                         (direction > 0 ? m_reader->chapterOffset() > old_offset :
                                          m_reader->chapterOffset() < old_offset);
  syncWipeCompletion(app.renderer());
  if (ui_settings().page_wipe != m_wipe_interval_seen)
  {
    m_wipe_interval_seen = ui_settings().page_wipe;
    m_wipe_turns = 0;
    m_wipe_due = false;
  }
  const bool clean_due = ui_settings().page_wipe > 0 &&
                         (m_wipe_due || m_wipe_turns + 1 >= ui_settings().page_wipe);
  const bool animate = clean_due && same_part && !old_image &&
                       !m_reader->currentPageHasImage() && app.requestPageWipe(direction);
  afterTurn();
  rt_kprintf("[turn] next %u ms, state %u ms\n", (unsigned)(t_next - t_turn),
             (unsigned)(rt_tick_get_millisecond() - t_next));
  if (animate) rt_kprintf("[wipe] due interval=%d dir=%d\n", ui_settings().page_wipe, direction);
}

UiEventResult PageReader::onKey(UiApp &app, UIAction key)
{
  if (!m_reader)
  {
    (void)key;
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (key == DOWN)
  {
    turnOne(app, 1);
    return UiEventResult::HANDLED;
  }
  if (key == UP)
  {
    turnOne(app, -1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

void PageReader::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  applyReaderMargins();

  if (!m_reader)
  {
    app.resetMargins();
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

  unsigned char *fb = renderer->raw_framebuffer();
  if (fb && m_reader) m_reader->stashShown(fb);   /* 清屏前保存屏幕上的上一页 */
  renderer->clear_screen();
  if (fb)
  {
    const rt_tick_t t_render = rt_tick_get_millisecond();
    if (!m_reader->renderCached(renderer, fb))
      m_reader->render(renderer, fb);
    const rt_tick_t render_ms = rt_tick_get_millisecond() - t_render;
    if (render_ms > 30) rt_kprintf("[turn] render %u ms\n", (unsigned)render_ms);
    applyReaderMargins();
  }

  if (currentSection() != m_turn_sec) afterTurn();

  const int w = UiTheme::SCREEN_W;
  const int h = UiTheme::SCREEN_H;
  const int split = h * 2 / 3;
  g_ui_controls.add(0, 0, w / 3, split, ID_PREV, UI_CTL_TAP);
  g_ui_controls.add(w / 3, 0, w / 3, split, ID_MENU, UI_CTL_TAP);
  g_ui_controls.add(w * 2 / 3, 0, w - w * 2 / 3, split, ID_NEXT, UI_CTL_TAP);
  g_ui_controls.add(0, split, w / 2, h - split, ID_PREV, UI_CTL_TAP);
  g_ui_controls.add(w / 2, split, w - w / 2, h - split, ID_NEXT, UI_CTL_TAP);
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
    turnOne(app, -1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_NEXT)
  {
    turnOne(app, 1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_MENU)
  {
    /* 中间轻触先打开阅读工具栏，再从“排版”进入阅读设置，避免误触直接进设置 */
    app.push(new ReaderToolbarPage(this));
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult PageReader::onInput(UiApp &app, const UiInput &input)
{
  if (!m_reader)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }

  if (input.gesture == UiGesture::SWIPE_DOWN && input.start_y < 60)
  {
    app.push(new QuickPanelPage(reading_settings_get_size()));
    return UiEventResult::HANDLED;
  }

  switch (input.gesture)
  {
  case UiGesture::SWIPE_LEFT:
    turnOne(app, 1);
    return UiEventResult::HANDLED;
  case UiGesture::SWIPE_RIGHT:
    turnOne(app, -1);
    return UiEventResult::HANDLED;
  case UiGesture::SWIPE_UP:
  case UiGesture::LONG:
    app.push(new ReaderToolbarPage(this));
    return UiEventResult::HANDLED;
  default:
    return UiEventResult::IGNORED;
  }
}
