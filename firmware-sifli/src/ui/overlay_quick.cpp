#include "overlay_quick.h"

#include <rtthread.h>
#include <rthw.h>
#include <stdio.h>

#include "epub_screen.h"
#include "ui_settings.h"
#include "refresh_preset.h"
#include "ui_board.h"
#include "reading_settings.h"
#include "kk_ui.h"
#include "ui_core.h"

namespace
{
  const int ID_BG = 700;
  const int ID_BT = 701;
  const int ID_LIGHT = 710;
  const int ID_SLEEP = 708;
  const int ID_COLD_MINUS = 750, ID_COLD_PLUS = 751, ID_COLD_BAR = 752;
  const int ID_WARM_MINUS = 753, ID_WARM_PLUS = 754, ID_WARM_BAR = 755;
  const int ID_ACT_REBOOT = 770;
  const int ID_ACT_SHUTDOWN = 771;
  const int ID_ACT_SLEEP = 772;
  const int ID_ACT_REFRESH = 773;
  const int ID_REFRESH_BASE = 780;    /* 780..782 刷新预设 清晰/均衡/极速（兼容模式只在高级实验里开关） */
  const int ID_TIMEOUT_BASE = 790;    /* 790..794 1 / 2 / 5 / 15 分钟 / 永不 */
  const int ID_LIGHT_PRESET_BASE = 760;   /* 760..762 白天 / 夜晚 / 熄灯 */
  const int kTimeoutOpts[5] = {1, 2, 5, 15, 0};   /* 0 = 永不息屏 */
  const int TIMEOUT_OPT_COUNT = 5;
  /* 前光预设：白天 / 夜晚 / 暖光（冷光%, 暖光%）；第 4 项「熄灯」= 关前光 */
  const int kLightPresetC[3] = {60, 8, 0};
  const int kLightPresetW[3] = {0, 30, 85};

  /* 控制中心几何（758×1024，v4）：
   *  顶栏时间/日期 → 蓝牙 / 前光两行 → 亮度 → 色温 → 刷新预设 → 息屏时间 → 操作行。
   *  行：纸白底 + 底部 2px 分隔线，方角；开关为文字「开/关」。
   *  亮度/色温单行：标题左 + − / 滑条 / ＋ + 当前值右对齐。
   *  刷新预设 / 息屏时间单行：标题左 + 右侧文字分段（选中下划线）。
   *  操作行：立即刷新 / 重启 / 关机 / 息屏（方框按钮）。 */
  const int TILE_X = Kk::MARGIN, TILE_W = Kk::CONTENT_W;
  const int SPLIT_GAP = 20;
  const int SPLIT_W = (TILE_W - SPLIT_GAP) / 2;   /* 329 */
  /* 行高全站统一 80（LIST_ROW_H）；行间 16，说明行单独占位防布局偏移 */
  const int ROW1_Y = 92, ROW1_H = Kk::LIST_ROW_H;
  const int BRIGHT_Y = 188;
  const int WARM_Y = 284;
  const int PRESET_Y = 380, PRESET_H = Kk::LIST_ROW_H;   /* 前光预设：白天 / 夜晚 / 暖光 / 熄灯 */
  const int REFRESH_Y = 476;
  const int REFRESH_HINT_Y = 584;   /* 刷新预设下面一行后果说明 */
  const int TIMEOUT_Y = 620;
  const int SINGLE_H = Kk::LIST_ROW_H;
  const int SEG_Y_OFF = 17, SEG_H = 46;
  const int REFRESH_SEG_W = 300;
  const int REFRESH_SEG_X = Kk::LIST_RIGHT - REFRESH_SEG_W;   /* 右缘贴 718 */
  const int TIMEOUT_SEG_W = 506;
  const int TIMEOUT_SEG_X = Kk::LIST_RIGHT - TIMEOUT_SEG_W;

  /* 滑条几何（design/global-ui-v2）：− 圆 cx=176，轨道 bx=218 w=330 h=22，＋ 圆 cx=592，百分比右侧 702 */
  const int SLIDER_MINUS_CX = 176, SLIDER_PLUS_CX = 218 + 330 + 44;
  const int SLIDER_X = 218, SLIDER_W = 330, SLIDER_H = 22;
  const int SLIDER_KNOB_R = 16;

