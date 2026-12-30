#pragma once

#include "ui_app.h"

class PageReader;

// 阅读设置唯一设置面：阅读中以浮层工具栏打开，系统设置「显示与刷新→阅读设置」
// 以整页形态打开（full_page=true，顶部加标题/返回），两者共用同一套四 tab
// 绘制与处理函数、同一份状态，改动即时生效（无取消/确定、无预览确认）。
// 四个分页：字体（字号/阅读字体/字重）、排版（排版预设/行距/边距/高级排版）、
// 显示（刷新预设/书内图片/全屏沉浸/原书样式/阅读线）、
// 翻页（刷新预设/自动翻页/翻页间隔/手势/手势示例图/阅读统计）。
// 专家项（笔画微调/字缘浓淡/抗锯齿/标题对齐/缩进微调/字间距/段距/段首缩进/
// 边距模式/四边距独立）收在排版 tab 的「高级排版」子视图。
// VIEW_SIZE_OPTIONS：字号二级选项（七档分段 + 预览，即点即生效）。
class ReaderToolbarPage : public UiPage
{
public:
  // readerPage 可为 nullptr（整页形态）；initial_tab < 0 时恢复上次停留的 tab。
  explicit ReaderToolbarPage(PageReader *readerPage, bool full_page = false,
                             int initial_tab = -1);
  const char *name() const override { return m_full_page ? "reading-settings" : "reader_toolbar"; }
  bool opaque() const override { return m_full_page; }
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
  void drawAdvancedTypeset(Renderer *r, int top);
  int settingsRowCount(int tab) const;
  void finishSettings(UiApp &app);
  void handleBack(UiApp &app);
  void openFontPicker(UiApp &app);
  void openReadingLinePicker(UiApp &app);
  bool currentPageBookmarked() const;
  const char *currentBookPath() const;
  void stepSpacing(int dir);
  void stepPara(int dir);
  void stepIndent(int dir);
  void stepMarginPair(int dir);

  PageReader *m_page;
  bool m_full_page = false;
  bool m_advanced = false;  // 排版 tab 的「高级排版」子视图展开中
  int m_adv_page = 0;       // 高级排版分页段（0/1，13 行 × 80 两段式）
  int m_view = VIEW_SETTINGS;
  int m_tab = 3;       // 0 字体 1 排版 2 显示 3 翻页（构造时恢复上次停留的 tab，首次为翻页）
  int m_size_pick = 36; // 字号二级选项里的当前选择（即点即生效）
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
  void leave(UiApp &app) override;
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;
  void onIdle(UiApp &app) override;
  void onPoll(UiApp &app) override;

private:
  void buildList();
  const char *bookPath() const;

  PageReader *m_reader;
  int m_map[32];
  int m_count = 0;
  int m_page = 0;
  bool m_undo_shown = false;   /* 撤销条在屏上，过期时靠 onPoll 撤下 */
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