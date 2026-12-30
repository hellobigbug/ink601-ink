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
#include "image_nand_cache.h"
#include <finsh.h>

UiApp::UiApp(Renderer *renderer)
    : m_renderer(renderer), m_touch_controls(nullptr), m_depth(0),
      m_pending_pops(0), m_dirty(false), m_drag_id(-1)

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


void UiApp::markDirtyRegion(int x, int y, int w, int h)
{
  if (w <= 0 || h <= 0) { markDirty(); return; }
  if (m_region_w > 0)
  {
    /* 多个小控件同帧变化：脏区取并集。 */
    const int x0 = x < m_region_x ? x : m_region_x;
    const int y0 = y < m_region_y ? y : m_region_y;
    const int x1 = x + w > m_region_x + m_region_w ? x + w : m_region_x + m_region_w;
    const int y1 = y + h > m_region_y + m_region_h ? y + h : m_region_y + m_region_h;
    m_region_x = x0; m_region_y = y0;
    m_region_w = x1 - x0; m_region_h = y1 - y0;
  }
  else
  {
    m_region_x = x; m_region_y = y; m_region_w = w; m_region_h = h;
  }
  m_dirty = true;
}

bool UiApp::statusClockStale() const
{
  int hh = -1, mm = 0;
  ui_get_clock(&hh, &mm);
  if (hh < 0) return false;   /* 无 RTC：时钟恒为 --:--，不会变 */
  return mm != m_last_full_minute;
}

void UiApp::requestPageSwitch(int direction)
{
  /* 决策全部在 ui_refresh 里：这里只把方向和设置传过去。 */
  ui_refresh_page_switch(direction, ui_settings().exp_ripple_wipe ? 1 : 0);
}

