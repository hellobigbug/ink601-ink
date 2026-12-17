#include "ui_app.h"

#include <rtthread.h>
#include <string.h>

#include "Renderer/Renderer.h"
#include "boards/controls/TouchControls.h"
#include "epd_driver.h"
#include "epub_mem.h"
#include "ui_board.h"
#include "font_ft.h"
#include "kk_ui.h"
#include "ui_settings.h"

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
  if (m_lower_cache)
  {
    epub_mem_free(m_lower_cache);
    m_lower_cache = nullptr;
  }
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
  m_wipe_direction = 0;
  m_stack[m_depth++] = page;
  page->enter(*this);
  invalidateLowerCache();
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
  m_wipe_direction = 0;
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
  invalidateLowerCache();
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

  m_wipe_direction = 0;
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
  invalidateLowerCache();
  m_dirty = true;
  return true;
}

void UiApp::handleKey(UIAction key)
{
  m_wipe_direction = 0;
  if (m_depth > 0 && m_stack[m_depth - 1]->onKey(*this, key) == UiEventResult::HANDLED)
  {
    invalidateLowerCache();
    m_dirty = true;
  }
}

void UiApp::invalidateLowerCache()
{
  m_lower_cache_valid = false;
}

void UiApp::tick(bool flush)
{
  applyPendingPops();

  if (ui_freeze) return;   /* 导出帧缓冲期间不重绘，保留脏标记 */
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
  /* 快速局刷只驱动纯黑白：快速页一律用纯黑白绘制（灰字/灰图标在局刷下不会更新）。
   * 用户在“个性化 → 界面灰阶抗锯齿”里开启后，改走 GL16 保留灰阶，但每次刷新慢一倍以上。 */
  const bool fast_top = top() && top()->fastRefresh();
  const bool ui_aa = ui_settings().ui_gray_aa != 0;
  Kk::set_bw(fast_top && !ui_aa);
  /* 字号/字重按栈顶页面切换（仅在变化时清字形缓存）：UI 固定 28，阅读页随用户设置。
   * 这修复了全局单例字号被阅读设置污染、返回书架后标题仍是大字号的问题。 */
  epd_font_ft_set_size(top() ? top()->uiFontSize() : 22);
  epd_font_ft_set_line_spacing(top() ? top()->uiLineSpacing() : 1.0f);
  epd_font_ft_set_bold(top() ? top()->fontBold() : 2);
  epd_font_ft_fg_drawing(1);

  /* 单层非不透明浮层叠在不透明页面上时，缓存浮层下方已经画好的整屏像素。
   * 拖动浮层控件每帧重绘的只有浮层本身，底层书页/设置页无需重复绘制。 */
  uint8_t *fb = m_renderer->raw_framebuffer();
  const size_t fb_bytes = (size_t)EPD_WIDTH * EPD_HEIGHT / 2;
  const bool single_overlay = m_depth >= 2 && top() && !top()->opaque() &&
                              start == m_depth - 2 && fb != nullptr;
  if (single_overlay && !m_lower_cache)
    m_lower_cache = (uint8_t *)epub_mem_malloc(fb_bytes);
  bool restored_lower = false;
  if (single_overlay && m_lower_cache && m_lower_cache_valid &&
      m_cache_depth == m_depth && m_cache_start == start && m_cache_top == top())
  {
    memcpy(fb, m_lower_cache, fb_bytes);
    restored_lower = true;
  }
  if (restored_lower)
  {
    top()->draw(*this, m_renderer);
  }
  else
  {
    for (int i = start; i < m_depth; i++)
    {
      m_stack[i]->draw(*this, m_renderer);
      if (single_overlay && m_lower_cache && i == m_depth - 2)
      {
        memcpy(m_lower_cache, fb, fb_bytes);
        m_cache_top = top();
        m_cache_depth = m_depth;
        m_cache_start = start;
        m_lower_cache_valid = true;
      }
    }
  }
  epd_font_ft_fg_drawing(0);
  const rt_tick_t t_draw1 = rt_tick_get();

  m_dirty = false;

  const int wipe_direction = m_wipe_direction;
  m_wipe_direction = 0;
  if (!flush)
  {
    return;
  }

  /* 阅读页在换章/换书时首屏还没排出来：本帧帧缓冲未变，直接跳过 EPD 刷新，
   * 等排版线程完成后的重绘一次刷出来，避免“空白页/半页”闪一下。 */
  if (ui_skip_flush_once)
  {
    ui_skip_flush_once = 0;
    return;
  }

  if (wipe_direction && top() && !strcmp(top()->name(), "reader") &&
      !m_full_once && !m_reinforce_once && !m_gl16_once)
    m_renderer->request_page_wipe(wipe_direction);

  if (m_full_once)
  {
    m_full_once = false;
    m_gl16_once = false;
    m_reinforce_once = false;
    m_gray_pending = false;
    ui_board_epd_request_full();
    m_fast_count = 0;
  }
  else if (m_reinforce_once)
  {
    m_reinforce_once = false;
    m_gl16_once = false;
    m_gray_pending = false;
    ui_board_epd_request_reinforce();
    m_fast_count = 0;
  }
  else if (m_gl16_once)
  {
    m_gl16_once = false;
    m_gray_pending = false;
    ui_board_epd_request_gl16();
  }
  else if (fast_top && ui_aa)
  {
    m_gray_pending = false;
    ui_board_epd_request_gl16();
  }
  else if (fast_top)
  {
    // 纯黑白 UI 走 12 帧快速局刷（约 2x 速度）；每 8 次插一次 GC16 清残影
    if (++m_fast_count >= 16)
    {
      m_fast_count = 0;
      m_gray_pending = false;
      ui_board_epd_request_reinforce();   /* 隐形全刷：清残影但不黑屏 */
    }
    else
    {
      ui_board_epd_request_partial();
      m_gray_pending = false;
    }
  }
  m_renderer->flush_display();
  ui_backlight_reassert();
  m_last_tick = rt_tick_get();
  const rt_tick_t t_end = rt_tick_get();
  if (t_draw1 - t_draw0 > 40 || t_end - t_draw1 > 40)
  {
    rt_kprintf("ui tick slow: draw=%dms flush=%dms depth=%d cache=%d\n",
               (int)(t_draw1 - t_draw0), (int)(t_end - t_draw1), m_depth,
               epd_font_ft_cache_count());
  }
}

/* 局刷会累积残影：界面停顿 6 秒且期间做过 6 次以上刷新时，自动做一次隐形全刷 */
void UiApp::idleClean()
{
  if (m_dirty || m_fast_count < 6) return;
  if (rt_tick_get() - m_last_tick < rt_tick_from_millisecond(6000)) return;
  /* 阅读页有自己的水波纹周期清理，且静止时不应突然重绘/刷新页面。 */
  UiPage *t = top();
  if (t && !strcmp(t->name(), "reader")) return;
  m_reinforce_once = true;
  m_dirty = true;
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
  invalidateLowerCache();
  m_dirty = true;
  return true;
}

void UiApp::dragMove(int x, int y)
{
  if (m_drag_id >= 0 && m_depth > 0)
  {
    top()->onDragMove(*this, m_drag_id, x, y);
    if (top()->redrawOnDrag()) m_dirty = true;
  }
}

void UiApp::endDrag(int x, int y)
{
  if (m_drag_id >= 0 && m_depth > 0)
  {
    top()->onDragEnd(*this, m_drag_id, x, y);
    invalidateLowerCache();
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
