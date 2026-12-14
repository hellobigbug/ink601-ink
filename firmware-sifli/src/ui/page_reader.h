#pragma once

#include <stdint.h>
#include "ui_app.h"

class EpubReader;

// 全屏阅读页：包装现有 EpubReader，负责翻页命中、状态栏、工具栏浮层与进度落盘。
class PageReader : public UiPage
{
public:
  explicit PageReader(int index);
  ~PageReader() override;

  const char *name() const override { return "reader"; }
  bool opaque() const override { return true; }
  int fontBold() const override;
  int uiFontSize() const override;   /* 阅读页使用用户字号，UI 页恢复 28 */
  float uiLineSpacing() const override;
  void onStorageExit() override;   /* New-4：PC 删书后失效阅读器 */
  void enter(UiApp &app) override;
  void leave(UiApp &app) override;
  void resume(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  UiEventResult onKey(UiApp &app, UIAction key) override;

  int bookIndex() const { return m_index; }
  // 目录/书签/统计（由工具栏浮层使用）
  int tocCount();
  const char *tocTitle(int index);
  int tocSpine(int index);
  int currentSection() const;
  int currentPage() const;
  int bookProgressPct() const;
  const char *bookTitle() const;
  void jumpToSection(int section);
  void jumpToBookmark(int section, int page);
  int sessionMinutes() const;
  int pagesTurned() const;
  // 内联设置改动后按锚点重建排版（保持阅读位置）
  void rebuildWithAnchor();
  // P0-2：改字体/字号/字重前先可靠停排版线程（阻塞到确认退出）
  void quiesceLayout();
  // 呼出旧版跳页覆盖层
  void startJumpOverlay();
  // 工具栏：翻页 / 跳到本章第 page 页（0 起）
  void toolbarTurn(int delta);
  void toolbarJump(int page);
  int pagesInSection() const;
  int tocLevel(int index);   // 目录条目的层级：0 = 卷（或无层级的一级条目）

private:
  void applyReaderMargins();   /* 排版/显示前统一设置阅读页边距 */
  void openReader(uint16_t section);
  void afterTurn();
  void handleOverlay(UiApp &app, int button);

  int m_index;
  EpubReader *m_reader;
  bool m_need_clear;
  bool m_restore_anchor;
  int m_anchor_block;
  int m_anchor_line;
  // P2-2：进度落盘 debounce 快照（仅书号/章节/页号变化才写 progress.cfg）
  bool m_sv_valid;
  int m_sv_idx;
  uint16_t m_sv_sec;
  uint16_t m_sv_page;
  // 本次阅读统计
  rt_tick_t m_session_start = 0;
  int m_turns = 0;
  uint16_t m_turn_sec = 0;
  uint16_t m_turn_page = 0;
  /* 换章后待定是否做一次隐形全刷：等排版完成知道总页数，
   * >15 页才清一次，短章节不强行全刷。 */
  bool m_chapter_clean_pending = false;
};

// 供主循环判断 SD 卡是否可休眠 / 休眠前落盘
EpubReader *ui_reader_active(void);
bool ui_reader_pending_layout(void);
void ui_reader_persist(void);
// P0-4：USB 卸载前强制停排版/预热线程并确认退出（无活动阅读页时为空操作）
void ui_reader_quiesce(void);
