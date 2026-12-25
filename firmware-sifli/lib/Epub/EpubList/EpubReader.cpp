#include <string.h>
#ifndef UNIT_TEST
#include <rtdbg.h>
#else
#define LOG_I(args...)
#define LOG_E(args...)
#define LOG_I(args...)
#define LOG_D(args...)
#endif
#include "EpubReader.h"
#include "Epub.h"
#include "../RubbishHtmlParser/RubbishHtmlParser.h"
#include "../Renderer/Renderer.h"
#include "epub_mem.h"
#include "epub_screen.h"
#include "reading_settings.h"
extern "C" void epd_font_ft_preheat(const char *text);
extern "C" void epd_font_ft_preheat_async(const char *text);
extern "C" void epd_font_ft_preheat_stop(void);
extern "C" void epd_display_request_partial(void);
extern volatile int ui_request_redraw;
extern volatile int ui_skip_flush_once;
static const char *TAG = "EREADER";
extern "C" rt_uint32_t heap_free_size(void);

EpubReader::~EpubReader() {
    stop_layout_thread();
    wait_prefetch();
    if (m_next_parser) { delete m_next_parser; m_next_parser = nullptr; }
    if (m_prefetch_exit_sem) { rt_sem_delete(m_prefetch_exit_sem); m_prefetch_exit_sem = RT_NULL; }
    epd_font_ft_preheat_stop();
    if (m_layout_exit_sem) { rt_sem_delete(m_layout_exit_sem); m_layout_exit_sem = RT_NULL; }
    if(epub) delete epub;
    if(parser) delete parser;
}

void EpubReader::show_busy_once()
{
  if (m_busy_shown) return;   /* 每次 show_busy 都会触发一次整屏刷新 */
  m_busy_shown = 1;
  m_busy_on_screen = 1;
  renderer->show_busy();
}

bool EpubReader::current_page_has_image()
{
  return parser && parser->page_has_image(state.current_page);
}

void EpubReader::update_page_count()
{
    if (!parser) return;
    if (parser->is_layout_done()) {
        state.pages_in_current_section = parser->get_page_count();
    } else {
        int count = parser->get_page_count() - 1;
        state.pages_in_current_section = (count < 1) ? 1 : count;
    }
}

/*==========================================================================
 * 后台排版线程
 *========================================================================*/

void EpubReader::layout_thread_entry(void *param)
{
    EpubReader *self = (EpubReader *)param;
    self->layout_thread_func();
}

void EpubReader::layout_thread_func()
{
    ulog_i(TAG, "Layout thread started");

    while (!m_layout_stop && parser && !parser->is_layout_done())
    {
        int pages_before = state.pages_in_current_section;
        parser->layout_continue(1);
        update_page_count();
        int pages_after = state.pages_in_current_section;
        bool redraw = false;
        if (m_pending_turn && pages_after > state.current_page + 1)
        {
          /* 用户在等这一页：现在排出来了，自动翻过去 */
          m_pending_turn = 0;
          state.current_page++;
          redraw = true;
        }
        /* 之前因占位空页/忙碌跳过绘制：当前页一旦有可见内容就通知重绘 */
        if (m_waiting_page)
        {
          int pc = parser->get_page_count();
          if (state.current_page >= pc && parser->is_layout_done() && pc > 0)
          {
            /* 重新排版后章节变短（如段间距改小），恢复的页码越界：钳到末页 */
            state.current_page = (uint16_t)(pc - 1);
            m_waiting_page = 0;
            redraw = true;
          }
          else if (state.current_page < pc && !parser->page_is_blank(state.current_page))
          {
            m_waiting_page = 0;
            redraw = true;
          }
        }
        /* 追进度时不要每 2 页就整屏重画+刷屏（会拖慢排版也让界面乱闪）：
         * 只在“当前页刚好可显示”时通知一次。
         * 整章排完只在还显示着忙碌标记、或非沉浸模式需要更新页码分母时重绘；
         * 否则内容没变，会白白多刷一次屏（换章/开书时表现为闪一下）。 */
        if (pages_before <= state.current_page && pages_after > state.current_page &&
            !m_waiting_page) redraw = true;
        if (parser->is_layout_done() && !m_layout_done_reported)
        {
          m_layout_done_reported = 1;
          if (m_busy_on_screen || m_waiting_page || !reading_settings_get_immersive()) redraw = true;
        }
        if (redraw) ui_request_redraw = 1;

        ulog_d(TAG, "bg layout: %d pages, done=%d",
               state.pages_in_current_section,
               parser->is_layout_done() ? 1 : 0);

        rt_thread_delay(1);
    }

    ulog_i(TAG, "Layout thread exiting: stop=%d, done=%d, pages=%d",
           m_layout_stop,
           (parser && parser->is_layout_done()) ? 1 : 0,
           parser ? parser->get_page_count() : 0);
    m_layout_running = 0;
    /* P0-3：退出通知必须是最后一次访问 this 的动作；
     * stop 端等到该信号后才允许 delete parser。 */
    if (m_layout_exit_sem) rt_sem_release(m_layout_exit_sem);
}

