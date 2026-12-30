#pragma once

#include <rtthread.h>

#include "ui_core.h"
#include "ui_refresh.h"
#include "ui_settings.h"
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
  // 阅读页是纯白纸面；其余页面由界面统一铺浅灰底色
  virtual bool paperPage() const { return false; }
  virtual bool opaque() const { return false; }
  // 快速局刷页（纯黑白 UI）：tick 时用 12 帧快速波形，切换更跟手
  virtual bool fastRefresh() const { return false; }
  // 页面含灰阶内容（插图）：tick 时不能走"极速黑白"把整幅图量化成两级，
  // 否则后续 GL16 按驱动记住的灰阶旧状态做差分、驱动量为零，模糊会一直留着。
  virtual bool grayContent() const { return false; }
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
  // 空闲轮询：页面可在此补做停顿后的清晰化刷新（如快翻后的灰阶润色）
  virtual void onIdle(UiApp &app) { (void)app; }
  // 主循环每一轮都会调用（栈顶页面）：用来在“上一帧已经刷出去”之后接着做费时的工作
  virtual void onPoll(UiApp &app) { (void)app; }
  // 拖拽控件（滑条）：开始 / 移动 / 结束
  virtual void onDragStart(UiApp &app, int id, int x, int y) { (void)app;(void)id;(void)x;(void)y; }
  virtual void onDragMove(UiApp &app, int id, int x, int y) { (void)app;(void)id;(void)x;(void)y; }
  virtual void onDragEnd(UiApp &app, int id, int x, int y) { (void)app;(void)id;(void)x;(void)y; }
  // 拖动移动时是否需要立即重绘。默认 false：没有页面在拖动过程中改状态，
  // 滑条一律松手才生效，移动中的每一帧重绘只是白刷整屏（进度条卡顿的来源）。
  virtual bool redrawOnDrag() const { return false; }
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
  // 弹到指定页面成为栈顶（目录跳章时用：目录可能压在阅读工具栏之上）
  void popToPage(UiPage *page);
  UiPage *top() const { return m_depth > 0 ? m_stack[m_depth - 1] : nullptr; }
  UiPage *at(int index) const;
  int depth() const { return m_depth; }

  void markDirty() { m_dirty = true; invalidateLowerCache(); }
  // 只有最上面一层浮层变了：下面压着的页面继续用缓存，不重画
  void markDirtyTop() { m_dirty = true; }
  /* 小控件局部刷新：下一帧只驱动脏区 x 条带（整页照常重绘进帧缓冲，
   * 省的是 EPD 驱动行数）。多次调用取并集；页面入栈/出栈自动作废；
   * 与整页刷新意图同帧时由 ui_refresh 降级为整页。调用方保证本帧
   * 变化全在脏区内。控件命中带脏区时由 handleInput/拖拽管线自动置。 */
  void markDirtyRegion(int x, int y, int w, int h);
  void clearPendingRegion() { m_region_w = 0; }
  /* 状态栏时钟是否已过期（分钟变了但还没整页刷过）：电量局部刷新前
   * 用它判断——时钟在左、电量在右，时钟过期时不能只刷电量条带。 */
  bool statusClockStale() const;
  bool isDirty() const { return m_dirty; }
  // 界面停顿后清一次残影（主循环空闲时调用）
  void idleClean();
  void requestFullRefresh() { ui_refresh_request(UI_REFRESH_CLEAN); }
  /* 白场全刷：整屏先推白再落位，清残影但不会像 GC16 那样黑闪一下。 */
  void requestWhiteFullRefresh() { ui_refresh_request(UI_REFRESH_WHITE_FULL); }
  // 下一帧先把整屏刷成纯白，再刷出画面（两步）。照片这类灰阶图必须从纯白出发，屏幕才能显示出准确的 16 级灰度
  void requestWhiteFirst() { ui_refresh_request(UI_REFRESH_WHITE_FIRST); }
  // 下一次刷新走 GL16 灰阶差分（不闪、清灰阶残影）：tab 切换等大面积变化
  void requestGl16() { ui_refresh_request(UI_REFRESH_GRAY_ONCE); }
  /* 强全刷：整页切换的降级（水波纹/GL16）不能覆盖它。
   * 用于打开书籍、下拉栏与阅读设置的开关等需要把上一页残影彻底清掉的场合。 */
  void requestCleanRefresh() { ui_refresh_request(UI_REFRESH_CLEAN); }
  // 整页切换（tab 切换 / 整页入栈出栈）：默认走 GL16 灰阶差分，直接 old→new 不黑闪；
  // 每 kSwitchCleanEvery 次切换补一次 GC16 全刷清残影。页面已明确要求全刷/先刷白时不覆盖。
  // direction：+1 向后翻（进入更深一层 / 切到右侧标签），-1 向前翻（返回 / 切到左侧标签）。
  // 开启「水波纹错相清屏」时改走水波纹揭示（GC16 全刷按条带错相扫过，不留残影也不整屏黑闪）。
  void requestPageSwitch(int direction = 1);
  /* 浮层内整栏内容切换（设置分页、展开/收起分栏）：走清洁灰阶差分且不按控件点击计数。 */
  void requestSmallClean();
  // 页面结构大幅变化时做一次无黑闪的全屏重驱，减轻旧封面残影。
  void requestReinforce() { ui_refresh_request(UI_REFRESH_REINFORCE); }
  /* 多个事件在一帧内合并时禁止动画，避免旧页方向与实际页不符。 */
  /* 阅读页翻页的错相揭示请求：下一次刷新按竖条带从一侧扫向另一侧（像水波纹推开）。
   * payload 的绝对值由驱动层区分波形：±1 普通差分表，±2 清洁灰阶差分表（白底维护）；
   * 符号决定扫过方向（正=右→左，负=左→右）。不再受「水波纹清屏」实验开关限制。 */
  bool requestPageWipe(int direction)
  {
    ui_refresh_page_switch(direction, 1);
    return true;
  }
  void cancelPageWipe() { ui_refresh_cancel_wipe(); }
  // 快速局刷之后是否还欠一次灰阶“润色”（把抗锯齿灰阶真正驱动到面板）
  bool grayPolishPending() const { return false; }
  // 用当前帧缓冲直接做一次 GL16 刷新（不重绘），用于交互停顿后的抗锯齿润色
  void grayPolish();
  // 同上，不带 UI 的“欠润色”标记（阅读页自己管理快翻后的停顿润色）
  void polishGl16();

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
  int m_region_x = 0, m_region_y = 0, m_region_w = 0, m_region_h = 0;
  int m_last_full_minute = -1;   /* 最近一次整页帧画出的时钟分钟 */
  rt_tick_t m_input_guard_until = 0;   /* 页面刚切换后的短时间内不响应点击 */
  int m_drag_id;
  int m_drag_region_x = 0, m_drag_region_y = 0, m_drag_region_w = 0, m_drag_region_h = 0;
  /* 非不透明浮层（快捷面板/阅读工具栏）下的底层页面像素缓存：
   * 拖动浮层控件时只需还原底层快照 + 重绘浮层，避免每帧重绘整页正文。 */
  uint8_t *m_lower_cache = nullptr;
  UiPage *m_cache_top = nullptr;
  /* 浮层下面那一页本身：栈深/起始层/栈顶页面都相同但下面那页换了的场合
   * （比如阅读页换成目录页），不带上这一项就会把旧画面当成新页面恢复出来。 */
  UiPage *m_cache_below = nullptr;
  int m_cache_depth = -1;
  int m_cache_start = -1;
  bool m_lower_cache_valid = false;
};
