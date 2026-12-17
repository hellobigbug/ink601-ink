#pragma once

#include <stdint.h>
#include "ui_app.h"

class ReaderSession;

// 全屏阅读页：驱动 book2 阅读会话，负责翻页、工具栏、阅读统计与进度落盘。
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
  void onStorageExit() override;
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
  int tocLevel(int index);
  int currentSection() const;
  int currentPage() const;
  int pagesInSection() const;
  bool chapterIsWindowed() const;
  /* 当前页在整章内的正文偏移；书签与进度必须用它，页码在大章节里会重复。 */
  unsigned int chapterOffset() const;
  int bookProgressPct() const;
  const char *bookTitle() const;
  void jumpToSection(int section);
  void jumpToToc(int index);
  void jumpToBookmark(int section, int page, unsigned int offset = 0);
  int sessionMinutes() const;
  int pagesTurned() const;
  // 内联设置改动后重建当前章排版，并恢复到同一正文位置。
  void rebuildWithAnchor();
  void quiesceLayout();
  void startJumpOverlay();
  // 工具栏：翻页 / 跳到本章第 page 页（0 起）
  void toolbarTurn(int delta);
  void toolbarJump(int page);

private:
  void applyReaderMargins();
  void openReader(int section, int page);
  void openReaderAtOffset(int section, unsigned int offset);
  void syncStateFromReader();
  void afterTurn();
  void syncWipeCompletion(Renderer *renderer);
  void turnOne(UiApp &app, int direction);

  int m_index;
  ReaderSession *m_reader;
  // P2-2：进度落盘 debounce 快照（仅书号/章节/页号变化才写 progress.cfg）
  bool m_sv_valid;
  int m_sv_idx;
  uint16_t m_sv_sec;
  uint16_t m_sv_page;
  uint32_t m_sv_offset;
  // 本次阅读统计
  rt_tick_t m_session_start = 0;
  int m_turns = 0;
  int m_wipe_turns = 0;          // 自上次水波纹清屏后的翻页数
  int m_wipe_interval_seen = -1;
  bool m_wipe_due = false;
  uint32_t m_wipe_completed_seen = 0;
  uint16_t m_turn_sec = 0;
  uint16_t m_turn_page = 0;
  uint32_t m_turn_offset = 0;
};

// 供主循环判断 SD 卡是否可休眠 / 休眠前落盘
bool ui_reader_active(void);
bool ui_reader_pending_layout(void);
/* 空闲时推进“下一页预绘”（分段画每行，不推屏）；由主循环在等待输入超时后调用。 */
void ui_reader_prefetch_idle(int max_ms);
bool ui_reader_prefetch_active(void);
void ui_reader_persist(void);
/* U 盘模式与深度休眠前：落盘并释放全部文件句柄。 */
void ui_reader_quiesce(void);
