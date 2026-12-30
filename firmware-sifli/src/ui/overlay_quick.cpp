#include "overlay_quick.h"

#include <rtthread.h>
#include <rthw.h>
#include <stdio.h>

#include "epub_screen.h"
#include "ui_settings.h"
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
  const int ID_REFRESH_BASE = 780;    /* 780..782 灰阶 / 极速 / 官方 */
  const int ID_TIMEOUT_BASE = 790;    /* 790..794 1 / 2 / 5 / 15 分钟 / 永不 */
  const int ID_LIGHT_PRESET_BASE = 760;   /* 760..762 白天 / 夜晚 / 熄灯 */
  const int kTimeoutOpts[5] = {1, 2, 5, 15, 0};   /* 0 = 永不息屏 */
  const int TIMEOUT_OPT_COUNT = 5;
  /* 灯光预设：白天 / 夜晚 / 暖光（冷光%, 暖光%）；第 4 项「熄灯」= 关前光 */
  const int kLightPresetC[3] = {60, 8, 0};
  const int kLightPresetW[3] = {0, 30, 85};

  /* 控制中心几何（758×1024，快速面板 v3）：
   *  顶栏时间/日期 → 蓝牙 / 背光两卡 → 亮度 → 色温 → 刷新模式 → 息屏时间 → 操作行。
   *  卡片：白底 2px 黑描边、圆角 30；选中/开启：黑底白字。
   *  亮度/色温单行：标题左 + − 圆钮 / 粗轨滑条 / ＋ 圆钮 + 当前值右对齐。
   *  刷新模式 / 息屏时间单行：标题左 + 右侧分段胶囊。
   *  操作行：立即刷新 / 重启 / 关机 / 息屏（92 高、圆角 26，同分段胶囊）。 */
  const int TILE_X = 32, TILE_W = 694;
  const int SPLIT_W = 337, SPLIT_GAP = 20;
  const int ROW1_Y = 100, ROW1_H = 110;
  const int BRIGHT_Y = 228;
  const int WARM_Y = 332;
  const int PRESET_Y = 436, PRESET_H = 76;   /* 灯光预设：白天 / 夜晚 / 暖光 / 熄灯 */
  const int REFRESH_Y = 524;
  const int REFRESH_HINT_Y = 644;   /* 刷新模式下面一行后果说明 */
  const int TIMEOUT_Y = 668;
  const int SINGLE_H = 96;
  const int SEG_Y_OFF = 25, SEG_H = 46;
  const int REFRESH_SEG_W = 300;
  const int REFRESH_SEG_X = 726 - 24 - REFRESH_SEG_W;
  const int TIMEOUT_SEG_W = 506;
  const int TIMEOUT_SEG_X = 726 - 24 - TIMEOUT_SEG_W;

  /* 滑条几何（design/global-ui-v2）：− 圆 cx=176，轨道 bx=218 w=330 h=22，＋ 圆 cx=592，百分比右侧 702 */
  const int SLIDER_MINUS_CX = 176, SLIDER_PLUS_CX = 218 + 330 + 44;
  const int SLIDER_X = 218, SLIDER_W = 330, SLIDER_H = 22;
  const int SLIDER_KNOB_R = 16;

  const int ACTION_Y = 820, ACTION_H = 84, ACTION_GAP = 12;
  const int ACTION_R = 24;
  /* 4 个按钮在 694 内均分（每格 176.5）：x_i = TILE_X + i*(TILE_W+GAP)/4，最后一个右缘贴 726 */
  int action_x(int i) { return TILE_X + (i * (TILE_W + ACTION_GAP)) / 4; }
  int action_w(int i)
  {
    const int x0 = action_x(i);
    const int x1 = (i == 3) ? (TILE_X + TILE_W) : action_x(i + 1) - ACTION_GAP;
    return x1 - x0;
  }
  const int HINT_Y = 946;

  int clamp_pct(int v)
  {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
  }

  int refresh_mode_index()
  {
    return screen_get_full_refresh_period() < 0 ? 0 : 1;
  }

  int slider_value_from_x(int x)
  {
    const int x0 = SLIDER_X + SLIDER_H / 2;
    const int span = SLIDER_W - SLIDER_H;
    int p = (x - x0) * 100 / span;
    return clamp_pct(p);
  }

  void draw_box(Renderer *r, int x, int y, int w, int h, int radius, bool filled)
  {
    if (filled)
    {
      ui_round_fill(r, x, y, w, h, radius, Kk::INK);
    }
    else
    {
      ui_round_fill(r, x, y, w, h, radius, Kk::PAPER);
      ui_round_stroke_ring(r, x, y, w, h, radius, 2, Kk::INK);
    }
  }

  /* 胶囊开关 62×38（design/global-ui-v2）：开=黑底白钮（偏右），关=白底黑环黑钮（偏左） */
  void draw_toggle_at(Renderer *r, int x, int cy, bool on)
  {
    const int w = 62, h = 38, rad = 19;
    const int y = cy - h / 2;
    if (on)
    {
      ui_round_fill(r, x, y, w, h, rad, Kk::INK);
      r->fill_circle(x + w - 19, cy, 12, Kk::PAPER);
    }
    else
    {
      ui_round_fill(r, x, y, w, h, rad, Kk::PAPER);
      ui_round_stroke_ring(r, x, y, w, h, rad, 2, Kk::INK);
      r->fill_circle(x + 19, cy, 12, Kk::INK);
    }
  }

  /* 分段胶囊：白底 2px 环，选中黑底白字。 */
  void draw_segmented(Renderer *r, int x, int y, int w, int h, const char **labels, int n,
                      int sel, int id_base, int px = 22)
  {
    if (n <= 0) return;
    draw_box(r, x, y, w, h, h / 2, false);
    const int cell = w / n;
    const int pad = 5;
    if (sel >= 0 && sel < n)
      ui_round_fill(r, x + sel * cell + pad, y + pad, cell - pad * 2, h - pad * 2,
                    (h - pad * 2) / 2, Kk::INK);
    for (int i = 0; i < n; ++i)
    {
      const int cx = x + cell * i + cell / 2;
      if (i == sel)
        Kk::text_mid_crisp_c(r, cx, y + h / 2, labels[i], px, true, Kk::PAPER);
      else
        Kk::text_mid_c(r, cx, y + h / 2, labels[i], px, false, Kk::INK);
      if (id_base > 0) g_ui_controls.add(x + cell * i, y, cell, h, id_base + i, UI_CTL_TAP);
    }
  }

  /* 圆形 − / ＋ 按钮（半径 20，每次步进 1）。 */
  void draw_minus_plus(Renderer *r, int cx, int cy, bool plus, int id)
  {
    r->fill_circle(cx, cy, 20, Kk::PAPER);
    ui_round_stroke_ring(r, cx - 20, cy - 20, 40, 40, 20, 2, Kk::INK);
    r->fill_rect(cx - 6, cy - 1, 12, 2, Kk::INK);
    if (plus) r->fill_rect(cx - 1, cy - 6, 2, 12, Kk::INK);
    g_ui_controls.add(cx - 20, cy - 20, 40, 40, id, UI_CTL_TAP);
  }

  /* 粗轨滑条：白底 2px 环 + 黑色已选段 + 白芯黑环游标（半径 16）。 */
  void draw_slider_track(Renderer *r, int cy, int pct)
  {
    const int ty = cy - SLIDER_H / 2;
    draw_box(r, SLIDER_X, ty, SLIDER_W, SLIDER_H, SLIDER_H / 2, false);
    const int p = clamp_pct(pct);
    const int inner = SLIDER_W - SLIDER_H;
    const int kx = SLIDER_X + SLIDER_H / 2 + inner * p / 100;
    int fw = kx - (SLIDER_X + 2);
    if (fw > 0)
    {
      const int minw = SLIDER_H - 4;
      if (fw < minw) fw = minw;
      if (fw > SLIDER_W - 4) fw = SLIDER_W - 4;
      ui_round_fill(r, SLIDER_X + 2, ty + 2, fw, SLIDER_H - 4, (SLIDER_H - 4) / 2, Kk::INK);
    }
    r->fill_circle(kx, cy, SLIDER_KNOB_R, Kk::PAPER);
    ui_round_stroke_ring(r, kx - SLIDER_KNOB_R, cy - SLIDER_KNOB_R,
                         SLIDER_KNOB_R * 2, SLIDER_KNOB_R * 2, SLIDER_KNOB_R, 3, Kk::INK);
  }

  void draw_toggle_card(Renderer *r, int x, const char *label, const char *status, bool on,
                        Kk::Icon ic, int id)
  {
    draw_box(r, x, ROW1_Y, SPLIT_W, ROW1_H, 28, false);
    const int cy = ROW1_Y + ROW1_H / 2;
    Kk::icon(r, ic, x + 46, cy, 34, Kk::INK);
    Kk::text_mid(r, x + 84, cy - 12, label, 24, true, Kk::INK);
    Kk::text_mid(r, x + 84, cy + 20, status, 18, false, Kk::INK);
    draw_toggle_at(r, x + SPLIT_W - 24 - 62, cy, on);
    g_ui_controls.add(x, ROW1_Y, SPLIT_W, ROW1_H, id, UI_CTL_TAP);
  }

  /* 单行滑条卡：标题左 + − 圆钮 / 粗轨 / ＋ 圆钮 + 当前值右对齐 */
  void draw_slider_row(Renderer *r, int y, const char *label, int pct, const char *value,
                       int minus_id, int plus_id, int bar_id)
  {
    draw_box(r, TILE_X, y, TILE_W, SINGLE_H, 28, false);
    const int cy = y + SINGLE_H / 2;
    Kk::text_mid(r, TILE_X + 24, cy, label, 24, true, Kk::INK);
    draw_minus_plus(r, SLIDER_MINUS_CX, cy, false, minus_id);
    draw_slider_track(r, cy, pct);
    draw_minus_plus(r, SLIDER_PLUS_CX, cy, true, plus_id);
    Kk::text_mid_r(r, 726 - 24, cy, value, 21, true, Kk::INK);
    g_ui_controls.add(SLIDER_X - 12, cy - 26, SLIDER_W + 24, 52, bar_id, UI_CTL_TAP | UI_CTL_DRAG);
  }

  void draw_action_button(Renderer *r, int x, int w, const char *label, bool filled, int id)
  {
    if (filled)
    {
      ui_round_fill(r, x, ACTION_Y, w, ACTION_H, ACTION_R, Kk::INK);
      Kk::text_mid_crisp_c(r, x + w / 2, ACTION_Y + ACTION_H / 2, label, 22, true, Kk::PAPER);
    }
    else
    {
      ui_round_fill(r, x, ACTION_Y, w, ACTION_H, ACTION_R, Kk::PAPER);
      ui_round_stroke_ring(r, x, ACTION_Y, w, ACTION_H, ACTION_R, 2, Kk::INK);
      Kk::text_mid_c(r, x + w / 2, ACTION_Y + ACTION_H / 2, label, 22, true, Kk::INK);
    }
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
    Kk::text_mid_r(r, 726, 54, date, 22, false, Kk::INK);
  }
  else
  {
    Kk::text_mid_r(r, 726, 54, "快捷设置", 22, false, Kk::INK);
  }

  /* 第一排两块：蓝牙 / 背光 */
  {
    const bool bt_on = bluetooth_ui_enabled != 0;
    draw_toggle_card(r, TILE_X, "蓝牙", bt_on ? "已开启" : "已关闭", bt_on, Kk::IC_BT, ID_BT);
    const int bx = TILE_X + SPLIT_W + SPLIT_GAP;
    const bool light_on = s.light_on != 0;
    draw_toggle_card(r, bx, "背光", light_on ? "已开启" : "已关闭", light_on, Kk::IC_SUN, ID_LIGHT);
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

  /* 灯光预设：一键切换亮度 + 色温组合（白天 / 夜晚 / 暖光 / 熄灯） */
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
    Kk::text_mid(r, TILE_X + 24, cy, "灯光预设", 24, true, Kk::INK);
    const int seg_w = 520, seg_x = 726 - 24 - seg_w;
    draw_segmented(r, seg_x, cy - SEG_H / 2, seg_w, SEG_H, kPresets, 4, sel,
                   ID_LIGHT_PRESET_BASE, 20);
  }

  /* 刷新模式：灰阶 / 极速 / 官方（立即刷新移到下方操作行）；下方一行说明当前档位的后果 */
  {
    static const char *kRefresh[3] = {"灰阶", "极速", "官方"};
    static const char *kRefreshDesc[3] = {
        "灰阶：字缘细致，推荐日常使用",
        "极速：刷得更快，残影略多，停手后补灰阶",
        "官方：原厂波形最稳，显示异常时选用"};
    const int refresh_sel = s.official_refresh ? 2 : (refresh_mode_index() == 0 ? 1 : 0);
    draw_box(r, TILE_X, REFRESH_Y, TILE_W, SINGLE_H, 28, false);
    Kk::text_mid(r, TILE_X + 24, REFRESH_Y + SINGLE_H / 2, "刷新模式", 24, true, Kk::INK);
    draw_segmented(r, REFRESH_SEG_X, REFRESH_Y + SEG_Y_OFF, REFRESH_SEG_W, SEG_H,
                   kRefresh, 3, refresh_sel, ID_REFRESH_BASE, 19);
    Kk::text_mid_c(r, Kk::W / 2, REFRESH_HINT_Y, kRefreshDesc[refresh_sel], 20, false, Kk::INK);
  }

  /* 息屏时间：与刷新模式同款单行卡，选项加宽到 506 */
  {
    static const char *kTimeout[5] = {"1 分钟", "2 分钟", "5 分钟", "15 分钟", "永不"};
    const int cur_timeout = screen_get_timeout_shutdown_minutes();
    int timeout_sel = -1;
    for (int i = 0; i < TIMEOUT_OPT_COUNT; i++)
      if (kTimeoutOpts[i] == cur_timeout) timeout_sel = i;
    draw_box(r, TILE_X, TIMEOUT_Y, TILE_W, SINGLE_H, 28, false);
    Kk::text_mid(r, TILE_X + 24, TIMEOUT_Y + SINGLE_H / 2, "息屏时间", 24, true, Kk::INK);
    draw_segmented(r, TIMEOUT_SEG_X, TIMEOUT_Y + SEG_Y_OFF, TIMEOUT_SEG_W, SEG_H,
                   kTimeout, TIMEOUT_OPT_COUNT, timeout_sel, ID_TIMEOUT_BASE, 18);
  }

  /* 底部操作：立即刷新 / 重启 / 关机 / 息屏（84 高、圆角 24、文字 22 粗体） */
  {
    static const char *kActs[4] = {"立即刷新", "重启", "关机", "息屏"};
    const int kIds[4] = {ID_ACT_REFRESH, ID_ACT_REBOOT, ID_ACT_SHUTDOWN, ID_ACT_SLEEP};
    for (int i = 0; i < 4; i++)
    {
      draw_action_button(r, action_x(i), action_w(i), kActs[i], i == 3, kIds[i]);
    }
  }
  Kk::text_mid_c(r, Kk::W / 2, HINT_Y, "上滑收起", 19, false, Kk::INK);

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
    const int i = id - ID_REFRESH_BASE;
    ui_settings().official_refresh = (i == 2) ? 1 : 0;
    ui_board_epd_set_official_only(ui_settings().official_refresh);
    if (i < 2)
    {
      const int period = (i == 0) ? 40 : -1;
      if (screen_get_full_refresh_period() != period)
      {
        screen_set_full_refresh_period(period);
        ui_board_epd_set_full_refresh_period(period);
      }
    }
    ui_settings_save_deferred();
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