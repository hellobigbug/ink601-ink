#pragma once

class Epub;
class Renderer;
class RubbishHtmlParser;

#include "./State.h"
#include <rtthread.h>
#include <RubbishHtmlParser/RubbishHtmlParser.h>

class EpubReader
{
private:
  EpubListItem &state;
  Epub *epub = nullptr;
  Renderer *renderer = nullptr;
  RubbishHtmlParser *parser = nullptr;
  int m_layout_batch_size = 1;
  int m_busy_shown = 0;   /* 忙碌标记每章只画一次，避免重复刷屏 */
  int m_busy_on_screen = 0;   /* 沙漏已画进帧缓冲：下次画正文前要先清屏 */
  int m_waiting_page = 0;     /* 当前页还没排出来（换章占位/忙碌中），排出来需要重绘 */
  volatile int m_pending_turn = 0;   /* 目标页还没排出来：排出来后自动翻过去 */
  int m_layout_done_reported = 0;    /* 排版完成只通知一次重绘 */

  // --- 后台排版线程 ---
  rt_thread_t  m_layout_thread = RT_NULL;
  volatile int m_layout_stop = 0;
  volatile int m_layout_running = 0;
  // P0-3：线程退出完成量。线程退出前 release 一次；stop 无限等待，
  // 绝不在线程未确认退出时允许调用方 delete parser。
  rt_sem_t     m_layout_exit_sem = RT_NULL;

  static void layout_thread_entry(void *param);
  void        layout_thread_func();

  // --- 下一章预取：读到本章最后 5 页时，后台把下一章读出、解析并预热用到的字 ---
  RubbishHtmlParser *m_next_parser = nullptr;
  int m_next_section = -1;          // 已尝试预取的章节号（失败也不反复重试）
  rt_thread_t  m_prefetch_thread = RT_NULL;
  volatile int m_prefetch_running = 0;
  rt_sem_t     m_prefetch_exit_sem = RT_NULL;
  static void prefetch_thread_entry(void *param);
  void prefetch_thread_func();
  void maybe_prefetch_next();
  void wait_prefetch();
  void        stop_layout_thread();
  void        start_layout_thread();
public:
  void        show_busy_once();
  bool        current_page_has_image();
  bool        pages_known() { return parser && parser->is_layout_done(); }
  int         total_pages() { return (int)state.pages_in_current_section; }
private:

  // 阅读页半屏覆盖操作层状态
  bool overlay_active = false;
  int overlay_selected = 0; // 0..11，共12个
  int overlay_jump_acc = 0; // 覆盖层累积跳页值（可为负）
  // 覆盖层目标页（当前章节内的页，1-based）
  int overlay_target_page = 1;
  // 覆盖层中心属性模式：保留枚举，但整机无按键，中心固定为全刷周期（不再提供触控开关）
  enum OverlayCenterMode { CENTER_TOUCH = 0, CENTER_FULL_REFRESH = 1 };
  OverlayCenterMode overlay_center_mode = CENTER_FULL_REFRESH;
  // 触控开关当前状态（由上层同步）
  bool overlay_touch_enabled = false;
  // 全刷周期索引：0->5, 1->10, 2->20, 3->每次(0)
  int overlay_fr_idx = 0;
  // 覆盖层 12 个按钮的命中矩形（render_overlay 时重建）：x,y,w,h
  // 新 UI 通过 overlay_get_rect() 读取并注册到 UiControls，不再依赖全局区域表
  int overlay_rects[12][4] = {};
  int overlay_rect_count = 0;

  void parse_and_layout_current_section();
  void skip_blank_pages();      /* 越过没有可见内容的页（如只剩空白的封面页） */
  void update_page_count();
  void render_overlay();

public:
  EpubReader(EpubListItem &state, Renderer *renderer) : state(state), renderer(renderer)
  {
    m_layout_exit_sem = rt_sem_create("ly_exit", 0, RT_IPC_FLAG_PRIO);
    m_prefetch_exit_sem = rt_sem_create("pf_exit", 0, RT_IPC_FLAG_PRIO);
  }
  ~EpubReader();
  bool load();
  void next();
  void prev();
  void jump_pages(int delta);
  void render();
  void set_state_section(uint16_t current_section);
  void jump_to_page(int p);
  void preheat(int num_sections = 1);

  // P0-3/P0-4：可靠停排版线程 + 字体预热线程，阻塞到确认退出。
  // 供 USB 卸载前、设置/工具栏改字体前调用；返回后可安全 delete parser / dfs_unmount。
  void quiesce_layout();

  // 后台排版（主循环空闲时调用）
  bool continue_layout();
  bool has_pending_layout();

  // 保存当前阅读位置的锚点（进入设置前调用）
  void save_anchor(int &out_block_index, int &out_line_index);

  // 目录（来自 EPUB NCX/TOC）：条目名 + 对应 spine 章节号
  int toc_count();
  const char *toc_title(int index);
  int toc_level(int index);
  int toc_spine(int index);

  // 字体/排版变更后，根据锚点重新定位页码（排完全部后调用）
  void restore_by_anchor(int block_index, int line_index);

  // 覆盖层控制
  void start_overlay() { overlay_active = true; overlay_selected = 0; overlay_jump_acc = 0; overlay_target_page = state.current_page + 1; overlay_center_mode = CENTER_FULL_REFRESH; }
  void stop_overlay() { overlay_active = false; }
  bool is_overlay_active() const { return overlay_active; }
  void overlay_move_left();
  void overlay_move_right();
  int get_overlay_selected() const { return overlay_selected; }
  // 覆盖层跳页累积控制
  void overlay_reset_jump() { overlay_jump_acc = 0; }
  int overlay_get_jump() const { return overlay_jump_acc; }
  // 覆盖层目标页控制
  void overlay_set_target_page(int p);
  void overlay_adjust_target_page(int d);
  int overlay_get_target_page() const { return overlay_target_page; }
  // 覆盖层中心属性控制
  void overlay_set_center_mode_touch() { overlay_center_mode = CENTER_TOUCH; }
  void overlay_set_center_mode_full_refresh() { overlay_center_mode = CENTER_FULL_REFRESH; }
  bool overlay_is_center_touch() const { return overlay_center_mode == CENTER_TOUCH; }
  void overlay_set_touch_enabled(bool en) { overlay_touch_enabled = en; }
  bool overlay_get_touch_enabled() const { return overlay_touch_enabled; }
  void overlay_cycle_full_refresh();
  int overlay_get_full_refresh_value() const;
  // 读取覆盖层第 index 个按钮的命中矩形（渲染坐标系）；有效返回 1
  int overlay_get_rect(int index, int &x, int &y, int &w, int &h) const;
};