void EpubReader::start_layout_thread()
{
    if (m_layout_running || !parser || parser->is_layout_done()) return;

    m_layout_stop = 0;
    /* 换字体/重排版瞬间内存可能吃紧，32KB 线程栈偶发创建失败；短暂重试。 */
    for (int attempt = 0; attempt < 4 && !m_layout_thread; attempt++)
    {
        m_layout_thread = rt_thread_create("ly_bg",
                                           layout_thread_entry,
                                           this,
                                           32768,
                                           14,   /* 排版优先级高于封面/后台线程：用户在等下一页 */
                                           10);
        if (!m_layout_thread)
        {
            ulog_w(TAG, "layout thread create failed (attempt %d, heap=%d), retry",
                   attempt + 1, (int)heap_free_size());
            rt_thread_mdelay(120);
        }
    }
    if (m_layout_thread) {
        /* P0-3：创建即视为 running（startup 前置 1），消除
         * “线程尚未运行 → stop 误判已退出” 的启动竞态窗口。 */
        m_layout_running = 1;
        rt_thread_startup(m_layout_thread);
        ulog_i(TAG, "Layout thread created");
    } else {
        m_layout_running = 0;
        ulog_e(TAG, "Failed to create layout thread");
    }
}

void EpubReader::stop_layout_thread()
{
    if (!m_layout_running && m_layout_thread == RT_NULL) return;

    m_layout_stop = 1;

    if (m_layout_exit_sem) {
        /* P0-3：无限等待线程退出信号，绝不超时放弃。
         * 循环取信号并核对 running：可能先消费到上一个已自然结束
         * 线程的迟到 release，此时新线程仍在跑，必须继续等。 */
        for (;;) {
            if (rt_sem_take(m_layout_exit_sem, RT_WAITING_FOREVER) != RT_EOK) break;
            if (!m_layout_running) break;
        }
    } else {
        /* 信号量创建失败的兜底：同样无限等待，绝不超时后继续 */
        while (m_layout_running) {
            rt_thread_delay(rt_tick_from_millisecond(10));
        }
    }

    /* 到这里线程已确认退出（或从未启动），调用方可安全 delete parser */
    m_layout_running = 0;
    m_layout_thread = RT_NULL;
    m_layout_stop = 0;
}

void EpubReader::quiesce_layout()
{
    stop_layout_thread();
    wait_prefetch();   /* 预取线程可能正在读卡：卸载前必须确认退出 */
    epd_font_ft_preheat_stop();
}

/*==========================================================================
 * 核心逻辑
 *========================================================================*/

bool EpubReader::load()
{
  ulog_d(TAG, "Before epub load: %d", heap_free_size());
  if (!epub || epub->get_path() != state.path)
  {
    stop_layout_thread();
    delete epub;
    delete parser;
    parser = nullptr;
    epub = new Epub(state.path);
    /* 返回值语义：true = 可以阅读。旧代码写反了——成功时返回 false 让调用方
     * 丢掉阅读器（白屏），失败时返回 true 继续拿空 zip 解引用（MemFault）。 */
    if (!epub->load())
    {
      ulog_e(TAG, "epub load failed: %s", state.path);
      return false;
    }
    ulog_d(TAG, "After epub load: %d", heap_free_size());
  }
  return true;
}

