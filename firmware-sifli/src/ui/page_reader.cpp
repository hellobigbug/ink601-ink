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
  if (m_index < 0 || m_index >= epub_list_state.num_epubs)
  {
    rt_kprintf("[ui] reader: invalid book index %d\n", m_index);
    return;
  }
  epub_list_state.selected_item = m_index;
  g_last_read_index = m_index;
  openReader(epub_list_state.epub_list[m_index].current_section);
  app.requestFullRefresh();
}

void PageReader::leave(UiApp &app)
{
  (void)app;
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
  m_reader = new EpubReader(item, r);
  m_reader->set_state_section(section);
  m_reader->load();
  s_active_reader = m_reader;
}

void ui_reader_mark_settings_changed(void)
{
  s_settings_changed = true;
}

void PageReader::resume(UiApp &app)
{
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

UiEventResult PageReader::onKey(UiApp &app, UIAction key)
{
  (void)app;
  if (!m_reader || m_reader->is_overlay_active())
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
  renderer->set_margin_top(kReaderTopInset);
  /* 左右边距由 reading_settings 统一管理（get_page_width 依赖它排版/页码居中）。
   * 旧实现每帧清零，覆盖了设置里的边距，导致"边距"调节实际失效。 */
  const int reader_margin = reading_settings_get_margin();
  renderer->set_margin_left(reader_margin);
  renderer->set_margin_right(reader_margin);
  renderer->set_margin_bottom(40);

  if (!m_reader)
  {
    renderer->clear_screen();
    return;
  }

  if (m_need_clear)
  {
    renderer->clear_screen();
    m_need_clear = false;
  }

  m_reader->render();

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

  // 三分区：左=上一页，中=呼出工具栏，右=下一页
  const int w = UiTheme::SCREEN_W;
  const int h = UiTheme::SCREEN_H;
  g_ui_controls.add(0, 0, w / 3, h, ID_PREV, UI_CTL_TAP);
  g_ui_controls.add(w / 3, 0, w / 3, h, ID_MENU, UI_CTL_TAP);
  g_ui_controls.add(w * 2 / 3, 0, w - w * 2 / 3, h, ID_NEXT, UI_CTL_TAP);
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
      app.push(new ReaderToolbarPage(this));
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
  (void)app;
  if (!m_reader)
  {
    return UiEventResult::IGNORED;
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
