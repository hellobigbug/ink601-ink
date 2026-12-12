#pragma once
#include "ui_app.h"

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