void EpubReader::parse_and_layout_current_section()
{
  if (!parser)
  {
    stop_layout_thread();

    m_busy_shown = 0;
    m_pending_turn = 0;
    m_layout_done_reported = 0;
    ulog_i(TAG, "Parse and render section %d", state.current_section);
    ulog_d(TAG, "Before read html: %d", heap_free_size());

    rt_tick_t t_ch0 = rt_tick_get_millisecond();
    /* 预取线程可能正在读 epub：先等它结束，再决定用预取结果还是现读 */
    wait_prefetch();
    if (m_next_parser && m_next_section == (int)state.current_section)
    {
      parser = m_next_parser;            /* 下一章已在后台读好、解析好、预热过 */
      m_next_parser = nullptr;
      ulog_i(TAG, "Use prefetched section %d", (int)state.current_section);
    }
    else
    {
      if (m_next_parser) { delete m_next_parser; m_next_parser = nullptr; }
      std::string item = epub->get_spine_item(state.current_section);
      std::string base_path = item.substr(0, item.find_last_of('/') + 1);
      char *html = reinterpret_cast<char *>(epub->get_item_contents(item));
      ulog_d(TAG, "After read html: %d", heap_free_size());
      parser = new RubbishHtmlParser(html, strlen(html), base_path, epub);

      // 启动后台线程扫字填缓存
      epd_font_ft_preheat_async(html);

      epub_mem_free(html);
    }
    ulog_d(TAG, "After parse: %d", heap_free_size());

    // 全屏沉浸时不留底部页码区；否则给页码预留高度（多留 24px 避开底部残影带）
    int reserved_bottom = reading_settings_get_immersive()
                              ? 20
                              : (renderer->get_line_height() + 34);
    renderer->set_margin_bottom(reserved_bottom);

    // 用户字体（尤其是几十 MB 的中文字体）单页排版就要数秒：
    // 只在“内置字体”时同步排第一页保证秒开；用户字体改为后台排版，
    // UI 主循环保持响应，首屏显示“正在排版”。
    m_layout_batch_size = 1;
    if (reading_settings_get_font_index() != 0)
    {
      parser->layout(renderer, epub, -1);   /* 仅初始化 */
      update_page_count();
      start_layout_thread();
      rt_kprintf("[chapter] sec=%d load=async pages=%d\n", (int)state.current_section,
                 (int)state.pages_in_current_section);
    }
    else
    {
      parser->layout(renderer, epub, m_layout_batch_size);
      update_page_count();
    }

    ulog_d(TAG, "After initial layout: %d pages ready, done=%d, heap=%d",
           state.pages_in_current_section,
           parser->is_layout_done() ? 1 : 0,
           heap_free_size());
    rt_kprintf("[chapter] sec=%d load=%lums pages=%d\n", (int)state.current_section,
               (unsigned long)(rt_tick_get_millisecond() - t_ch0),
               (int)state.pages_in_current_section);
  }
}

/* 读到本章最后 5 页时触发一次：后台读出下一章、解析并预热其中用到的字。
 * 这样翻到下一章时不必现读文件，首次显示也不会因为大量新字而卡顿。 */
void EpubReader::maybe_prefetch_next()
{
  if (!parser || !epub || m_next_parser || m_prefetch_running) return;
  if (state.current_section + 1 >= epub->get_spine_items_count()) return;
  if (m_next_section == (int)state.current_section + 1) return;   // 本章已尝试过
  int pages = parser->is_layout_done() ? parser->get_page_count()
                                        : (int)state.pages_in_current_section;
  if (pages < 1 || (int)state.current_page + 5 < pages) return;

  m_next_section = state.current_section + 1;
  m_prefetch_running = 1;
  m_prefetch_thread = rt_thread_create("ch_pre", prefetch_thread_entry, this, 24576, 22, 10);
  if (!m_prefetch_thread)
    m_prefetch_thread = rt_thread_create("ch_pre", prefetch_thread_entry, this, 16384, 22, 10);
  if (m_prefetch_thread)
  {
    rt_thread_startup(m_prefetch_thread);
    ulog_i(TAG, "Prefetch section %d started", m_next_section);
  }
  else
  {
    ulog_w(TAG, "Prefetch thread create failed");
    m_prefetch_running = 0;
  }
}

void EpubReader::prefetch_thread_entry(void *param)
{
  EpubReader *self = (EpubReader *)param;
  self->prefetch_thread_func();
}

