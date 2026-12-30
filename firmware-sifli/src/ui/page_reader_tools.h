#pragma once
#include "ui_app.h"
#include <vector>

class PageReader;

// 全页目录（阅读菜单右上角的“目录”）：左边是卷，右边一张卡片通到底，
// 卡片右侧是整屏翻页（上一页 / 下一页）。
// 兼容三种目录结构：两层（卷 > 章）、只有章（左栏自动按每 100 章分段）、三层及以上（点开一层，下层缩进显示）。
class TocPage : public UiPage
{
public:
  explicit TocPage(PageReader *reader) : m_reader(reader) {}
  const char *name() const override { return "toc"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onDragEnd(UiApp &app, int id, int x, int y) override;
  bool redrawOnDrag() const override { return false; }

private:
  void analyze();            /* 判断目录结构，找出左栏的各项 */
  void buildRight();         /* 生成右栏当前列出的条目 */
  void locateCurrent();      /* 打开时定位到当前章节所在的卷和位置 */
  bool showEntry(int entry); /* 把某个条目滚到右栏可见的位置 */
  /* 选中某个条目：左栏的卷自动跟过去，右栏滚到它。at_top=true 时把它放在右栏第一行。 */
  void selectEntry(int entry, bool at_top = false);

  PageReader *m_reader;
  bool m_init = false;
  bool m_flat = false;       /* 只有章、没有下层 */
  int m_top = 0;             /* 最上层的层级号 */
  std::vector<int> m_left;   /* 左栏各项：有条目对应的用条目号；只有章时前 100 章一段用 -1 - 段号 */
  int m_vol = 0;             /* 左栏选中的项 */
  int m_vol_scroll = 0;      /* 左栏滚动 */
  int m_expanded = -1;       /* 右栏里展开的条目（三层及以上） */
  std::vector<int> m_right;  /* 右栏当前列出的条目号 */
  int m_scroll = 0;          /* 右栏第一行对应 m_right 的下标 */
};

class BookmarksPage : public UiPage
{
public:
  explicit BookmarksPage(PageReader *reader) : m_reader(reader) {}
  const char *name() const override { return "bookmarks"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void leave(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onPoll(UiApp &app) override;

private:
  void rebuild();
  PageReader *m_reader;
  int m_map[32];
  int m_count = 0;
  int m_page = 0;
  bool m_undo_shown = false;   /* 撤销条在屏上，过期时靠 onPoll 撤下 */
};

// 书籍信息：阅读菜单“更多”里的入口，全屏白页
class BookInfoPage : public UiPage
{
public:
  explicit BookInfoPage(PageReader *reader) : m_reader(reader) {}
  const char *name() const override { return "book-info"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  PageReader *m_reader;
};

class ReaderStatsPage : public UiPage
{
public:
  explicit ReaderStatsPage(PageReader *reader) : m_reader(reader) {}
  const char *name() const override { return "reader-stats"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;

private:
  PageReader *m_reader;
};
