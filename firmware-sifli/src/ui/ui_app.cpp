#include "ui_app.h"

#include <rtthread.h>

#include "Renderer/Renderer.h"
#include "boards/controls/TouchControls.h"
#include "ui_board.h"
#include "font_ft.h"

UiApp::UiApp(Renderer *renderer)
    : m_renderer(renderer), m_touch_controls(nullptr), m_depth(0),
      m_pending_pops(0), m_dirty(false), m_full_once(false),
      m_drag_id(-1), m_fast_count(0)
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
  if (page)
  {
    page->leave(*this);
    delete page;
  }
  if (top())
  {
    top()->resume(*this);
  }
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

void UiApp::grayPolish()
{
  if (!m_gray_pending)
    return;
  m_gray_pending = false;
  ui_board_epd_request_gl16();
  m_renderer->flush_display();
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

bool UiApp::handleInput(const UiInput &input)
{
  if (m_depth <= 0)
  {
    return false;
  }

  UiPage *page = top();
  UiEventResult result = UiEventResult::IGNORED;

  if (input.gesture == UiGesture::TAP || input.gesture == UiGesture::LONG)
  {
    const unsigned bits = (input.gesture == UiGesture::TAP) ? UI_CTL_TAP : UI_CTL_LONG;
    int id = g_ui_controls.hit(input.x, input.y, bits);
    if (id < 0 && input.gesture == UiGesture::LONG)
    {
      // 慢一点按下的手指仍应触发普通按钮
      id = g_ui_controls.hit(input.x, input.y, UI_CTL_TAP);
      if (id >= 0)
      {
        result = page->onControl(*this, id, UiGesture::TAP, input.x, input.y);
      }
    }
    else if (id >= 0)
    {
      result = page->onControl(*this, id, input.gesture, input.x, input.y);
    }
  }

  if (result == UiEventResult::IGNORED)
  {
    result = page->onInput(*this, input);
  }

  if (result == UiEventResult::POP)
  {
    // 仅当页面仍在栈顶时出栈，避免误关回调里刚 push 的新页面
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

void UiApp::handleKey(UIAction key)
{
  if (m_depth > 0 && m_stack[m_depth - 1]->onKey(*this, key) == UiEventResult::HANDLED)
  {
    m_dirty = true;
  }
}

void UiApp::tick(bool flush)
{
  applyPendingPops();

  if (!m_dirty || !m_renderer)
  {
    return;
  }

  g_ui_controls.begin();
  int start = 0;
  for (int i = m_depth - 1; i >= 0; i--)
  {
    if (m_stack[i]->opaque())
    {
      start = i;
      break;
    }
  }
  const rt_tick_t t_draw0 = rt_tick_get();
  /* 字号/字重按栈顶页面切换（仅在变化时清字形缓存）：UI 固定 28，阅读页随用户设置。
   * 这修复了全局单例字号被阅读设置污染、返回书架后标题仍是大字号的问题。 */
  epd_font_ft_set_size(top() ? top()->uiFontSize() : 28);
  epd_font_ft_set_line_spacing(top() ? top()->uiLineSpacing() : 1.0f);
  epd_font_ft_set_bold(top() ? top()->fontBold() : 2);
  for (int i = start; i < m_depth; i++)
  {
    m_stack[i]->draw(*this, m_renderer);
  }
  const rt_tick_t t_draw1 = rt_tick_get();

  m_dirty = false;

  if (!flush)
  {
    return;
  }

  if (m_full_once)
  {
    m_full_once = false;
    m_gl16_once = false;
    m_gray_pending = false;
    ui_board_epd_request_full();
    m_fast_count = 0;
  }
  else if (m_gl16_once)
  {
    m_gl16_once = false;
    m_gray_pending = false;
    ui_board_epd_request_gl16();
  }
  else if (top() && top()->fastRefresh())
  {
    // 纯黑白 UI 走 12 帧快速局刷（约 2x 速度）；每 12 次插一次 GC16 清残影
    if (++m_fast_count >= 12)
    {
      m_fast_count = 0;
      m_gray_pending = false;
      ui_board_epd_request_full();
      rt_kprintf("ui: GC16 cycle\n");
    }
    else
    {
      ui_board_epd_request_partial();
      /* 局刷只驱动黑白：欠一次 GL16 润色，把字体抗锯齿的 16 级灰驱到面板。
       * 由主循环在用户停止操作约 450ms 后调用 grayPolish() 补刷。 */
      m_gray_pending = true;
    }
  }
  m_renderer->flush_display();
  ui_backlight_reassert();
  const rt_tick_t t_end = rt_tick_get();
  if (t_draw1 - t_draw0 > 40 || t_end - t_draw1 > 40)
  {
    rt_kprintf("ui tick slow: draw=%dms flush=%dms depth=%d cache=%d\n",
               (int)(t_draw1 - t_draw0), (int)(t_end - t_draw1), m_depth,
               epd_font_ft_cache_count());
  }
}

bool UiApp::beginDrag(int x, int y)
{
  if (m_depth <= 0)
  {
    return false;
  }
  int id = g_ui_controls.hit(x, y, UI_CTL_DRAG);
  if (id < 0)
  {
    return false;
  }
  m_drag_id = id;
  top()->onDragStart(*this, id, x, y);
  m_dirty = true;
  return true;
}

void UiApp::dragMove(int x, int y)
{
  if (m_drag_id >= 0 && m_depth > 0)
  {
    top()->onDragMove(*this, m_drag_id, x, y);
    m_dirty = true;
  }
}

void UiApp::endDrag(int x, int y)
{
  if (m_drag_id >= 0 && m_depth > 0)
  {
    top()->onDragEnd(*this, m_drag_id, x, y);
    m_dirty = true;
  }
  m_drag_id = -1;
}

void UiApp::resetMargins()
{
  if (!m_renderer)
  {
    return;
  }
  m_renderer->set_margin_top(0);
  m_renderer->set_margin_left(0);
  m_renderer->set_margin_right(0);
  m_renderer->set_margin_bottom(0);
}