void EpubReader::prefetch_thread_func()
{
  RubbishHtmlParser *np = nullptr;
  const int sec = m_next_section;
  if (epub && sec >= 0 && sec < epub->get_spine_items_count())
  {
    std::string item = epub->get_spine_item(sec);
    std::string base_path = item.substr(0, item.find_last_of('/') + 1);
    char *html = reinterpret_cast<char *>(epub->get_item_contents(item));
    if (html)
    {
      np = new RubbishHtmlParser(html, strlen(html), base_path, epub);
      epd_font_ft_preheat_async(html);   /* 提前把下一章的字读进缓存 */
      epub_mem_free(html);
    }
  }
  m_next_parser = np;    /* 失败时为空：章节切换时按常规方式现读 */
  ulog_i(TAG, "Prefetch section %d done (%s)", sec, np ? "ok" : "failed");
  m_prefetch_running = 0;
  /* 退出通知必须是最后一次访问 this 的动作 */
  if (m_prefetch_exit_sem) rt_sem_release(m_prefetch_exit_sem);
}

/* 等预取线程退出（阻塞到确认为止） */
void EpubReader::wait_prefetch()
{
  if (!m_prefetch_running && m_prefetch_thread == RT_NULL) return;
  if (m_prefetch_exit_sem)
  {
    for (;;)
    {
      if (rt_sem_take(m_prefetch_exit_sem, RT_WAITING_FOREVER) != RT_EOK) break;
      if (!m_prefetch_running) break;
    }
  }
  else
  {
    while (m_prefetch_running) rt_thread_delay(rt_tick_from_millisecond(10));
  }
  m_prefetch_running = 0;
  m_prefetch_thread = RT_NULL;
}

void EpubReader::skip_blank_pages()
{
  if (!parser) return;
  int n = parser->get_page_count();
  for (int guard = 0; guard < 64 && state.current_page + 1 < n &&
                      parser->page_is_blank(state.current_page); guard++)
  {
    state.current_page++;
  }
}

void EpubReader::next()
{
  /* 目标页还没排出来时绝不在主线程里等（大字体下一章要排十几秒，等下去会触发
   * 20 秒无响应保护重启，表现为“卡死后回到主页”）。改为记一个“待翻页”，
   * 后台排版把那一页排出来后自动翻过去并重绘。 */
  if (parser && !parser->is_layout_done() &&
      state.current_page + 1 >= state.pages_in_current_section)
  {
    m_pending_turn = 1;
    show_busy_once();
    if (!m_layout_running) start_layout_thread();
    return;
  }

  state.current_page++;
  skip_blank_pages();

  if (state.current_page >= state.pages_in_current_section &&
      (!parser || parser->is_layout_done()))
  {
    /* P1-5：章节上界检查。最后一章末页再 next 时停在末页，
     * 绝不 current_section++ 越界（越界值会被落盘且 get_spine_item 回绕）。 */
    int spine_count = epub ? epub->get_spine_items_count() : 0;
    if (spine_count > 0 && state.current_section + 1 >= spine_count)
    {
      state.current_page = (state.pages_in_current_section > 0)
                               ? (uint16_t)(state.pages_in_current_section - 1)
                               : 0;
      ulog_i(TAG, "already at last section %d, stay on last page", state.current_section);
      return;
    }
    stop_layout_thread();
    state.current_section++;
    state.current_page = 0;
    delete parser;
    parser = nullptr;
  }
}

void EpubReader::prev()
{
  if (state.current_page == 0)
  {
    if (state.current_section > 0)
    {
      stop_layout_thread();
      delete parser;
      parser = nullptr;
      state.current_section--;
      ulog_d(TAG, "Going to previous section %d", state.current_section);

      parse_and_layout_current_section();

      if (!parser->is_layout_done())
      {
        stop_layout_thread();
        parser->layout_continue(0);
        update_page_count();
      }

      if (state.pages_in_current_section == 0)
      {
        state.current_page = 0;
      }
      else
      {
        state.current_page = state.pages_in_current_section - 1;
        /* 章末的空白页不显示：从末页往前找到第一个有内容的页 */
        for (int guard = 0; guard < 64 && state.current_page > 0 &&
                            parser->page_is_blank(state.current_page); guard++)
        {
          state.current_page--;
        }
      }
      return;
    }
    /* P1-6：书首（第 0 章第 0 页）直接返回，
     * 不让 uint16 current_page-- 下溢成 65535 并被 afterTurn 落盘。 */
    return;
  }
  state.current_page--;
  for (int guard = 0; guard < 64 && state.current_page > 0 &&
                      parser && parser->page_is_blank(state.current_page); guard++)
  {
    state.current_page--;
  }
}

