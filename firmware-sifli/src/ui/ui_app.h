#pragma once

#include <rtthread.h>

#include "ui_core.h"
#include "boards/controls/Actions.h"

class Renderer;
class TouchControls;

enum class UiEventResult
{
  IGNORED,
  HANDLED,
  POP
};

class UiApp;

class UiPage
{
public:
  virtual ~UiPage() {}
  virtual const char *name() const { return "page"; }
  virtual void enter(UiApp &app) { (void)app; }
  virtual void leave(UiApp &app) { (void)app; }
  // 上层页面出栈、本页重新成为栈顶时调用
  virtual void resume(UiApp &app) { (void)app; }
  virtual void draw(UiApp &app, Renderer *renderer) = 0;
  // 全屏不透明页：重绘时可跳过它下面的页面
  virtual bool opaque() const { return false; }
  // 快速局刷页（纯黑白 UI）：tick 时用 12 帧快速波形，切换更跟手
  virtual bool fastRefresh() const { return false; }
  // 页面字重（FreeType bold 级 0-2）：UI 默认偏黑，阅读页随用户设置
  virtual int fontBold() const { return 2; }
  // 页面 UI 字号（像素）：UI 固定 22，阅读页返回用户字号（避免全局字号互相污染）
  virtual int uiFontSize() const { return 22; }
  // 页面行距倍数：UI 固定 1.0，阅读页返回用户行距。否则阅读页调大行距后返回 UI，
  // 底栏/列表按被放大的行高排布，胶囊会被撑到贴线、贴屏幕下沿。
  virtual float uiLineSpacing() const { return 1.0f; }
  // 控件命中（控件表由页面在 draw 中注册）
  virtual UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)app; (void)id; (void)gesture; (void)x; (void)y;
    return UiEventResult::IGNORED;
  }
  // 未被控件命中的手势（滑动/空白区点击等）
  virtual UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app; (void)input;
    return UiEventResult::IGNORED;
  }
  // USB 存储模式退出（文件系统重挂载）后刷新缓存
  virtual void onStorageExit() {}
  // 实体按键（翻页键 UP/DOWN、确认 SELECT）
  virtual UiEventResult onKey(UiApp &app, UIAction key)
  {
    (void)app; (void)key;
    return UiEventResult::IGNORED;
  }
  // 拖拽控件（滑条）：开始 / 移动 / 结束
  virtual void onDragStart(UiApp &app, int id, int x, int y) { (void)app;(void)id;(void)x;(void)y; }
  virtual void onDragMove(UiApp &app, int id, int x, int y) { (void)app;(void)id;(void)x;(void)y; }
  virtual void onDragEnd(UiApp &app, int id, int x, int y) { (void)app;(void)id;(void)x;(void)y; }
  // 拖动移动时是否需要立即重绘（如进度滑条只在松手时跳页，可返回 false 省掉重复整屏刷新）
  virtual bool redrawOnDrag() const { return true; }
};

class UiApp
{
public:
  static const int MAX_PAGE_DEPTH = 6;

  explicit UiApp(Renderer *renderer);
  ~UiApp();

  UiApp(const UiApp &) = delete;
  UiApp &operator=(const UiApp &) = delete;
  void invalidateLowerCache();

  Renderer *renderer() const { return m_renderer; }
  void setTouchControls(TouchControls *controls) { m_touch_controls = controls; }

  bool push(UiPage *page);
  bool pop();
  void popToRoot();
  // 延迟出栈：可在页面回调里安全调用
  void requestPop(int levels);
  UiPage *top() const { return m_depth > 0 ? m_stack[m_depth - 1] : nullptr; }
  UiPage *at(int index) const;
  int depth() const { return m_depth; }

  void markDirty() { m_dirty = true; invalidateLowerCache(); }
  bool isDirty() const { return m_dirty; }
  // 界面停顿后清一次残影（主循环空闲时调用）
  void idleClean();
  void requestFullRefresh() { m_full_once = true; }
  // 下一次刷新走 GL16 灰阶差分（不闪、清灰阶残影）：tab 切换等大面积变化
  void requestGl16() { m_gl16_once = true; }
  // 页面结构大幅变化时做一次无黑闪的全屏重驱，减轻旧封面残影。
  void requestReinforce() { m_reinforce_once = true; }
  /* 多个事件在一帧内合并时禁止动画，避免旧页方向与实际页不符。 */
  bool requestPageWipe(int direction) { if (m_dirty) return false; m_wipe_direction = direction; return true; }
  void cancelPageWipe() { m_wipe_direction = 0; if (m_renderer) m_renderer->cancel_page_wipe(); }
  // 快速局刷之后是否还欠一次灰阶“润色”（把抗锯齿灰阶真正驱动到面板）
  bool grayPolishPending() const { return m_gray_pending; }
  // 用当前帧缓冲直接做一次 GL16 刷新（不重绘），用于交互停顿后的抗锯齿润色
  void grayPolish();

  // 分发一次已完成识别的手势
  bool handleInput(const UiInput &input);
  // 分发实体按键
  void handleKey(UIAction key);
  // 重绘页面栈并按需刷屏
  void tick(bool flush = true);

  // 拖拽管线：DOWN 命中 DRAG 控件返回 true；MOVE/UP 转发给栈顶页面
  bool beginDrag(int x, int y);
  void dragMove(int x, int y);
  void endDrag(int x, int y);
  bool isDragging() const { return m_drag_id >= 0; }

  void resetMargins();

private:
  void applyPendingPops();

  Renderer *m_renderer;
  TouchControls *m_touch_controls;
  UiPage *m_stack[MAX_PAGE_DEPTH];
  int m_depth;
  int m_pending_pops;
  bool m_dirty;
  bool m_full_once;
  bool m_gl16_once = false;
  bool m_gray_pending = false;
  bool m_reinforce_once = false;   /* 下一次刷新做隐形全刷 */   // 快速局刷后欠一次 GL16 抗锯齿润色
  int m_drag_id;
  int m_wipe_direction = 0;
  int m_fast_count;   // 快速局刷计数，周期性插一次 GC16 清残影
  rt_tick_t m_last_tick = 0;   // 最近一次刷屏时刻
  /* 非不透明浮层（快捷面板/阅读工具栏）下的底层页面像素缓存：
   * 拖动浮层控件时只需还原底层快照 + 重绘浮层，避免每帧重绘整页正文。 */
  uint8_t *m_lower_cache = nullptr;
  UiPage *m_cache_top = nullptr;
  int m_cache_depth = -1;
  int m_cache_start = -1;
  bool m_lower_cache_valid = false;
};