void UiApp::requestSmallClean()
{
  /* 小范围内容变更（阅读设置分页切换、分栏展开收起）：整块面板区域都变了，
   * 仍走清洁灰阶差分把白底维护一遍，但按“页面切换”计不按“控件点击”计。 */
  ui_refresh_request(UI_REFRESH_GL16_CLEAN);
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


  clearPendingRegion();   /* 整页切换：旧页面的脏区绝不能裁剪新页面 */
  m_stack[m_depth++] = page;
  page->enter(*this);
  /* 页面刚入栈的短保护：防止“打开新页的那一下点击”被当成对新页的第二次点击。
   * 原来 600ms 会吞掉正常快速操作；扫描期间触摸本来就由主循环丢弃，250ms 足够。 */
  if (page->opaque()) m_input_guard_until = rt_tick_get() + rt_tick_from_millisecond(250);
  invalidateLowerCache();
  /* Transition policy lives here, after enter(), so page-specific requests cannot
   * override it. Opaque pages use one page transition. Overlays (sheet / panel over the
   * page below) use the clean gray differential so the switch is fast and keeps the white
   * field maintained (界面已统一为纯黑白，不再需要整屏白场全刷).
   * 阅读页（"reader"）：打开书籍首帧由 PageReader 自己要求白场全刷，这里不再排队
   * 错相揭示，避免先入栈时就把水波纹揭示压到白场全刷之后又多刷一遍。 */
  if (page->opaque())
  {
    if (strcmp(page->name(), "reader") != 0) requestPageSwitch(1);
  }
  else ui_refresh_request(UI_REFRESH_GL16_CLEAN);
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


  clearPendingRegion();
  m_depth--;
  UiPage *page = m_stack[m_depth];
  m_stack[m_depth] = nullptr;
  /* 关掉的页面是否是整页界面，要在删除它之前问清楚：删除之后再访问就是读已释放的内存 */
  const bool page_was_opaque = page && page->opaque();
  if (page_was_opaque) m_input_guard_until = rt_tick_get() + rt_tick_from_millisecond(250);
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
  /* Apply the transition after leave()/resume(), making the stack transition authoritative.
   * Closing an overlay uses the same clean-differential policy as opening it. */
  if (page_was_opaque && top() && top()->opaque()) requestPageSwitch(-1);
  else if (!page_was_opaque) ui_refresh_request(UI_REFRESH_GL16_CLEAN);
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
/* 弹到指定页面成为栈顶。目录是从阅读工具栏推上去的，跳章时只弹一层会停在工具栏上，
 * 界面上就变成“点章节却跳出了阅读设置”。 */
void UiApp::popToPage(UiPage *page)
{
  if (!page) return;
  int idx = -1;
  for (int i = 0; i < m_depth; i++)
    if (m_stack[i] == page) { idx = i; break; }
  if (idx < 0 || idx >= m_depth - 1) return;
  m_pending_pops += m_depth - 1 - idx;
}


void UiApp::grayPolish()
{
  ui_refresh_polish(m_renderer);
}

void UiApp::polishGl16()
{
  ui_refresh_polish(m_renderer);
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
  /* A tap that started while the previous page was still opening must not be delivered to
   * the new page (it used to open the reading menu right after a book was opened). */
  if ((int32_t)(m_input_guard_until - rt_tick_get()) > 0) return false;

  ui_refresh_cancel_wipe();
  UiPage *page = top();
  UiEventResult result = UiEventResult::IGNORED;
  const int depth_before = m_depth;
  int region_x = 0, region_y = 0, region_w = 0, region_h = 0;

  if (input.gesture == UiGesture::TAP || input.gesture == UiGesture::LONG)
  {
    const unsigned bits = (input.gesture == UiGesture::TAP) ? UI_CTL_TAP : UI_CTL_LONG;
    int id = g_ui_controls.hit_region(input.x, input.y, bits,
                                      &region_x, &region_y, &region_w, &region_h);
    if (id < 0 && input.gesture == UiGesture::LONG)
    {
      // 慢一点按下的手指仍应触发普通按钮
      id = g_ui_controls.hit_region(input.x, input.y, UI_CTL_TAP,
                                    &region_x, &region_y, &region_w, &region_h);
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
  /* 小控件脏区：仅当处理没有改变页面栈（push/pop 已清脏区）且仍是同一
   * 栈顶时才生效。处理器自己若已 markDirtyRegion 取并集。 */
  if (region_w > 0 && m_depth == depth_before && top() == page)
    markDirtyRegion(region_x, region_y, region_w, region_h);
  /* 浮层自己变了（切标签、调字号）时，下面压着的那一页并没有变：继续用缓存的那张图，
   * 不必每次都把正文重画一遍（重画正文要 70 ~ 650 毫秒）。
   * 下面那一页真的变了的情况，页面会自己调用 markDirty()，那里会作废缓存。 */
  if (!(top() && !top()->opaque())) invalidateLowerCache();
  m_dirty = true;
  return true;
}

void UiApp::handleKey(UIAction key)
{

  if (m_depth > 0 && m_stack[m_depth - 1]->onKey(*this, key) == UiEventResult::HANDLED)
  {
    if (!(top() && !top()->opaque())) invalidateLowerCache();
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

  static bool s_was_frozen = false;
  if (ui_freeze)
  {
    s_was_frozen = true;
    /* 诊断图把界面冻住供拍照：期限到了自动解冻，屏幕不会永远停在旧画面上。 */
    if (ui_freeze_deadline && (rt_int32_t)(rt_tick_get() - ui_freeze_deadline) >= 0)
    {
      ui_freeze_release();
      rt_kprintf("[ui] freeze auto-released\n");
    }
    else
      return;   /* 导出帧缓冲期间不重绘，保留脏标记 */
  }
  else if (s_was_frozen)
  {
    /* 诊断图是直接画帧缓冲的：解冻后浮层缓存里那张旧底层不能再用。 */
    s_was_frozen = false;
    invalidateLowerCache();
  }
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
  /* 快速局刷只驱动纯黑白：快速页一律用纯黑白绘制（灰字 / 灰图标在局刷下不会更新）。
   * 界面灰度抗锯齿固定开启，不再提供关闭。 */
  const bool fast_top = top() && top()->fastRefresh();
  /* UI text is always drawn pure black/white. With gray anti-aliasing the strokes only
   * looked solid on refreshes that quantize to black/white first. On pages with an
   * illustration or a cover (gray refresh) the light gray strokes showed as-is and the
   * text looked thin and blurry. Only the glyphs change here. The UI palette (the light
   * gray fills from fill_gray) keeps its existing look. */
  (void)fast_top;
  Kk::set_bw(false);
  /* Pure black/white UI text looked smeared on the device. Anti-aliased text with lifted
   * coverage (font_ft.c) matches the reader body text, which reads crisp. */
  epd_font_ft_set_bw(0);
  /* 字号 / 字重按栈顶页面切换（仅在变化时清字形缓存）：UI 固定 28，阅读页随用户设置。 */
  epd_font_ft_set_size(top() ? top()->uiFontSize() : 22);
  epd_font_ft_set_line_spacing(top() ? top()->uiLineSpacing() : 1.0f);
  epd_font_ft_set_bold(top() ? top()->fontBold() : 2);
  epd_font_ft_fg_drawing(1);

  /* 单层非不透明浮层叠在不透明页面上时，缓存浮层下方已经画好的整屏像素。 */
  uint8_t *fb = m_renderer->raw_framebuffer();
  const size_t fb_bytes = (size_t)EPD_WIDTH * EPD_HEIGHT / 2;

  /* 开机第一帧，以及页面明确要求的两步刷新（照片）：先整屏刷白再落位。
   * 决策与执行都在 ui_refresh 里。 */
  if (flush) ui_refresh_white_first(m_renderer);
  const bool single_overlay = m_depth >= 2 && top() && !top()->opaque() &&
                              start == m_depth - 2 && fb != nullptr;
  if (single_overlay && !m_lower_cache)
    m_lower_cache = (uint8_t *)epub_mem_malloc(fb_bytes);
  bool restored_lower = false;
  if (single_overlay && m_lower_cache && m_lower_cache_valid &&
      m_cache_depth == m_depth && m_cache_start == start && m_cache_top == top() &&
      m_cache_below == m_stack[start])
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
    if (!m_stack[start]->paperPage()) Kk::page_background(m_renderer);
    for (int i = start; i < m_depth; i++)
    {
      m_stack[i]->draw(*this, m_renderer);
      if (single_overlay && m_lower_cache && i == m_depth - 2)
      {
        memcpy(m_lower_cache, fb, fb_bytes);
        m_cache_top = top();
        m_cache_below = m_stack[start];
        m_cache_depth = m_depth;
        m_cache_start = start;
        m_lower_cache_valid = true;
      }
    }
  }
  epd_font_ft_fg_drawing(0);
  const rt_tick_t t_draw1 = rt_tick_get();

  m_dirty = false;

  if (!flush) { clearPendingRegion(); return; }

  /* 阅读页在换章 / 换书时首屏还没排出来：本帧帧缓冲未变，直接跳过 EPD 刷新，
   * 等排版线程完成后的重绘一次刷出来，避免“空白页 / 半页”闪一下。 */
  if (ui_skip_flush_once)
  {
    ui_skip_flush_once = 0;
    clearPendingRegion();   /* 本帧没刷出去，脏区不能留给下一帧裁剪 */
    return;
  }

  /* 决策全部在 ui_refresh 里：这里只描述这一帧长什么样。 */
  UiFrame frame;
  frame.gray = m_renderer->has_gray() ? 1 : 0;
  frame.fast_page = fast_top ? 1 : 0;
  frame.gray_exact = (top() && top()->grayContent()) ? 1 : 0;
  frame.wipe_dir = 0;
  frame.region_x0 = m_region_w > 0 ? m_region_x : 0;
  frame.region_x1 = m_region_w > 0 ? m_region_x + m_region_w : 0;
  const bool region_frame = frame.region_x1 > frame.region_x0;
  clearPendingRegion();
  ui_refresh_frame(m_renderer, &frame);
  if (!region_frame)
  {
    int hh = -1, mm = 0;
    ui_get_clock(&hh, &mm);
    if (hh >= 0) m_last_full_minute = mm;
  }
  m_renderer->flush_display();
  ui_backlight_reassert();
  ui_refresh_note_flush();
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
  /* 插图位图缓存的压缩和写盘放在这里：渲染路径上只留一次 memcpy。 */
  inc_flush_pending();
  if (top()) top()->onIdle(*this);
  /* 停顿补刷 / 清残影 / 抗衰减的判断全部在 ui_refresh 里，这里只执行结果。 */
  UiPage *t = top();
  const int top_is_reader = (t && !strcmp(t->name(), "reader")) ? 1 : 0;
  const int act = ui_refresh_idle(m_renderer, m_dirty ? 1 : 0, top_is_reader);
  if (act == UI_IDLE_REDRAW) m_dirty = true;
}

bool UiApp::beginDrag(int x, int y)
{
  if (m_depth <= 0)
  {
    return false;
  }
  int rx = 0, ry = 0, rw = 0, rh = 0;
  int id = g_ui_controls.hit_region(x, y, UI_CTL_DRAG, &rx, &ry, &rw, &rh);
  if (id < 0)
  {
    return false;
  }
  m_drag_id = id;
  m_drag_region_x = rx; m_drag_region_y = ry;
  m_drag_region_w = rw; m_drag_region_h = rh;
  if (rw > 0) markDirtyRegion(rx, ry, rw, rh);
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
    if (top()->redrawOnDrag())
    {
      m_dirty = true;
      if (m_drag_region_w > 0)
        markDirtyRegion(m_drag_region_x, m_drag_region_y,
                        m_drag_region_w, m_drag_region_h);
    }
  }
}

void UiApp::endDrag(int x, int y)
{
  if (m_drag_id >= 0 && m_depth > 0)
  {
    top()->onDragEnd(*this, m_drag_id, x, y);
    invalidateLowerCache();
    m_dirty = true;
    if (m_drag_region_w > 0)
      markDirtyRegion(m_drag_region_x, m_drag_region_y,
                      m_drag_region_w, m_drag_region_h);
  }
  m_drag_id = -1;
  m_drag_region_w = 0;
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