void EpubReader::render()
{
  if (!parser)
  {
    parse_and_layout_current_section();
  }

  if (parser->get_page_count() <= 0)
  {
    /* 后台排版尚未产出首页：显示忙碌标记，等排版线程置 ui_request_redraw。 */
    m_waiting_page = 1;
    show_busy_once();
    return;
  }

  /* 换章/开书（用户字体异步排版）时当前页还没排出来（占位空页或页码越界）：
   * 不要渲染并刷新一帧空白或越界提示，跳过本次刷新，
   * 等后台排版产出正文后的 ui_request_redraw 再画。 */
  if (!parser->is_layout_done() && reading_settings_get_font_index() != 0 &&
      (state.current_page >= parser->get_page_count() ||
       parser->page_is_blank(state.current_page)))
  {
    m_waiting_page = 1;
    ui_skip_flush_once = 1;
    if (!m_layout_running) start_layout_thread();
    return;
  }

  if (!parser->is_layout_done() &&
      state.current_page >= parser->get_page_count())
  {
    /* 用户字体：绝不在主线程同步排版（大字体单页要数秒，UI 会冻）。
     * 交给后台线程继续，界面先显示忙碌；排版线程每产出一页会请求重绘。 */
    if (reading_settings_get_font_index() != 0)
    {
      if (!m_layout_running) start_layout_thread();
      show_busy_once();
      return;
    }
    stop_layout_thread();
    renderer->show_busy();
    m_busy_on_screen = 1;
    m_layout_batch_size *= 2;
    if (m_layout_batch_size > 8) m_layout_batch_size = 8;
    parser->layout_continue(m_layout_batch_size);
    update_page_count();
    start_layout_thread();
  }

  if (overlay_active && overlay_target_page < 1)
  {
    overlay_set_target_page(state.current_page + 1);
  }

  /* 进度文件可能来自旧排版（章内页数变少）或异常写入，越界时钳回首页，
   * 否则 render_page 会直接返回，屏幕保持空白。 */
  if (parser)
  {
    int n = parser->get_page_count();
    if (n > 0 && state.current_page >= (uint16_t)n &&
        (parser->is_layout_done() || state.current_page > 60000))
    {
      state.current_page = 0;
    }
  }

  /* 空白页不显示：当前页没有内容时往后找；整章都是空白（如只剩空白的封面章）则直接进下一章 */
  skip_blank_pages();
  if (parser->is_layout_done() && epub && state.current_section + 1 < epub->get_spine_items_count() &&
      parser->page_is_blank(state.current_page))
  {
    ulog_i(TAG, "section %d has no visible content, skip to next", (int)state.current_section);
    stop_layout_thread();
    delete parser;
    parser = nullptr;
    state.current_section++;
    state.current_page = 0;
    m_pending_turn = 0;
    m_layout_done_reported = 0;
    renderer->clear_screen();
    parse_and_layout_current_section();
    update_page_count();
    skip_blank_pages();
    if (parser->get_page_count() <= 0)
    {
      show_busy_once();
      return;
    }
  }

  ulog_d(TAG, "rendering page %d of %d", state.current_page, parser->get_page_count());
  // 字体/字号变更后 margin_bottom 可能还是旧值，导致底部页码被画到屏幕外留下残影；
  // 每次渲染前按当前行高重新同步。
  renderer->set_margin_bottom(reading_settings_get_immersive()
                                  ? 20 : (renderer->get_line_height() + 34));
  // 覆盖层是交互界面：用局刷换响应速度（正文翻页仍按全刷周期走）
  if (overlay_active)
    epd_display_request_partial();
  /* 沙漏画在屏幕中央后，正文必须画在干净的白底上：否则沙漏的像素会留在画面里，
   * 下次刷新显示成一条浅浅的竖痕。 */
  if (m_busy_on_screen)
  {
    renderer->clear_screen();
    m_busy_on_screen = 0;
  }
  parser->render_page(state.current_page, renderer, epub);
  ulog_d(TAG, "rendered page %d of %d", state.current_page, parser->get_page_count());
  ulog_d(TAG, "after render: %d", heap_free_size());
  maybe_prefetch_next();

  // 章节进度（全屏沉浸时不显示页码）
  if (state.pages_in_current_section > 0 && !reading_settings_get_immersive())
  {
    char buf[32];
    rt_snprintf(buf, sizeof(buf), "%d页/%d页", state.current_page + 1, state.pages_in_current_section);
    int page_w = renderer->get_page_width();
    int page_h = renderer->get_page_height();
    int text_w = renderer->get_text_width(buf);
    int text_h = renderer->get_line_height();
    int x = (page_w - text_w) / 2;
    int reserved_bottom = renderer->get_line_height() + 4;
    const int progress_up = 6;
    int y = page_h - text_h - 10 + reserved_bottom - progress_up;
    /* 面板局刷会把 976–995 行复制到屏幕最底部：页码必须整体落在 975 行以上。 */
    if (y + text_h > 972) y = 972 - text_h;
    renderer->draw_text(x, y, buf, false, true);
  }

  // 绘制半屏覆盖操作层
  if (overlay_active)
  {
    render_overlay();
  }

  // render 完成后启动后台线程排剩余页
  start_layout_thread();
}

