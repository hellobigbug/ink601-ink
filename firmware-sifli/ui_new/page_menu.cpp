#include "page_menu.h"

#include "Renderer/Renderer.h"

PageMenu::PageMenu(const std::string &title)
    : m_title(title), m_selected(0), m_first_visible(0), m_overlay(false)
{
}

void PageMenu::enter(UiApp &app)
{
  app.resetMargins();
  if (m_selected >= (int)m_items.size())
  {
    m_selected = (int)m_items.size() - 1;
  }
  if (m_selected < 0)
  {
    m_selected = 0;
  }
  ensureVisible();
}

int PageMenu::addItem(const std::string &label,
                      std::function<void(UiApp &)> on_select,
                      bool close_after)
{
  UiMenuItem item;
  item.label = label;
  item.on_select = on_select;
  item.close_after = close_after;
  m_items.push_back(item);
  return (int)m_items.size() - 1;
}

int PageMenu::addBackItem(const std::string &label)
{
  return addItem(label, nullptr, true);
}

void PageMenu::clearItems()
{
  m_items.clear();
  m_selected = 0;
  m_first_visible = 0;
}

void PageMenu::moveSelection(int delta)
{
  if (m_items.empty())
  {
    return;
  }
  m_selected += delta;
  if (m_selected < 0)
  {
    m_selected = 0;
  }
  if (m_selected >= (int)m_items.size())
  {
    m_selected = (int)m_items.size() - 1;
  }
  ensureVisible();
}

void PageMenu::ensureVisible()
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

void PageMenu::draw(UiApp &app, Renderer *renderer)
{
  app.resetMargins();

  const int lh = renderer->get_line_height();
  const int page_w = renderer->get_page_width();
  const int page_h = renderer->get_page_height();
  const int pad = 8;
  const int title_h = lh + 16;
  const int row_h = lh + 16;
  const int hint_h = lh + 8;

  int rows = (int)m_items.size();
  if (rows < 1)
  {
    rows = 1;
  }
  if (rows > VISIBLE_ROWS)
  {
    rows = VISIBLE_ROWS;
  }

  int panel_h = title_h + rows * row_h + hint_h + pad * 2;
  int panel_y = 0;
  if (m_overlay)
  {
    if (panel_h > page_h)
    {
      panel_h = page_h;
    }
    panel_y = (page_h - panel_h) / 2;
    if (panel_y < 0)
    {
      panel_y = 0;
    }
  }
  else
  {
    // 整页模式：铺满内容区
    panel_h = page_h;
    panel_y = 0;
  }

  // 面板底色与边框（overlay 时保留下层页面内容）
  renderer->fill_rect(0, panel_y, page_w, panel_h, 255);
  renderer->draw_rect(0, panel_y, page_w - 1, panel_h - 1, 0);

  renderer->draw_text(pad, panel_y + pad, m_title.c_str(), true);
  renderer->fill_rect(pad, panel_y + pad + title_h - 6, page_w - pad * 2, 2, 0);

  // 条目
  ensureVisible();
  int row_y = panel_y + pad + title_h;
  int visible_rows = (panel_h - pad * 2 - title_h - hint_h) / row_h;
  if (visible_rows < 1)
  {
    visible_rows = 1;
  }
  for (int row = 0; row < visible_rows && row < VISIBLE_ROWS; row++)
  {
    int index = m_first_visible + row;
    if (index >= (int)m_items.size())
    {
      break;
    }
    bool selected = (index == m_selected);
    if (selected)
    {
      renderer->draw_rect(pad - 2, row_y + 1, page_w - (pad - 2) * 2, row_h - 2, 0);
      renderer->fill_rect(pad, row_y + 6, 4, row_h - 12, 0);
    }
    renderer->draw_text(pad + (selected ? 12 : 4), row_y + 2,
                        m_items[index].label.c_str(), selected);
    row_y += row_h;
  }

  // 底部提示
  int hint_y = panel_y + panel_h - hint_h - pad + 2;
  renderer->fill_rect(pad, hint_y - 4, page_w - pad * 2, 1, 150);
  const char *hint = ((int)m_items.size() > VISIBLE_ROWS)
                         ? "UP/DOWN 滚动  SELECT 确认  UPGLIDE 关闭"
                         : "UP/DOWN 选择  SELECT 确认  UPGLIDE 关闭";
  renderer->draw_text(pad, hint_y, hint, false, true);

  app.resetMargins();
}

UiEventResult PageMenu::handleEvent(UiApp &app, UIAction action)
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
  {
    if (m_items.empty() || m_selected < 0 || m_selected >= (int)m_items.size())
    {
      return UiEventResult::IGNORED;
    }
    // 先拷贝，防止回调间接修改条目导致引用失效
    std::function<void(UiApp &)> callback = m_items[m_selected].on_select;
    bool close_after = m_items[m_selected].close_after;
    if (callback)
    {
      callback(app);
    }
    return close_after ? UiEventResult::POP : UiEventResult::HANDLED;
  }

  case UPGLIDE:
    return UiEventResult::POP;

  case SELECT_BOX:
    // TODO: 触控点选需要命中测试
    return UiEventResult::IGNORED;

  case NONE:
  default:
    return UiEventResult::IGNORED;
  }
}