  const int ACTION_Y = 732, ACTION_H = Kk::LIST_ROW_H, ACTION_GAP = 12;
  const int ACTION_R = 24;
  /* 4 个按钮在 678 内均分：x_i = TILE_X + i*(TILE_W+GAP)/4，最后一个右缘贴 718 */
  int action_x(int i) { return TILE_X + (i * (TILE_W + ACTION_GAP)) / 4; }
  int action_w(int i)
  {
    const int x0 = action_x(i);
    const int x1 = (i == 3) ? (TILE_X + TILE_W) : action_x(i + 1) - ACTION_GAP;
    return x1 - x0;
  }
  const int HINT_Y = 856;

  int clamp_pct(int v)
  {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
  }


  int slider_value_from_x(int x)
  {
    const int x0 = SLIDER_X + SLIDER_H / 2;
    const int span = SLIDER_W - SLIDER_H;
    int p = (x - x0) * 100 / span;
    return clamp_pct(p);
  }

  /* v4：方角。未填充 = 纸白底 + 底部 2px 分隔线（行），不用卡片描边。 */
  void draw_box(Renderer *r, int x, int y, int w, int h, int radius, bool filled)
  {
    (void)radius;
    if (filled)
    {
      r->fill_rect(x, y, w, h, Kk::INK);
    }
    else
    {
      r->fill_rect(x, y, w, h, Kk::PAPER);
      Kk::rule_row(r, x, y + h - Kk::HAIR, w);
    }
  }

  /* v4 文字开关：右对齐「开/关」，开加粗。x..x+62 为原胶囊占位。 */
  void draw_toggle_at(Renderer *r, int x, int cy, bool on)
  {
    Kk::toggle(r, x + 62, cy, on);
  }

  /* v4 分段：文字标签，选中加粗 + 5px 下划线，底部 2px 线贯通。 */
  void draw_segmented(Renderer *r, int x, int y, int w, int h, const char **labels, int n,
                      int sel, int id_base, int px = Kk::T_SECONDARY)
  {
    if (n <= 0) return;
    const int cell = w / n;
    Kk::rule_row(r, x, y + h - Kk::HAIR, w);
    for (int i = 0; i < n; ++i)
    {
      const int cx = x + cell * i + cell / 2;
      const bool on = (i == sel);
      Kk::text_mid_c(r, cx, y + h / 2 - 4, labels[i], px, on, Kk::INK);
      if (on)
      {
        const int tw = Kk::text_width(r, labels[i], px, true);
        r->fill_rect(cx - tw / 2, y + h - Kk::SEL_UNDER, tw, Kk::SEL_UNDER, Kk::INK);
      }
      if (id_base > 0) g_ui_controls.add(x + cell * i, y, cell, h, id_base + i, UI_CTL_TAP);
    }
  }

  /* v4 − / ＋：只画字形，不画圆钮；热区 72×72。 */
  void draw_minus_plus(Renderer *r, int cx, int cy, bool plus, int id)
  {
    Kk::icon(r, plus ? Kk::IC_PLUS : Kk::IC_MINUS, cx, cy, 24, Kk::INK);
    /* 滑条脏区 x=140..718：覆盖 −/轨道/＋/百分比，以及联动的前光预设
     * 选中态（分段 x=198..718）；标题与状态栏时钟在区外不变。 */
    g_ui_controls.add_region(cx - 36, cy - 36, 72, 72, id, UI_CTL_TAP,
                             140, cy - 40, Kk::LIST_RIGHT - 140, 80);
  }

  /* v4 滑条：2px 轨道 + 5px 已选段 + 方形滑块（与 Kk::slider 一致）。 */
  void draw_slider_track(Renderer *r, int cy, int pct)
  {
    const int p = clamp_pct(pct);
    const int inner = SLIDER_W - SLIDER_H;
    const int kx = SLIDER_X + SLIDER_H / 2 + inner * p / 100;
    r->fill_rect(SLIDER_X, cy - 1, SLIDER_W, Kk::HAIR, Kk::INK);
    if (kx > SLIDER_X) r->fill_rect(SLIDER_X, cy - 2, kx - SLIDER_X, 5, Kk::INK);
    r->fill_rect(kx - 8, cy - 16, 16, 32, Kk::INK);
  }

