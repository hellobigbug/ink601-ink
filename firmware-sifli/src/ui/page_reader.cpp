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
#include "page_reader_tools.h"
#include "bookmarks.h"
#include "ui_board.h"
#include "ui_settings.h"
#include "page_root.h"
#include "book_progress.h"
#include "reading_stats.h"

extern "C" void ttf_font_unload(void);
/* TF 卡自愈重挂（SF32Paper.cpp）：复位后偶发 sd0 没注册 / /sdcard 没挂上 */
extern "C" int tf_remount(void);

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


/* 顶部浮动栏：返回 / 当前章节名 / 书签 · 目录。只在阅读设置浮层打开时绘制。
 * 设计稿 x=32,y=44,w=694,h=56,rx=28，白底 2px 黑描边。 */
void ui_draw_reader_top_bar(Renderer *r, PageReader *page)
{
  const int x = 32, y = 44, w = 694, h = 56;
  const int cy = y + h / 2;
  ui_round_fill(r, x, y, w, h, h / 2, Kk::PAPER);
  ui_round_stroke_ring(r, x, y, w, h, h / 2, 2, Kk::INK);

  Kk::icon(r, Kk::IC_CHEVRON_L, x + 32, cy, 20, Kk::INK);
  Kk::text_mid(r, x + 50, cy, "返回", 22, false, Kk::INK);

  /* 当前章节名：优先用目录里对应正文的条目标题，拿不到退回「第 N 章」/ 书名。 */
  char fallback[128];
  const char *title = nullptr;
  const int cur = page->currentSection();
  const int toc_n = page->tocCount();
  for (int i = 0; i < toc_n && !title; ++i)
  {
    if (page->tocSpine(i) != cur) continue;
    const char *tt = page->tocTitle(i);
    if (tt && tt[0]) title = tt;
  }
  if (!title)
  {
    const char *bt = page->bookTitle();
    if (page->chapterCount() > 1 || cur > 0 || !bt || !bt[0])
    {
      rt_snprintf(fallback, sizeof(fallback), "第 %d 章", cur + 1);
      title = fallback;
    }
    else
    {
      title = bt;
    }
  }
  const int max_w = 380;
  if (Kk::text_width(r, title, 22, true) <= max_w)
    Kk::text_mid_c(r, Kk::W / 2, cy, title, 22, true, Kk::INK);
  else
    Kk::text_mid_fit(r, Kk::W / 2 - max_w / 2, cy, max_w, title, 22, true, Kk::INK);

  /* 当前页是否已加书签：已加时「书签」加粗，前面出现直径 10 的实心黑点。 */
  const char *path = "";
  const int bi = page->bookIndex();
  if (bi >= 0 && bi < epub_list_state.num_epubs) path = epub_list_state.epub_list[bi].path;
  const bool marked =
      bookmarks_find(path, page->currentSection(), page->currentPage(),
                     page->chapterOffset(), (uint16_t)page->bookProgressPermille()) >= 0;
  Kk::text_mid_r(r, x + w - 28, cy, "目录", 22, false, Kk::INK);
  const int bm_right = x + w - 28 - 44 - 24;
  Kk::text_mid_r(r, bm_right, cy, "书签", 22, marked, Kk::INK);
  if (marked)
  {
    /* 圆点跟着「书签」字样实际宽度走，不再按固定 44 估算（字宽不对时会压字或离字太远）。 */
    const int bw = Kk::text_width(r, "书签", 22, true);
    r->fill_circle(bm_right - bw - 14, cy, 5, Kk::INK);
  }

  /* 控件最后登记：控件表逆序命中，点栏内按钮不会落到下方设置页/九宫格的空白热区。 */
  g_ui_controls.add(32, 44, 150, 56, UI_TOP_ID_BACK, UI_CTL_TAP);
  g_ui_controls.add(536, 44, 102, 56, UI_TOP_ID_BOOKMARK, UI_CTL_TAP);
  g_ui_controls.add(640, 44, 86, 56, UI_TOP_ID_TOC, UI_CTL_TAP);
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

/* msh: bookprog
 * 打印当前会话的全书进度（按内容位置算），用来在设备上核对进度数值。
 * 只读不跳转：加载一章要几 KB 栈，msh 线程只有 4 KB，在这里跳转会栈溢出。 */
static int bookprog(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  if (!s_active_reader)
  {
    rt_kprintf("bookprog: no active reader\n");
    return 0;
  }
  const int pm = s_active_reader->bookProgressPermille();
  char pct[24];
  book_progress_format(pct, (int)sizeof(pct), pm);
  rt_kprintf("[bookprog] chapter=%d/%d page=%d/%d permille=%d (%s)\n",
             s_active_reader->chapter() + 1, s_active_reader->chapterCount(),
             s_active_reader->page() + 1, s_active_reader->pageCount(), pm, pct);
  return 0;
}
MSH_CMD_EXPORT(bookprog, bookprog - print whole-book progress by content position);

/* msh: glyphchk [字节数]
 * 统计当前页正文的字形覆盖来源，打印没有任何来源的码点。
 * 用来判断“缺字”是字体没有这个字，还是有字但没画出来。 */
static int glyphchk(int argc, char **argv)
{
  if (!s_active_reader)
  {
    rt_kprintf("glyphchk: no active reader\n");
    return 0;
  }
  const size_t n = argc > 1 ? (size_t)atoi(argv[1]) : 900;
  s_active_reader->debugGlyphReport(n > 0 ? n : 900);
  return 0;
}
MSH_CMD_EXPORT(glyphchk, glyphchk [bytes] - report glyph coverage of the current page);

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
  /* 分片排版进行中同样要短间隔：否则每轮 8ms 的推进会被 50ms 的空闲等待拖慢好几倍。 */
  if (s_active_reader && s_active_reader->layoutPending()) return true;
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
  m_settle_at = 0;
  m_wipe_completed_seen = app.renderer() ? app.renderer()->completed_page_wipes() : 0;
  s_prefetch_state = -1;
  m_sv_valid = false;
  m_sv_idx = -1;
  m_layout_pending_frame = false;
  /* 上一本书在设置页留下的“排版已改”标记不属于新打开的书：新书本来就是全新排版，
   * 不清掉的话，打开后第一次关闭浮层会触发一次多余的整章重排 + 白场全刷。 */
  s_settings_changed = false;
  applyReaderMargins();

  /* 打开书籍：首帧正文落位后做一次全刷，清掉“正在打开”提示页 / 上一页的残影。 */
  m_full_after_open = true;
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
}

