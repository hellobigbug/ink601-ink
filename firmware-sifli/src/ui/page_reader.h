#pragma once

#include <stdint.h>
#include "ui_app.h"

class ReaderSession;

/* 阅读页顶部浮动栏（随阅读设置浮层出现；正常阅读时全屏不显示）。
 * 返回 / 当前章节名 / 书签 · 目录，控件 id 由该函数登记。 */
class PageReader;
enum
{
  /* 阅读页九宫格翻页/菜单控件 id（主循环忙时预排队分类要用） */
  UI_READER_ID_PREV = 301,
  UI_READER_ID_NEXT = 302,
  UI_READER_ID_MENU = 303,
  UI_TOP_ID_BACK = 305,
  UI_TOP_ID_BOOKMARK = 306,
  UI_TOP_ID_TOC = 307,
};
void ui_draw_reader_top_bar(Renderer *r, PageReader *page);

// 全屏阅读页：驱动 book2 阅读会话，负责翻页、工具栏、阅读统计与进度落盘。
class PageReader : public UiPage
{
public:
  explicit PageReader(int index);
  ~PageReader() override;

  const char *name() const override { return "reader"; }
  bool opaque() const override { return true; }
  bool paperPage() const override { return true; }
  /* 当前页有插图：不要走极速黑白，否则整幅图被量化成两级后补不回来。 */
  bool grayContent() const override;
  int fontBold() const override;
  int uiFontSize() const override;   /* 阅读页使用用户字号，UI 页恢复 28 */
  float uiLineSpacing() const override;
  void onStorageExit() override;
  void enter(UiApp &app) override;
  void leave(UiApp &app) override;
  void resume(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  /* 切换前请求一次清洁灰阶差分，让阅读设置面板挂新内容时把旧内容盖干净（不整屏白闪）。 */
  void requestCleanRefresh() { ui_refresh_request(UI_REFRESH_GL16_CLEAN); }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  UiEventResult onKey(UiApp &app, UIAction key) override;
  void onIdle(UiApp &app) override;

  int bookIndex() const { return m_index; }
  // 目录/书签/统计（由工具栏浮层使用）
  int tocCount();
  int chapterCount() const;   /* 全书章节数（按页数跳转用） */
  const char *tocTitle(int index);
  int tocSpine(int index);
  int tocLevel(int index);
  int currentSection() const;
  int currentPage() const;
  int pagesInSection() const;
  bool chapterIsWindowed() const;
  /* 当前页在整章内的正文偏移；书签与进度必须用它，页码在大章节里会重复。 */
  unsigned int chapterOffset() const;
  /* 全书进度千分比（0..1000），按内容位置估算。 */
  int bookProgressPermille() const;
  /* 跳到全书某个千分比位置（按内容位置，不依赖目录）。 */
  bool seekToBookPermille(int permille);
  const char *bookTitle() const;
  void jumpToSection(int section);
  void jumpToToc(int index);
  /* permille：没有正文偏移的旧书签按全书进度千分比回跳。 */
  void jumpToBookmark(int section, int page, unsigned int offset = 0, int permille = 0);
  int sessionMinutes() const;
  int pagesTurned() const;
  // 内联设置改动后重建当前章排版，并恢复到同一正文位置。
  void rebuildWithAnchor();
  void quiesceLayout();
  void startJumpOverlay();
  // 工具栏：翻页 / 跳到本章第 page 页（0 起）
  void toolbarTurn(int delta);
  void toolbarJump(int page);
  /* 从当前位置往前 / 往后翻 n 页：本章够翻就在本章内翻，不够时按本章页数折算成跨章。 */
  void jumpPages(int delta);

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
  /* 快翻（量化黑白 10 帧）后等待停顿再补一次 GL16 灰阶；0=无需补 */
  rt_tick_t m_settle_at = 0;
  /* 字体 / 排版等阅读设置改动会触发重排；新页面第一次落地后强制一次全刷。 */
  bool m_full_after_layout = false;
  /* 打开书籍：正文首帧必须做一次全刷（白场全刷），并抑制打开时水波纹错相揭示。 */
  bool m_full_after_open = false;
  /* 当前章重排进行中：本帧不画旧正文，也不把旧正文刷上屏（避免半页/旧页先闪）。 */
  bool m_layout_pending_frame = false;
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