  void draw_toggle_card(Renderer *r, int x, const char *label, const char *status, bool on,
                        Kk::Icon ic, int id)
  {
    (void)status;   /* v4：状态只由右侧文字开关表达，不再重复「已开启/已关闭」 */
    draw_box(r, x, ROW1_Y, SPLIT_W, ROW1_H, 0, false);
    const int cy = ROW1_Y + ROW1_H / 2;
    Kk::icon(r, ic, x + 22, cy, 34, Kk::INK);
    Kk::text_mid(r, x + 56, cy, label, Kk::T_ROW, true, Kk::INK);
    draw_toggle_at(r, x + SPLIT_W - 62, cy, on);   /* 开关右缘贴行右缘（右卡 = 718） */
    /* 脏区：蓝牙卡覆盖开关字 + 状态栏蓝牙图标（x≈620）；前光卡覆盖
     * 开关字 + 前光预设选中态（分段 x=198..718）。时钟在区外。 */
    const int region_x = (id == ID_BT) ? 280 : 198;
    g_ui_controls.add_region(x, ROW1_Y, SPLIT_W, ROW1_H, id, UI_CTL_TAP,
                             region_x, ROW1_Y, Kk::LIST_RIGHT - region_x, ROW1_H);
  }

  /* 单行滑条卡：标题左 + − 圆钮 / 粗轨 / ＋ 圆钮 + 当前值右对齐 */
  void draw_slider_row(Renderer *r, int y, const char *label, int pct, const char *value,
                       int minus_id, int plus_id, int bar_id)
  {
    draw_box(r, TILE_X, y, TILE_W, SINGLE_H, 28, false);
    const int cy = y + SINGLE_H / 2;
    Kk::text_mid(r, TILE_X, cy, label, Kk::T_ROW, true, Kk::INK);
    draw_minus_plus(r, SLIDER_MINUS_CX, cy, false, minus_id);
    draw_slider_track(r, cy, pct);
    draw_minus_plus(r, SLIDER_PLUS_CX, cy, true, plus_id);
    Kk::text_mid_r(r, Kk::LIST_RIGHT, cy, value, Kk::T_VALUE, true, Kk::INK);
    g_ui_controls.add_region(SLIDER_X - 12, cy - 26, SLIDER_W + 24, 52, bar_id,
                             UI_CTL_TAP | UI_CTL_DRAG,
                             140, cy - 40, Kk::LIST_RIGHT - 140, 80);
  }

  void draw_action_button(Renderer *r, int x, int w, const char *label, bool filled, int id)
  {
    Kk::button(r, x, ACTION_Y, w, ACTION_H, label, filled);   /* v4 方框按钮 */
    g_ui_controls.add(x, ACTION_Y, w, ACTION_H, id, UI_CTL_TAP);
  }
}

int QuickPanelPage::fontBold() const
{
  /* 从阅读页呼出时沿用阅读字重，避免正文在浮层下方回流 */
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 2;
}

int QuickPanelPage::uiFontSize() const
{
  return m_reader_font_size > 0 ? m_reader_font_size : 22;
}

float QuickPanelPage::uiLineSpacing() const
{
  return m_reader_font_size > 0 ? reading_settings_get_spacing() / 10.0f : 1.0f;
}