void EpubReader::set_state_section(uint16_t current_section) {
  ulog_i(TAG, "go to section:%d", current_section);
  stop_layout_thread();
  state.current_section = current_section;
}

void EpubReader::jump_to_page(int p)
{
  int maxp = parser ? (int)parser->get_page_count() : (int)state.pages_in_current_section;
  if (maxp <= 0) maxp = (int)state.pages_in_current_section;
  if (p < 0) p = 0;
  if (maxp > 0 && p >= maxp) p = maxp - 1;
  state.current_page = (uint16_t)p;
  ulog_i(TAG, "jump to page %d/%d", p, maxp);
}

/*==========================================================================
 * 后台排版接口
 *========================================================================*/

bool EpubReader::continue_layout()
{
    if (!parser || parser->is_layout_done()) return false;
    update_page_count();
    return !parser->is_layout_done();
}

bool EpubReader::has_pending_layout()
{
    return parser && !parser->is_layout_done();
}

/*==========================================================================
 * 字体预热
 *========================================================================*/

void EpubReader::preheat(int num_sections)
{
    if (!epub) return;

    int total = epub->get_spine_items_count();
    int start, end;

    if (num_sections < 0) {
        start = 0;
        end = total;
    } else {
        int half = num_sections / 2;
        start = state.current_section - half;
        if (start < 0) start = 0;
        end = start + num_sections;
        if (end > total) end = total;
    }

    ulog_i(TAG, "Preheating font cache: sections %d-%d of %d",
           start, end - 1, total);

    for (int i = start; i < end; i++) {
        std::string item = epub->get_spine_item(i);
        size_t size = 0;
        char *html = reinterpret_cast<char *>(epub->get_item_contents(item, &size));
        if (html && size > 0) {
            epd_font_ft_preheat(html);
            epub_mem_free(html);
        }
    }

    ulog_i(TAG, "Preheat done");
}

/*==========================================================================
 * 页面锚点
 *========================================================================*/

int EpubReader::toc_count()
{
    return epub ? epub->get_toc_items_count() : 0;
}

int EpubReader::toc_level(int index)
{
    return epub ? epub->get_toc_item(index).level : 0;
}

const char *EpubReader::toc_title(int index)
{
    if (!epub || index < 0 || index >= epub->get_toc_items_count()) return "";
    return epub->get_toc_item(index).title.c_str();
}

int EpubReader::toc_spine(int index)
{
    if (!epub || index < 0 || index >= epub->get_toc_items_count()) return -1;
    return epub->get_spine_index_for_toc_index(index);
}

void EpubReader::save_anchor(int &out_block_index, int &out_line_index)
{
    if (!parser) {
        out_block_index = 0;
        out_line_index = 0;
        return;
    }
    PageAnchor anchor = parser->get_page_anchor(state.current_page);
    out_block_index = anchor.block_index;
    out_line_index = anchor.line_index;
    ulog_i(TAG, "Anchor saved: page=%d -> block=%d, line=%d",
           state.current_page, out_block_index, out_line_index);
}

