#pragma once
#include "ui_app.h"
#include <vector>

class PageReader;

// 阅读工具页：目录 / 书签 / 阅读统计（均为全屏白页，返回阅读页）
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

private:
  PageReader *m_reader;
  int m_page = 0;
  bool m_init = false;
  int m_hit = -1;               /* 当前阅读位置对应的目录条目 */
  int m_expanded = -1;          /* 当前展开的卷（目录条目号） */
  int m_pct = 0;                /* 百分比跳转滑块 */
  std::vector<int> m_visible;   /* 当前显示的条目号（卷 + 展开卷里的章） */
  void rebuild();
  int currentTocIndex();
  void jumpToc(int index);
};

class BookmarksPage : public UiPage
{
public:
  explicit BookmarksPage(PageReader *reader) : m_reader(reader) {}
  const char *name() const override { return "bookmarks"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  void rebuild();
  PageReader *m_reader;
  int m_map[32];
  int m_count = 0;
  int m_page = 0;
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