/* 控制中心式下拉快捷 v3：整屏白底；单行分段卡；粗轨滑条带 −/＋；底部四操作统一圆角 26。 */
void QuickPanelPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  Renderer *r = renderer;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  ui_gray_begin();
  UiSettingsData &s = ui_settings();

  Kk::fill(r, 0, 0, Kk::W, Kk::H, 0, Kk::PAPER);
  /* 全屏兜底热区：点空白/底部空闲区收起 */
  g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_BG, UI_CTL_TAP);

  /* 快捷面板是整屏页面，会盖住状态栏：先补画状态栏（时间 / 电量），再在右侧画日期（与设计稿一致） */
  ui_draw_status_bar(r);
  int mon = 0, day = 0, wday = 0;
  ui_get_date(&mon, &day, &wday);
  /* 日期右对齐；没有 RTC 时退化为「快捷设置」 */
  if (mon > 0)
  {
    static const char *kWeek[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    char date[32];
    rt_snprintf(date, sizeof(date), "%d月%d日 %s", mon, day, kWeek[wday % 7]);
    Kk::text_mid_r(r, Kk::LIST_RIGHT, 54, date, Kk::T_SECONDARY, false, Kk::INK);
  }
  else
  {
    Kk::text_mid_r(r, Kk::LIST_RIGHT, 54, "快捷设置", Kk::T_SECONDARY, false, Kk::INK);
  }

  /* 第一排两块：蓝牙 / 前光 */
  {
    const bool bt_on = bluetooth_ui_enabled != 0;
    draw_toggle_card(r, TILE_X, "蓝牙", bt_on ? "已开启" : "已关闭", bt_on, Kk::IC_BT, ID_BT);
    const int bx = TILE_X + SPLIT_W + SPLIT_GAP;
    const bool light_on = s.light_on != 0;
    draw_toggle_card(r, bx, "前光", light_on ? "已开启" : "已关闭", light_on, Kk::IC_SUN, ID_LIGHT);
  }

  /* 亮度 / 色温：单行（标题 + − 滑条 ＋ + 当前值 %） */
  {
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d%%", clamp_pct(s.cold));
    draw_slider_row(r, BRIGHT_Y, "亮度", s.cold, vb,
                    ID_COLD_MINUS, ID_COLD_PLUS, ID_COLD_BAR);
    rt_snprintf(vb, sizeof(vb), "%d%%", clamp_pct(s.warm));
    draw_slider_row(r, WARM_Y, "色温", s.warm, vb,
                    ID_WARM_MINUS, ID_WARM_PLUS, ID_WARM_BAR);
  }

  /* 前光预设：一键切换亮度 + 色温组合（白天 / 夜晚 / 暖光 / 熄灯） */
  {
    static const char *kPresets[4] = {"白天", "夜晚", "暖光", "熄灯"};
    int sel = 3;
    if (s.light_on)
    {
      sel = -1;
      for (int i = 0; i < 3; ++i)
        if (s.cold == kLightPresetC[i] && s.warm == kLightPresetW[i]) { sel = i; break; }
    }
    const int cy = PRESET_Y + PRESET_H / 2;
    draw_box(r, TILE_X, PRESET_Y, TILE_W, PRESET_H, 28, false);
    Kk::text_mid(r, TILE_X, cy, "前光预设", Kk::T_ROW, true, Kk::INK);
    const int seg_w = 520, seg_x = Kk::LIST_RIGHT - seg_w;
    draw_segmented(r, seg_x, cy - SEG_H / 2, seg_w, SEG_H, kPresets, 4, sel,
                   ID_LIGHT_PRESET_BASE);
  }

  /* 刷新预设：清晰 / 均衡 / 极速，与阅读工具栏同一状态。
   * 兼容模式（原厂波形）只在高级实验里开关，选预设不悄悄关掉它；
   * 开着时下方一行明示去哪关。 */
  {
    static const char *kRefresh[3] = {"清晰", "均衡", "极速"};
    static const char *kRefreshDesc[3] = {
        "清晰：每页清残影全刷，字缘最细致",
        "均衡：每 5 页清残影，自动波形，推荐",
        "极速：每 20 页清残影，快速波形"};
    const int refresh_sel = refresh_preset_clamp(s.refresh_preset);
    draw_box(r, TILE_X, REFRESH_Y, TILE_W, SINGLE_H, 28, false);
    Kk::text_mid(r, TILE_X, REFRESH_Y + SINGLE_H / 2, "刷新预设", Kk::T_ROW, true, Kk::INK);
    draw_segmented(r, REFRESH_SEG_X, REFRESH_Y + SEG_Y_OFF, REFRESH_SEG_W, SEG_H,
                   kRefresh, 3, refresh_sel, ID_REFRESH_BASE);
    Kk::text_mid_c(r, Kk::W / 2, REFRESH_HINT_Y,
                   s.official_refresh ? "兼容模式已开启，在设置的高级实验中关闭"
                                      : kRefreshDesc[refresh_sel],
                   Kk::T_NOTE, false, Kk::INK);
  }

  /* 息屏时间：与刷新预设同款单行卡，选项加宽到 506 */
  {
    static const char *kTimeout[5] = {"1 分钟", "2 分钟", "5 分钟", "15 分钟", "永不"};
    const int cur_timeout = screen_get_timeout_shutdown_minutes();
    int timeout_sel = -1;
    for (int i = 0; i < TIMEOUT_OPT_COUNT; i++)
      if (kTimeoutOpts[i] == cur_timeout) timeout_sel = i;
    draw_box(r, TILE_X, TIMEOUT_Y, TILE_W, SINGLE_H, 28, false);
    Kk::text_mid(r, TILE_X, TIMEOUT_Y + SINGLE_H / 2, "息屏时间", Kk::T_ROW, true, Kk::INK);
    draw_segmented(r, TIMEOUT_SEG_X, TIMEOUT_Y + SEG_Y_OFF, TIMEOUT_SEG_W, SEG_H,
                   kTimeout, TIMEOUT_OPT_COUNT, timeout_sel, ID_TIMEOUT_BASE);
  }

  /* 底部操作：立即刷新 / 重启 / 关机 / 息屏（80 高、方框、31 号粗体） */
  {
    static const char *kActs[4] = {"立即刷新", "重启", "关机", "息屏"};
    const int kIds[4] = {ID_ACT_REFRESH, ID_ACT_REBOOT, ID_ACT_SHUTDOWN, ID_ACT_SLEEP};
    for (int i = 0; i < 4; i++)
    {
      draw_action_button(r, action_x(i), action_w(i), kActs[i], i == 3, kIds[i]);
    }
  }
  Kk::text_mid_c(r, Kk::W / 2, HINT_Y, "上滑收起", Kk::T_NOTE, false, Kk::INK);

  ui_gray_end();
}