void EpubReader::restore_by_anchor(int block_index, int line_index)
{
    if (!parser) return;

    stop_layout_thread();
    if (!parser->is_layout_done()) {
        parser->layout_continue(0);
        update_page_count();
    }

    PageAnchor anchor;
    anchor.block_index = block_index;
    anchor.line_index = line_index;
    int new_page = parser->find_page_by_anchor(anchor);
    if (new_page >= 0) {
        state.current_page = new_page;
        ulog_i(TAG, "Anchor restored: block=%d, line=%d -> page=%d",
               block_index, line_index, new_page);
    } else {
        ulog_w(TAG, "Anchor not found (block=%d, line=%d), staying at page %d",
               block_index, line_index, state.current_page);
    }
}

/*==========================================================================
 * 覆盖层（12 个按钮：3 + 5 + 4）
 *========================================================================*/

void EpubReader::render_overlay()
{
  int page_w = renderer->get_page_width();
  int page_h = renderer->get_page_height();
  int area_y = (page_h * 2) / 3;
  int area_h = page_h - area_y;

  /* 跳页浮层：白纸面 + 2px 顶边，不用 240（非法灰阶值，面板会量化成 238，
     * 且整片灰会强迫 GC16 全刷）。 */
  renderer->fill_rect(0, area_y, page_w, area_h, 255);
  renderer->fill_rect(0, area_y, page_w, 2, 0);

  // 重建 overlay 按钮命中矩形（新 UI 经 overlay_get_rect 读取）
  overlay_rect_count = 0;
  auto reg_area = [&](int ax, int ay, int aw, int ah) {
    if (overlay_rect_count < 12)
    {
      overlay_rects[overlay_rect_count][0] = ax;
      overlay_rects[overlay_rect_count][1] = ay;
      overlay_rects[overlay_rect_count][2] = aw;
      overlay_rects[overlay_rect_count][3] = ah;
      overlay_rect_count++;
    }
  };

  // 三行布局：3, 5, 4（第三行加了"设置"按钮）
  const int rows = 3;
  const int cols[rows] = {3, 5, 4};
  const int gap_w = 10;

  // 动态计算 row_h 和 gap_h，确保三行按钮自适应填满 overlay 区域
  const int min_gap = 6;
  int avail_for_rows = area_h - (rows + 1) * min_gap;
  int row_h = avail_for_rows / rows;
  if (row_h > 80) row_h = 80;   // 上限，按钮不要太大
  if (row_h < 40) row_h = 40;   // 下限，保证可点击
  int gap_h = (area_h - rows * row_h) / (rows + 1);
  if (gap_h < 2) gap_h = 2;

  int content_h = rows * row_h + (rows + 1) * gap_h;
  int y0 = area_y + (area_h - content_h) / 2;
  if (y0 < area_y + 2) y0 = area_y + 2;

  int index = 0;
  auto fill_label = [&](int idx, char *label, size_t cap) {
    switch (idx)
    {
      case 0: rt_snprintf(label, cap, "<"); break;
      case 1:
      {
        int v = overlay_get_full_refresh_value();
        if (v < 0)
          rt_snprintf(label, cap, "刷新：极速黑白");
        else if (v == 0)
          rt_snprintf(label, cap, "刷新：每次清屏");
        else
          rt_snprintf(label, cap, "刷新：GL16/每%d次清屏", v);
        break;
      }
      case 2: rt_snprintf(label, cap, ">"); break;
      case 3: rt_snprintf(label, cap, "-5"); break;
      case 4: rt_snprintf(label, cap, "-1"); break;
      case 5:
      {
        int total = state.pages_in_current_section;
        if (total <= 0 && parser) total = parser->get_page_count();
        if (total <= 0) total = 1;
        rt_snprintf(label, cap, "%d/%d", overlay_target_page, total);
        break;
      }
      case 6: rt_snprintf(label, cap, "+1"); break;
      case 7: rt_snprintf(label, cap, "+5"); break;
      case 8: rt_snprintf(label, cap, "确认"); break;
      case 9: rt_snprintf(label, cap, "目录"); break;
      case 10: rt_snprintf(label, cap, "书库"); break;
      case 11: rt_snprintf(label, cap, "设置"); break;
      default: label[0] = '\0'; break;
    }
  };
  for (int r = 0; r < rows; ++r)
  {
    int c = cols[r];
    int y = y0 + gap_h + r * (row_h + gap_h);
    // 第1行(3列)采用不等宽布局
    if (r == 0)
    {
      int usable_w = page_w - (c + 1) * gap_w;
      int w0 = (usable_w * 1) / 5;
      int w1 = (usable_w * 3) / 5;
      int w2 = usable_w - w0 - w1;
      int widths[3] = { w0, w1, w2 };
      int cur_x = gap_w;
      for (int i = 0; i < c; ++i)
      {
        int w = widths[i];
        int x = cur_x;
        bool selected = (index == overlay_selected);
        if (selected)
        {
          for (int k = 0; k < 5; ++k)
          {
            renderer->draw_rect(x + k, y + k, w - 2 * k, row_h - 2 * k, 0);
          }
        }
        else
        {
          renderer->draw_rect(x, y, w, row_h, 68);
        }
        reg_area(x, y, w, row_h);

        char label[32];
        fill_label(index, label, sizeof(label));
        int t_w = renderer->get_text_width(label);
        int t_h = renderer->get_line_height();
        int tx = x + (w - t_w) / 2;
        int ty = y + (row_h - t_h) / 2;
        renderer->draw_text(tx, ty, label, false, true);
        index++;
        cur_x = x + w + gap_w;
      }
    }
    else
    {
      // 第2行(5列)和第3行(4列)采用等宽布局
      int usable_w = page_w - (c + 1) * gap_w;
      int btn_w = usable_w / c;
      for (int i = 0; i < c; ++i)
      {
        int x = gap_w + i * (btn_w + gap_w);
        bool selected = (index == overlay_selected);
        if (selected)
        {
          for (int k = 0; k < 5; ++k)
          {
            renderer->draw_rect(x + k, y + k, btn_w - 2 * k, row_h - 2 * k, 0);
          }
        }
        else
        {
          renderer->draw_rect(x, y, btn_w, row_h, 68);
        }
        reg_area(x, y, btn_w, row_h);

        char label[32];
        fill_label(index, label, sizeof(label));
        int t_w = renderer->get_text_width(label);
        int t_h = renderer->get_line_height();
        int tx = x + (btn_w - t_w) / 2;
        int ty = y + (row_h - t_h) / 2;
        renderer->draw_text(tx, ty, label, false, true);
        index++;
      }
    }
  }
}