void PageReader::leave(UiApp &app)
{
  (void)app;
  m_settle_at = 0;
  if (m_reader)
  {
    syncStateFromReader();
    save_reading_progress();
    /* 本次会话的时长和翻页数累加进累计统计并落盘 */
    reading_stats_add(sessionMinutes(), pagesTurned());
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
  bool ok = reader && reader->open(item.path, section, page);
  if (!ok && reader && !strncmp(item.path, "/sdcard", 7))
  {
    /* 卡没挂上时书一定打不开（书架里的条目来自内部 Flash 的缓存索引）：
     * 先重挂一次再试，避免"看得见书却全都打不开"。 */
    rt_kprintf("[reader] open failed, try remount TF: %s\n", item.path);
    if (tf_remount() == 0)
    {
      /* 卡回来了：书架条目可能还是没挂卡时扫出来的，让它后台重扫一遍 */
      shelf_scan_start();
      ok = reader->open(item.path, section, page);
    }
  }
  if (!ok)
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
  bool ok = reader && reader->openAt(item.path, section, offset);
  if (!ok && reader && !strncmp(item.path, "/sdcard", 7))
  {
    rt_kprintf("[reader] open failed, try remount TF: %s\n", item.path);
    if (tf_remount() == 0)
    {
      shelf_scan_start();
      ok = reader->openAt(item.path, section, offset);
    }
  }
  if (!ok)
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
  item.progress_permille = (uint16_t)m_reader->bookProgressPermille();
  const int chapters = m_reader->chapterCount();
  item.total_sections = (uint16_t)(chapters > 0 ? chapters : 0);
}

int PageReader::tocCount()
{
  return m_reader ? m_reader->navigationCount() : 0;
}

int PageReader::chapterCount() const
{
  return m_reader ? m_reader->chapterCount() : 0;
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

int PageReader::bookProgressPermille() const
{
  /* 全书进度按内容位置算；大章节分段后页码不代表进度。 */
  if (m_reader) return m_reader->bookProgressPermille();
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return 0;
  return epub_list_state.epub_list[m_index].progress_permille;
}

bool PageReader::seekToBookPermille(int permille)
{
  if (!m_reader) return false;
  if (!m_reader->seekToBookPermille(permille)) return false;
  syncStateFromReader();
  return true;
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

void PageReader::jumpToBookmark(int section, int page, unsigned int offset, int permille)
{
  if (m_index < 0 || m_index >= epub_list_state.num_epubs) return;
  /* 没有正文偏移的旧书签：按全书进度千分比跳，排版改过也不会跳错地方。 */
  if (offset == 0 && permille > 0 && m_reader)
  {
    if (m_reader->seekToBookPermille(permille))
    {
      syncStateFromReader();
      EpubListItem &it = epub_list_state.epub_list[m_index];
      m_turn_sec = it.current_section;
      m_turn_page = it.current_page;
      m_turn_offset = it.current_offset;
      defer_progress_save();
      return;
    }
  }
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
  r->set_margin_top(reading_settings_get_margin_top());
  r->set_margin_left(reading_settings_get_margin_left());
  r->set_margin_right(reading_settings_get_margin_right());
  r->set_margin_bottom(reading_settings_get_margin_bottom());
}

void PageReader::resume(UiApp &app)
{
  applyReaderMargins();
  m_settle_at = 0;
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
    /* 换字体 / 排版会重排：分页落地后的第一帧强制全刷，避免新旧版面残影叠在一起。 */
    m_full_after_layout = true;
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
  if (m_full_after_layout && m_reader && !m_reader->layoutPending())
  {
    m_full_after_layout = false;
    ui_refresh_request(UI_REFRESH_WHITE_FULL);
  }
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
      /* 封顶在周期值：一次清屏没做成（扫描忙）时只会在下一次翻页再试，
       * 不会因为计数越滚越大而连续清屏。 */
      if (m_wipe_turns < wipe_period) ++m_wipe_turns;
      m_wipe_due = m_wipe_turns >= wipe_period;
    }

    /* Page content and refresh mode are evaluated once by ui_refresh_frame(). The reader
     * only asks for every row to participate, so margins are not skipped as unchanged. */
    ui_refresh_request(UI_REFRESH_ALL_ROWS);
    m_settle_at = 0;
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

bool PageReader::grayContent() const
{
  return m_reader && m_reader->currentPageHasImage();
}

void PageReader::onIdle(UiApp &app)
{
  /* 分片排版：主循环每轮只推进约 8ms，按键与触摸随时可以插进来。 */
  if (m_reader && m_reader->layoutPending())
  {
    const int r = m_reader->layoutStep(16);
    if (r != 0)
    {
      /* 排版落地（或失败）：同步阅读位置并重画这一页。 */
      if (r < 0) rt_kprintf("[reader] staged layout failed\n");
      m_layout_pending_frame = false;
      syncStateFromReader();
      afterTurn();
      if (m_full_after_layout)
      {
        /* 换字体 / 排版后的新版面第一次落地：白场全刷一次清掉旧版面残影（版面整体变化，属于大变更）。 */
        m_full_after_layout = false;
        ui_refresh_request(UI_REFRESH_WHITE_FULL);
      }
      app.markDirty();
    }
    return;
  }
  if (!m_settle_at || !m_reader) return;
  if (rt_tick_get() < m_settle_at) return;
  if (ui_board_epd_scan_busy()) return;
  if (app.renderer() && app.renderer()->flush_pending()) return;
  m_settle_at = 0;
  /* 帧缓冲里始终保留抗锯齿目标页，直接 GL16 一次即可恢复灰阶字缘。 */
  app.polishGl16();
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

void PageReader::jumpPages(int delta)
{
  if (!m_reader || delta == 0) return;
  const int sec = m_reader->chapter();
  const int cur = m_reader->page();
  const int n = m_reader->pageCount();
  const int target = cur + delta;
  if (n > 1 && target >= 0 && target < n)
  {
    if (m_reader->goToPage(target)) afterTurn();
    return;
  }
  const int per = n > 0 ? n : 1;
  int chapters = ((delta < 0 ? -delta : delta) + per - 1) / per;
  int dest = sec + (delta < 0 ? -chapters : chapters);
  if (dest < 0) dest = 0;
  const int total = m_reader->chapterCount();
  if (total > 0 && dest >= total) dest = total - 1;
  if (dest != sec) jumpToSection(dest);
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
  /* 翻页效果：普通 / 水波纹都按翻页方向做竖条带错相揭示（像水波纹一样从一侧推到另一
   * 侧），整屏不再同时切换，消除整屏闪烁；同时用清洁灰阶差分表（白底 5 推黑 / 9 推白
   * 交替维护），白底每页重新落位，不会留下上一页黑字的白色痕迹。 */
  const bool ripple_page = ui_settings().ripple_every_page != 0;
  /* 只在屏空闲时发起错相揭示：扫描还在跑时这一页退回整屏清洁灰阶差分，下一轮空闲再扫。
   * 「每页水波纹」同样受这道闸约束：扫描一个接一个会拖慢预绘，翻页反而更慢。 */
  const bool display_idle = !ui_board_epd_scan_busy() &&
                            !(app.renderer() && app.renderer()->flush_pending());
  const bool text_turn = same_part && !old_image && !m_reader->currentPageHasImage();
  /* 翻页效果：水波纹（ripple_every_page=1，默认）每页都做错相揭示；
   * 普通（=0）只在「全刷间隔」page_wipe 周期到（m_wipe_turns+1 达到周期）时强制清屏一次，
   * 其余页退回整屏 GL16。注意 afterTurn() 在下面才给 m_wipe_turns 计数，这里要按"翻完这一页
   * 之后的计数"来判断，不能读上一轮留下的 m_wipe_due（否则周期 1 页时会隔页才清一次）。 */
  const int wipe_period = ui_settings().page_wipe;
  const bool period_due = wipe_period > 0 && (m_wipe_turns + 1 >= wipe_period);
  const bool want_sweep = text_turn && display_idle && (ripple_page || period_due);
  /* 幅度 ±2：驱动层选清洁灰阶差分表（epd_wave_wipe_clean）并按符号决定扫过方向。 */
  const bool sweep = want_sweep && app.requestPageWipe(direction * 2);
  afterTurn();
  if (!sweep) ui_refresh_request(UI_REFRESH_GL16_CLEAN);
  /* 错相揭示已经完成灰阶清残影，不再追加润色。 */
  if (sweep) m_settle_at = 0;
  rt_kprintf("[turn] next %u ms, state %u ms\n", (unsigned)(t_next - t_turn),
             (unsigned)(rt_tick_get_millisecond() - t_next));
  if (sweep)
    rt_kprintf("[wipe] sweep dir=%d every=%d clean=1\n", direction, ripple_page ? 1 : 0);
}

/* 自测：改排版设置触发重排，验证页缓存按设置哈希失效。 */
static int rset(int argc, char **argv)
{
  if (argc < 3) { rt_kprintf("usage: rset <size|spacing|bold|refresh> <val>\n"); return 0; }
  int v = atoi(argv[2]);
  if (!strcmp(argv[1], "refresh"))
  {
    /* 自测切换刷新模式：0=极速黑白(period<0) 1=普通灰阶(period40) 2=官方波形。 */
    int official = (v == 2) ? 1 : 0;
    ui_settings().official_refresh = official;
    ui_board_epd_set_official_only(official);
    if (v < 2)
    {
      int period = (v == 0) ? -1 : 40;
      screen_set_full_refresh_period(period);
      ui_board_epd_set_full_refresh_period(period);
    }
    ui_settings_save_deferred();
    extern volatile int ui_request_redraw;
    ui_request_redraw = 1;
    rt_kprintf("[rset] refresh=%d official=%d period=%d\n", v, official, screen_get_full_refresh_period());
    return 0;
  }
  if (!strcmp(argv[1], "size")) reading_settings_set_size(v);
  else if (!strcmp(argv[1], "spacing")) reading_settings_set_spacing(v);
  else if (!strcmp(argv[1], "bold")) reading_settings_set_bold(v);
  else { rt_kprintf("unknown key\n"); return 0; }
  reading_settings_save_deferred();
  s_settings_changed = true;
  extern volatile int ui_request_redraw;
  ui_request_redraw = 1;
  rt_kprintf("[rset] %s=%d relayout\n", argv[1], v);
  return 0;
}
MSH_CMD_EXPORT(rset, tweak reading setting to test page-cache invalidation);

/* 自测：开关跨章预热（章末空闲时把下一章排好并预绘首页）。 */
static int warm_cmd(int argc, char **argv)
{
  if (argc >= 2) reader_warm_set(atoi(argv[1]) ? 1 : 0);
  rt_kprintf("[warm] enabled=%d\n", reader_warm_get());
  return 0;
}
MSH_CMD_EXPORT(warm_cmd, warm <0|1> - toggle next-chapter warm-up);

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
  /* 打开书籍后的第一帧正文：正文画出前显式要求白场全刷。
   * （UI_REFRESH_WHITE_FULL 在画面前置位，ui_refresh_frame 选 white_full 波形。） */
  if (m_full_after_open && !m_reader->layoutPending())
  {
    m_full_after_open = false;
    ui_refresh_request(UI_REFRESH_WHITE_FULL);
    rt_kprintf("[open] first page white full\n");
  }
  /* 分片排版还没落地：屏幕上的旧页就是当前页，这一轮不清屏也不重画，等提交后统一重绘。
   * 同时告诉 UiApp 跳过帧缓冲提交（帧缓冲里是旧页或浮层，刷出去只会多闪一次）。 */
  if (m_reader->layoutPending())
  {
    m_layout_pending_frame = true;
    ui_skip_flush_once = 1;
  }
  if (!m_reader->layoutPending())
  {
    m_layout_pending_frame = false;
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

  }

  const int w = UiTheme::SCREEN_W;
  const int h = UiTheme::SCREEN_H;
  /* 九宫格：上两行左翻页 / 中间呼出菜单 / 右翻页；第三行左右二等分，全是翻页。
   * 屏幕下半部分不再有菜单区，避免想翻页却误触呼出工具栏。 */
  const int col = w / 3;
  const int row = h / 3;
  const bool swap = ui_settings().flip_left_next != 0;
  const int prev_id = swap ? ID_NEXT : ID_PREV;
  const int next_id = swap ? ID_PREV : ID_NEXT;
  for (int r = 0; r < 2; r++)
  {
    const int y = r * row;
    g_ui_controls.add(0, y, col, row, prev_id, UI_CTL_TAP);
    g_ui_controls.add(col, y, col, row, ID_MENU, UI_CTL_TAP);
    g_ui_controls.add(col * 2, y, w - col * 2, row, next_id, UI_CTL_TAP);
  }
  const int half = w / 2;
  g_ui_controls.add(0, row * 2, half, h - row * 2, prev_id, UI_CTL_TAP);
  g_ui_controls.add(half, row * 2, w - half, h - row * 2, next_id, UI_CTL_TAP);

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
    /* 中间轻触直接打开阅读设置 v2：底部 排版 / 翻页 / 显示 / 更多，点哪个展开哪个。 */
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

  const UiSettingsData &set = ui_settings();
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
    /* 竖向滑动在阅读页不再是一个手势。
     *
     * 原来"从下往上滑呼出阅读菜单、从边缘往上滑返回书库"。问题出在滑动阈值：
     * 手势识别把竖向位移超过 72 像素的按压都算成滑动，而翻页区在屏幕下半部分，
     * 手指按下去稍微往上带一点就过阈值了。用户想翻页，结果把阅读设置喊了出来。
     *
     * 现在阅读菜单只能从屏幕上两行的中间一列点出来。这里把上滑按起点还原成一次
     * 普通点击：起点落在翻页区就照旧翻页，落在别处就什么都不做。 */
    {
      const int id = g_ui_controls.hit(input.start_x, input.start_y, UI_CTL_TAP);
      if (id >= 0) return onControl(app, id, UiGesture::TAP, input.start_x, input.start_y);
    }
    return UiEventResult::IGNORED;
  case UiGesture::SWIPE_DOWN:
    if (set.vert_swipe_page)
    {
      turnOne(app, -1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  case UiGesture::LONG:
    if (set.long_press_menu)
    {
      app.push(new ReaderToolbarPage(this));
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  default:
    return UiEventResult::IGNORED;
  }
}