void QuickPanelPage::setLightFromX(int id, int x, bool commit)
{
  int *value = (id <= ID_COLD_BAR) ? &ui_settings().cold : &ui_settings().warm;
  *value = slider_value_from_x(x);
  if (ui_settings().light_on) ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
  else ui_board_frontlight_apply(0, 0);
  if (commit) ui_settings_save_deferred();
}

void QuickPanelPage::onDragStart(UiApp &app, int id, int x, int y)
{
  (void)y;
  if (id != ID_COLD_BAR && id != ID_WARM_BAR) return;
  setLightFromX(id, x, false);
  app.markDirty();
}

void QuickPanelPage::onDragMove(UiApp &app, int id, int x, int y)
{
  (void)y;
  if (id != ID_COLD_BAR && id != ID_WARM_BAR) return;
  setLightFromX(id, x, false);
  app.markDirty();
}

void QuickPanelPage::onDragEnd(UiApp &app, int id, int x, int y)
{
  (void)y;
  if (id != ID_COLD_BAR && id != ID_WARM_BAR) return;
  setLightFromX(id, x, true);
  app.markDirty();
}

UiEventResult QuickPanelPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture;
  (void)y;
  if (id >= ID_COLD_MINUS && id <= ID_WARM_BAR)
  {
    if (id == ID_COLD_BAR || id == ID_WARM_BAR) return UiEventResult::HANDLED;   /* 拖动管线处理 */
    int *value = (id <= ID_COLD_BAR) ? &ui_settings().cold : &ui_settings().warm;
    if (id == ID_COLD_MINUS || id == ID_WARM_MINUS) *value = clamp_pct(*value - 1);
    else *value = clamp_pct(*value + 1);
    if (ui_settings().light_on) ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
    else ui_board_frontlight_apply(0, 0);
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_REFRESH_BASE && id < ID_REFRESH_BASE + 3)
  {
    /* 选预设即套用底层参数；兼容模式状态不变（开关在高级实验）。 */
    refresh_preset_apply(id - ID_REFRESH_BASE);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TIMEOUT_BASE && id < ID_TIMEOUT_BASE + TIMEOUT_OPT_COUNT)
  {
    ui_settings().timeout_min = kTimeoutOpts[id - ID_TIMEOUT_BASE];
    screen_init(ui_settings().timeout_min);
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_LIGHT_PRESET_BASE && id < ID_LIGHT_PRESET_BASE + 4)
  {
    const int pick = id - ID_LIGHT_PRESET_BASE;
    if (pick == 3)
    {
      ui_settings().light_on = 0;
      ui_board_frontlight_apply(0, 0);
    }
    else
    {
      ui_settings().light_on = 1;
      ui_settings().cold = kLightPresetC[pick];
      ui_settings().warm = kLightPresetW[pick];
      ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
    }
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_BG:
    app.requestPop(1);
    break;
  case ID_LIGHT:
    ui_settings().light_on = ui_settings().light_on ? 0 : 1;
    if (ui_settings().light_on) ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
    else ui_board_frontlight_apply(0, 0);
    ui_settings_save_deferred();
    app.markDirty();
    break;
  case ID_BT:
    bluetooth_pending_toggle = true;
    app.markDirty();
    break;
  case ID_ACT_REFRESH:
    /* 立即刷新：整屏刷新一次并收起下拉栏 */
    app.requestFullRefresh();
    app.markDirty();
    app.requestPop(1);
    break;
  case ID_ACT_REBOOT:
    rt_kprintf("[power] reboot by quick panel\n");
    rt_hw_cpu_reset();
    break;
  case ID_ACT_SHUTDOWN:
    ui_request_shutdown = 1;
    app.requestPop(1);
    break;
  case ID_ACT_SLEEP:
    ui_request_sleep = 1;
    app.requestPop(1);
    break;
  default:
    return UiEventResult::IGNORED;
  }
  return UiEventResult::HANDLED;
}

UiEventResult QuickPanelPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_UP || input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}