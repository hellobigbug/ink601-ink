#pragma once

#include "ui_app.h"

class PageReader;

// 阅读设置 v2（全局主题版）：中键/长按直接打开药丸一级目录（排版 / 翻页 / 显示 / 更多），
// 收起态只显示底栏，点哪个就向上展开哪个面板；不再显示旧版底部五按钮工具栏。
// 四个分页：字体（字号/阅读字体/字重/抗锯齿/笔画微调）、排版（行距/段距/缩进/边距/边距模式/原书样式/阅读线）、
// 显示（书内图片/全屏沉浸）、翻页（翻页效果/全刷间隔/自动翻页/翻页间隔/手势/手势示例图）。
// VIEW_SIZE_OPTIONS：字号二级选项（七档分段 + 预览 + 取消 / 确定）。
class ReaderToolbarPage : public UiPage
{
public:
  explicit ReaderToolbarPage(PageReader *readerPage);
  const char *name() const override { return "reader_toolbar"; }
  bool opaque() const override { return false; }
  /* 浮层整屏重绘：保持 fast_page=true 才会落到 ui_refresh 的清洁灰阶差分分支
   * （白底 / 黑字对角维护）；改成 false 会掉进普通 GL16 或驱动自选，残影更重。 */
  bool fastRefresh() const override { return true; }
  int fontBold() const override;
  int uiFontSize() const override;
  float uiLineSpacing() const override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onIdle(UiApp &app) override;

private:
  enum View
  {
    VIEW_SETTINGS = 0,
    VIEW_SIZE_OPTIONS = 1,
  };

  void drawSettings(Renderer *r);
  void drawSizeOptions(Renderer *r);
  void drawSettingsTabFont(Renderer *r, int top);
  void drawSettingsTabLayout(Renderer *r, int top);
  void drawSettingsTabDisplay(Renderer *r, int top);
  void drawSettingsTabTurn(Renderer *r, int top);
  void finishSettings(UiApp &app);
  void handleBack(UiApp &app);
  void openFontPicker(UiApp &app);
  void openWipePicker(UiApp &app);
  void openReadingLinePicker(UiApp &app);
  bool currentPageBookmarked() const;
  const char *currentBookPath() const;
  void stepSpacing(int dir);
  void stepPara(int dir);
  void stepIndent(int dir);
  void stepMarginPair(int dir);

  PageReader *m_page;
  int m_view = VIEW_SETTINGS;
  int m_tab = 3;       // 0 字体 1 排版 2 显示 3 翻页（实验版默认展开翻页）
  int m_size_pick = 36; // 字号二级选项里的临时选择
};

// 阅读页顶部浮动栏「书签」打开的书签面板：本页书签操作 + 当前书全部书签列表。
// 非不透明浮层：上面保留阅读页（顶部浮动栏等），下方白色圆角卡片落到屏幕底。
class BookmarkPanelPage : public UiPage
{
public:
  explicit BookmarkPanelPage(PageReader *reader) : m_reader(reader) {}
  const char *name() const override { return "bookmark_panel"; }
  bool opaque() const override { return false; }
  bool fastRefresh() const override { return true; }
  int fontBold() const override;
  int uiFontSize() const override;
  float uiLineSpacing() const override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onIdle(UiApp &app) override;

private:
  void buildList();
  const char *bookPath() const;

  PageReader *m_reader;
  int m_map[32];
  int m_count = 0;
  int m_page = 0;
};

// 手势示例图页：按屏幕真实比例 758×1024 画矩形，虚线划分点击区域（从翻页面板的「手势示例图」进入）。
class GridGuidePage : public UiPage
{
public:
  const char *name() const override { return "grid_guide"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
};