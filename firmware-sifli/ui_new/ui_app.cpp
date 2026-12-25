#include "ui_app.h"

#include "Renderer/Renderer.h"
#include "boards/controls/TouchControls.h"

static bool is_global_message(UIAction action)
{
  switch (action)
  {
  case MSG_DRAW_LOW_POWER_PAGE:
  case MSG_DRAW_CHARGE_PAGE:
  case MSG_DRAW_WELCOME_PAGE:
  case MSG_UPDATE_CHARGE_STATUS:
  case MSG_BATTERY_CHECK:
    return true;
  default:
    return false;
  }
}

UiApp::UiApp(Renderer *renderer)
    : m_renderer(renderer), m_touch_controls(nullptr), m_depth(0), m_pending_pops(0), m_dirty(false)
{
  for (int i = 0; i < MAX_PAGE_DEPTH; i++)
  {
    m_stack[i] = nullptr;
  }
}

UiApp::~UiApp()
{
  while (m_depth > 0)
  {
    m_depth--;
    UiPage *page = m_stack[m_depth];
    m_stack[m_depth] = nullptr;
    if (page)
    {
      page->leave(*this);
      delete page;
    }
  }
}

bool UiApp::push(UiPage *page)
{
  if (!page)
  {
    return false;
  }
  if (m_depth >= MAX_PAGE_DEPTH)
  {
    rt_kprintf("[ui] page stack full, reject %s\n", page->name());
    delete page;
    return false;
  }
  m_stack[m_depth++] = page;
  page->enter(*this);
  m_dirty = true;
  return true;
}

bool UiApp::pop()
{
  if (m_depth <= 1)
  {
    rt_kprintf("[ui] refuse to pop root page\n");
    return false;
  }
  m_depth--;
  UiPage *page = m_stack[m_depth];
  m_stack[m_depth] = nullptr;
  page->leave(*this);
  delete page;
  m_dirty = true;
  return true;
}

void UiApp::popToRoot()
{
  while (m_depth > 1)
  {
    pop();
  }
}

void UiApp::requestPop(int levels)
{
  if (levels > 0)
  {
    m_pending_pops += levels;
  }
}

void UiApp::applyPendingPops()
{
  while (m_pending_pops > 0 && m_depth > 1)
  {
    pop();
    m_pending_pops--;
  }
  m_pending_pops = 0;
}

UiPage *UiApp::at(int index) const
{
  if (index < 0 || index >= m_depth)
  {
    return nullptr;
  }
  return m_stack[index];
}

bool UiApp::handleAction(UIAction action)
{
  if (m_depth <= 0 || is_global_message(action))
  {
    return false;
  }

  UiPage *page = top();
  UiEventResult result = page->handleEvent(*this, action);

  if (result == UiEventResult::POP)
  {
    // 仅当页面仍在栈顶时出栈，避免误关 handleEvent 内刚 push 的新页面
    if (m_depth > 0 && top() == page)
    {
      pop();
    }
  }
  applyPendingPops();

  if (result == UiEventResult::IGNORED)
  {
    return false;
  }
  m_dirty = true;
  return true;
}

void UiApp::tick(bool flush)
{
  applyPendingPops();

  if (!m_dirty || !m_renderer)
  {
    return;
  }

  // 自底向上绘制，overlay 页面在下层内容之上叠加
  for (int i = 0; i < m_depth; i++)
  {
    m_stack[i]->draw(*this, m_renderer);
  }
  if (m_touch_controls)
  {
    m_touch_controls->render(m_renderer);
  }
  m_dirty = false;

  if (!flush)
  {
    return;
  }

  UiPage *page = top();
  if (page && page->preferredRefresh() == UiRefreshMode::PARTIAL)
  {
    int x = 0, y = 0, w = 0, h = 0;
    page->getPartialRect(x, y, w, h);
    if (w > 0 && h > 0)
    {
      m_renderer->flush_area(x, y, w, h);
    }
    else
    {
      m_renderer->flush_display();
    }
  }
  else
  {
    m_renderer->flush_display();
  }
  if (page)
  {
    page->onRefreshDone();
  }
}

void UiApp::resetMargins()
{
  if (!m_renderer)
  {
    return;
  }
  m_renderer->set_margin_top(STD_MARGIN_TOP);
  m_renderer->set_margin_left(STD_MARGIN_LEFT);
  m_renderer->set_margin_right(STD_MARGIN_RIGHT);
  m_renderer->set_margin_bottom(STD_MARGIN_BOTTOM);
}

bool UiApp::pollAction(rt_mq_t queue, UIAction &out, int timeout_ms)
{
  if (!queue)
  {
    return false;
  }
  uint32_t msg_data = 0;
  if (rt_mq_recv(queue, &msg_data, sizeof(msg_data), rt_tick_from_millisecond(timeout_ms)) != RT_EOK)
  {
    return false;
  }
  out = (UIAction)msg_data;
  return true;
}