int EpubReader::overlay_get_rect(int index, int &x, int &y, int &w, int &h) const
{
  if (index < 0 || index >= overlay_rect_count) return 0;
  x = overlay_rects[index][0];
  y = overlay_rects[index][1];
  w = overlay_rects[index][2];
  h = overlay_rects[index][3];
  return 1;
}

void EpubReader::overlay_move_left()
{
  if (!overlay_active) return;
  overlay_selected = (overlay_selected - 1 + 12) % 12;
}

void EpubReader::overlay_move_right()
{
  if (!overlay_active) return;
  overlay_selected = (overlay_selected + 1) % 12;
}

void EpubReader::jump_pages(int delta)
{
  if (delta == 0) return;
  if (!parser)
  {
    parse_and_layout_current_section();
  }
  int spine_count = epub ? epub->get_spine_items_count() : 0;
  if (spine_count <= 0) return;

  auto at_book_start = [&]() -> bool
  {
    return state.current_section == 0 && state.current_page == 0;
  };
  auto at_book_end = [&]() -> bool
  {
    if (!parser) return false;
    return (state.current_section == spine_count - 1) && (state.current_page >= state.pages_in_current_section - 1);
  };
  if (delta > 0)
  {
    for (int i = 0; i < delta; ++i)
    {
      if (at_book_end()) break;
      next();
      if (!parser)
      {
        parse_and_layout_current_section();
      }
    }
  }
  else
  {
    for (int i = 0; i < -delta; ++i)
    {
      if (at_book_start()) break;
      prev();
      if (!parser)
      {
        parse_and_layout_current_section();
      }
    }
  }
}

void EpubReader::overlay_cycle_full_refresh()
{
  screen_cycle_full_refresh_period(true);
}

int EpubReader::overlay_get_full_refresh_value() const
{
  return screen_get_full_refresh_period();
}

void EpubReader::overlay_set_target_page(int p)
{
  if (p < 1) p = 1;
  int maxp = state.pages_in_current_section;
  if (maxp <= 0 && parser)
  {
    maxp = parser->get_page_count();
  }
  if (maxp <= 0) maxp = 1;
  if (p > maxp) p = maxp;
  overlay_target_page = p;
}

void EpubReader::overlay_adjust_target_page(int d)
{
  int p = overlay_target_page + d;
  overlay_set_target_page(p);
}