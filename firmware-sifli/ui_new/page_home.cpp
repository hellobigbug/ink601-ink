#include "page_home.h"

#include "page_menu.h"
#include "page_reader.h"

#include "Renderer/Renderer.h"

PageHome::PageHome(EpubListState *state)
    : m_state(state), m_selected(0), m_first_visible(0)
{
}

void PageHome::enter(UiApp &app)
{
  app.resetMargins();
  reload();
}

void PageHome::reload()
{
  int count = bookCount();
  if (count <= 0)
  {
    m_selected = 0;
    m_first_visible = 0;
    return;
  }
  if (m_selected >= count)
  {
    m_selected = count - 1;
  }
  if (m_selected < 0)
  {
    m_selected = 0;
  }
  ensureVisible();
}

int PageHome::bookCount() const
{
  if (!m_state || m_state->num_epubs <= 0)
  {
    return 0;
  }
  int count = m_state->num_epubs;
  if (count > MAX_EPUB_LIST_SIZE)
  {
    count = MAX_EPUB_LIST_SIZE;
  }
  return count;
}

const char *PageHome::bookTitle(int index) const
{
  if (!m_state || index < 0 || index >= bookCount())
  {
    return "";
  }
  const EpubListItem &item = m_state->epub_list[index];
  if (item.title[0] != '\0')
  {
    return item.title;
  }
  if (item.path[0] != '\0')
  {
    return item.path;
  }
  return "未命名";
}

void PageHome::moveSelection(int delta)
{
  int count = bookCount();
  if (count <= 0)
  {
    return;
  }
  m_selected += delta;
  if (m_selected < 0)
  {
    m_selected = 0;
  }
  if (m_selected >= count)
  {
    m_selected = count - 1;
  }
  ensureVisible();
}

void PageHome::ensureVisible()
{
  if (m_selected < m_first_visible)
  {
    m_first_visible = m_selected;
  }
  if (m_selected >= m_first_visible + VISIBLE_ROWS)
  {
    m_first_visible = m_selected - VISIBLE_ROWS + 1;
  }
  if (m_first_visible < 0)
  {
    m_first_visible = 0;
  }
}

void PageHome::draw(UiApp &app, Renderer *renderer)
{
  app.resetMargins();
  renderer->clear_screen();

  const int lh = renderer->get_line_height();
  const int header_h = lh + 18;
  const int hint_h = lh + 14;
  const int page_w = renderer->get_page_width();
  const int page_h = renderer->get_page_height();
  const int count = bookCount();

  // 页眉
  renderer->draw_text(0, 2, "书库", true);
  char info[32];
  rt_snprintf(info, sizeof(info), "%d 本", count);
  int info_w = renderer->get_text_width(info);
  renderer->draw_text(page_w - info_w, 2, info, false, true);
  renderer->fill_rect(0, header_h - 2, page_w, 2, 0);

  // 列表
  const int list_y = header_h + 4;
  int list_h = page_h - list_y - hint_h;
  if (list_h < 1)
  {
    list_h = 1;
  }
  int cell_h = list_h / VISIBLE_ROWS;
  if (cell_h < 1)
  {
    cell_h = 1;
  }

  if (count == 0)
  {
    renderer->draw_text(0, list_y + 8, "未接入书库数据", true);
    renderer->draw_text(0, list_y + 8 + lh + 6, "TODO: 从 EpubList 读取 EpubListItem", false, true);
    for (int i = 0; i < 3; i++)
    {
      int bar_y = list_y + 8 + (lh * 2) + 26 + i * (lh + 10);
      if (bar_y + lh > list_y + list_h)
      {
        break;
      }
      renderer->fill_rect(0, bar_y, page_w - i * (page_w / 8), lh / 2, 200);
    }
  }
  else
  {
    ensureVisible();
    for (int row = 0; row < VISIBLE_ROWS; row++)
    {
      int index = m_first_visible + row;
      if (index >= count)
      {
        break;
      }
      int y = list_y + row * cell_h;
      bool selected = (index == m_selected);

      if (selected)
      {
        renderer->draw_rect(0, y + 1, page_w - 1, cell_h - 2, 0);
        renderer->fill_rect(2, y + 4, 6, cell_h - 8, 0);
      }

      const char *title = bookTitle(index);
      renderer->draw_text(14, y + 4, title, selected);

      if (cell_h >= lh * 2 + 12)
      {
        const EpubListItem &item = m_state->epub_list[index];
        char sub[48];
        rt_snprintf(sub, sizeof(sub), "第 %d 节  第 %d 页",
                    item.current_section + 1, item.current_page + 1);
        renderer->draw_text(14, y + 4 + lh, sub, false, true);
      }
      if (!selected)
      {
        renderer->fill_rect(0, y + cell_h - 1, page_w, 1, 200);
      }
    }
  }

  // 底部操作提示
  int hy = page_h - hint_h + 2;
  renderer->fill_rect(0, hy - 4, page_w, 1, 150);
  renderer->draw_text(0, hy, "UP/DOWN 选择  SELECT 打开  UPGLIDE 菜单", false, true);

  app.resetMargins();
}

void PageHome::openSelected(UiApp &app)
{
  if (m_on_open_book)
  {
    m_on_open_book(app, m_selected);
    return;
  }
  if (bookCount() <= 0)
  {
    rt_kprintf("[ui] home: no books, TODO: integrate EpubList\n");
    return;
  }
  EpubListItem &item = m_state->epub_list[m_selected];
  if (item.path[0] == '\0')
  {
    rt_kprintf("[ui] home: empty path at index %d\n", m_selected);
    return;
  }
  app.push(new PageReader(app.renderer(), item));
}

void PageHome::openSettings(UiApp &app)
{
  if (m_on_open_settings)
  {
    m_on_open_settings(app);
    return;
  }
  // 占位设置菜单：证明菜单弹出/回调/返回链路可用
  PageMenu *menu = new PageMenu("设置");
  menu->setOverlay(true);
  menu->addItem("阅读设置（TODO）", [](UiApp &) { rt_kprintf("[ui] TODO: open reading settings\n"); });
  menu->addItem("设备信息（TODO）", [](UiApp &) { rt_kprintf("[ui] TODO: device info\n"); });
  menu->addBackItem("关闭");
  app.push(menu);
}

UiEventResult PageHome::handleEvent(UiApp &app, UIAction action)
{
  switch (action)
  {
  case UP:
  case PREV_OPTION:
    moveSelection(-1);
    return UiEventResult::HANDLED;

  case DOWN:
  case NEXT_OPTION:
    moveSelection(1);
    return UiEventResult::HANDLED;

  case SELECT:
    openSelected(app);
    return UiEventResult::HANDLED;

  case UPGLIDE:
    openSettings(app);
    return UiEventResult::HANDLED;

  case SELECT_BOX:
    // TODO: 触控点选需要命中测试。旧固件依赖全局 book_index；
    // 新 UI 尚未接入触控区域注册，这里先忽略。
    return UiEventResult::IGNORED;

  case NONE:
  default:
    return UiEventResult::IGNORED;
  }
}
