#pragma once

#include <rtthread.h>
#include "boards/controls/Actions.h"

class Renderer;
class TouchControls;
class UiPage;
class UiApp;

// 刷屏方式建议：整屏刷新或局刷。局刷矩形由页面通过 getPartialRect 提供。
enum class UiRefreshMode
{
  FULL,
  PARTIAL
};

// handleEvent 返回值：
// IGNORED - 页面不关心该动作，UiApp::handleAction 返回 false
// HANDLED - 已处理，UiApp 自动标脏并重绘
// POP     - 已处理，并请求关闭当前页面（出栈在回调返回后执行，避免删除正在执行的对象）
enum class UiEventResult
{
  IGNORED,
  HANDLED,
  POP
};

// 页面基类。页面对象由 UiApp 所有（push 后负责 delete）。
// 非 overlay 页面需要在 draw 里自己清屏/铺底；overlay 页面只画面板。
class UiPage
{
public:
  virtual ~UiPage() {}
  virtual const char *name() const { return "page"; }
  virtual void enter(UiApp &app) { (void)app; }
  virtual void leave(UiApp &app) { (void)app; }
  virtual void draw(UiApp &app, Renderer *renderer) = 0;
  virtual UiEventResult handleEvent(UiApp &app, UIAction action) = 0;
  virtual bool isOverlay() const { return false; }
  virtual UiRefreshMode preferredRefresh() const { return UiRefreshMode::FULL; }
  virtual void getPartialRect(int &x, int &y, int &width, int &height) const
  {
    x = 0;
    y = 0;
    width = 0;
    height = 0;
  }
  // UiApp 完成一次刷屏后回调（例如清掉局刷标记）
  virtual void onRefreshDone() {}
};

// 页面栈/状态管理器。单线程使用，应在主循环任务中调用。
class UiApp
{
public:
  static const int MAX_PAGE_DEPTH = 6;
  // 与现有 main.cpp 的页边距保持一致，顶部 35px 留给状态栏
  static const int STD_MARGIN_TOP = 35;
  static const int STD_MARGIN_LEFT = 10;
  static const int STD_MARGIN_RIGHT = 10;
  static const int STD_MARGIN_BOTTOM = 0;

  explicit UiApp(Renderer *renderer);
  ~UiApp();

  UiApp(const UiApp &) = delete;
  UiApp &operator=(const UiApp &) = delete;

  Renderer *renderer() const { return m_renderer; }
  void setTouchControls(TouchControls *controls) { m_touch_controls = controls; }

  // 页面必须以 new 创建，所有权交给 UiApp
  bool push(UiPage *page);
  // 出栈并 delete 页面；根页面常驻，不会被 pop
  bool pop();
  void popToRoot();
  UiPage *top() const { return m_depth > 0 ? m_stack[m_depth - 1] : nullptr; }
  UiPage *at(int index) const;
  int depth() const { return m_depth; }

  // 延迟出栈：可在页面回调里安全调用。requestBack 等价于 requestPop(1)。
  void requestBack() { requestPop(1); }
  void requestPop(int levels);

  void markDirty() { m_dirty = true; }
  bool isDirty() const { return m_dirty; }

  // 分发一个 UIAction。电池/电源等 MSG_* 全局消息返回 false，仍由集成层处理。
  bool handleAction(UIAction action);
  // 处理延迟出栈、重绘页面栈并按需刷屏。flush=false 时只重绘不刷屏。
  void tick(bool flush = true);

  // 恢复默认页边距（35/10/10/0）
  void resetMargins();

  // 从 ui_queue 取一条消息；与旧 main.cpp 的 rt_mq_recv 用法一致
  static bool pollAction(rt_mq_t queue, UIAction &out, int timeout_ms);

private:
  void applyPendingPops();

  Renderer *m_renderer;
  TouchControls *m_touch_controls;
  UiPage *m_stack[MAX_PAGE_DEPTH];
  int m_depth;
  int m_pending_pops;
  bool m_dirty;
};
