#include "page_reading_settings.h"

#include <rtthread.h>
#include <stdio.h>
#include <string.h>

#include "reading_settings.h"
#include "page_reader.h"
#include "Renderer/Renderer.h"
#include "ui_board.h"
#include "ui_settings.h"
#include "font_manager.h"
#include "epub_screen.h"
#include "kk_ui.h"

namespace
{
const int ID_BACK = 540;
const int ID_FONT = 541;
const int ID_SIZE_MINUS = 542, ID_SIZE_PLUS = 543;
const int ID_SPACING_MINUS = 544, ID_SPACING_PLUS = 545;
const int ID_MARGIN_MINUS = 546, ID_MARGIN_PLUS = 547;
const int ID_BOLD_MINUS = 548, ID_BOLD_PLUS = 549;
const int ID_EXIT = 550;
const int ID_COLD_SLIDER = 560;
const int ID_WARM_SLIDER = 561;
const int ID_FONT_ITEM_BASE = 580;
const int ID_TAB_BASE = 600;
const int ID_TILE_BASE = 610;
const int ID_SUB_BACK = 620;
const int ID_EFFECT_NORMAL = 621;
const int ID_EFFECT_WAVE = 622;
const int ID_FULL_CYCLE = 623;
const int ID_AUTO_TURN = 624;
const int ID_TURN_MINUS = 625, ID_TURN_PLUS = 626;
const int ID_LINE_BASE = 630;
const int ID_LETTER_MINUS = 650, ID_LETTER_PLUS = 651;
const int ID_PARA_MINUS = 652, ID_PARA_PLUS = 653;
const int ID_IMAGES = 654, ID_IMMERSIVE = 655;

const int SHEET_Y = 330;
const int ID_SHEET_BG = 640;

/* 本页是快速局刷层：灰阶不会更新，卡片用白底黑框。 */
void bw_card(Renderer *r, int x, int y, int w, int h, int radius)
{
  ui_round_fill(r, x, y, w, h, radius, Kk::PAPER);
  ui_round_stroke(r, x, y, w, h, radius, 2, Kk::INK);
}

void stepper(Renderer *r, int x, int y, int w, int h, const char *label,
             const char *value, int minus_id, int plus_id)
{
  bw_card(r, x, y, w, h, Kk::R_ROW);
  Kk::text(r, x + 22, y + (h - 24) / 2 - 2, label, 24, false, Kk::INK);
  const int d = 44;
  int px = x + w - 20 - d;
  int mx = px - d - 20;
  r->fill_circle(mx + d / 2, y + h / 2, d / 2, Kk::PAPER);
  Kk::icon(r, Kk::IC_MINUS, mx + d / 2, y + h / 2, Kk::IC_SM, Kk::INK);
  Kk::icon(r, Kk::IC_PLUS, px + d / 2, y + h / 2, Kk::IC_SM, Kk::INK);
  Kk::text_c(r, (mx + px + d) / 2, y + (h - 24) / 2 - 2, value, 24,
             false, Kk::INK);
  g_ui_controls.add(mx, y + (h - d) / 2, d, d, minus_id, UI_CTL_TAP);
  g_ui_controls.add(px, y + (h - d) / 2, d, d, plus_id, UI_CTL_TAP);
}

void slider_row(Renderer *r, int x, int y, int w, const char *label, int value, int drag_id)
{
  Kk::text(r, x, y, label, Kk::PX_SMALL, false, Kk::INK);
  char vb[16];
  rt_snprintf(vb, sizeof(vb), "%d%%", value);
  Kk::text_r(r, x + w, y, vb, Kk::PX_SMALL, false, Kk::SUBTLE);
  int tx0 = x, tx1 = x + w;
  int cy = y + 34;
  ui_round_fill(r, tx0, cy - 2, tx1 - tx0, 4, 2, Kk::INK);
  if (value > 0) ui_round_fill(r, tx0, cy - 5, (tx1 - tx0) * value / 100, 10, 5, Kk::INK);
  int kx = tx0 + (tx1 - tx0) * value / 100;
  r->fill_circle(kx, cy, 13, Kk::INK);
  r->fill_circle(kx, cy, 5, Kk::PAPER);
  g_ui_controls.add(tx0 - 20, cy - 26, (tx1 - tx0) + 40, 52, drag_id, UI_CTL_DRAG);
}

void value_row(Renderer *r, int x, int y, int w, int h, const char *label,
               const char *value, bool dim)
{
  bw_card(r, x, y, w, h, Kk::R_ROW);
  Kk::text(r, x + 22, y + (h - 24) / 2 - 2, label, 24, false,
           dim ? Kk::SUBTLE : Kk::INK);
  Kk::text_r(r, x + w - 22, y + (h - 24) / 2 - 2, value, 24, false,
             Kk::SUBTLE);
}

void segmented(Renderer *r, int x, int y, int w, int h, const char *a, const char *b,
               bool second, int id_a, int id_b)
{
  ui_round_fill(r, x, y, w, h, h / 2, Kk::PAPER);
  ui_round_stroke(r, x, y, w, h, h / 2, 2, Kk::INK);
  int half = w / 2;
  int sx = second ? x + half : x;
  ui_round_fill(r, sx, y, half, h, h / 2, Kk::INK);
  Kk::text_c(r, x + half / 2, y + (h - Kk::PX_SMALL) / 2 - 2, a, Kk::PX_SMALL, false,
             second ? Kk::INK : Kk::PAPER);
  Kk::text_c(r, x + half + half / 2, y + (h - Kk::PX_SMALL) / 2 - 2, b, Kk::PX_SMALL, false,
             second ? Kk::PAPER : Kk::INK);
  g_ui_controls.add(x, y, half, h, id_a, UI_CTL_TAP);
  g_ui_controls.add(x + half, y, half, h, id_b, UI_CTL_TAP);
}
}

int ReadingSettingsPage::fontBold() const
{
  return m_reader_font_size > 0 ? reading_settings_get_bold() : 2;
}

int ReadingSettingsPage::uiFontSize() const
{
  return m_reader_font_size > 0 ? m_reader_font_size : 28;
}

float ReadingSettingsPage::uiLineSpacing() const
{
  return m_reader_font_size > 0 ? reading_settings_get_spacing() / 10.0f : 1.0f;
}

void ReadingSettingsPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  ui_gray_begin();
  const int saved = epd_font_ft_get_size();
  const int W = Kk::W;
  const int M = Kk::MARGIN;
  const int CW = W - M * 2;
  const int Y = SHEET_Y;

  /* 抽屉上方空白 = 外部：点击直接关闭并回到阅读页 */
  g_ui_controls.add(0, 0, W, Y, ID_SHEET_BG, UI_CTL_TAP);

  /* 白色抽屉（底角在屏幕外） */
  ui_round_fill(renderer, 0, Y, W, Kk::H - Y + 80, 32, Kk::PAPER);
  ui_round_fill(renderer, W / 2 - 32, Y + 12, 64, 6, 3, Kk::INK);

  Kk::text_c(renderer, W / 2, Y + 26, "阅读设置", 28, true, Kk::INK);

  /* 三页签 */
  {
    const int tx = M, ty = Y + 70, tw = CW, th = 52;
    ui_round_fill(renderer, tx, ty, tw, th, th / 2, Kk::PAPER);
    ui_round_stroke(renderer, tx, ty, tw, th, th / 2, 2, Kk::INK);
    const int cell = tw / 3;
    static const char *labels[3] = {"排版", "翻页", "手势"};
    for (int i = 0; i < 3; i++)
    {
      int x = tx + cell * i;
      if (i == m_tab)
      {
        ui_round_fill(renderer, x + 3, ty + 3, cell - 6, th - 6, (th - 6) / 2, Kk::INK);
      }
      Kk::text_c(renderer, x + cell / 2, ty + (th - Kk::PX_SMALL) / 2 - 2, labels[i],
                 Kk::PX_SMALL, false, i == m_tab ? Kk::PAPER : Kk::INK);
      g_ui_controls.add(x, ty, cell, th, ID_TAB_BASE + i, UI_CTL_TAP);
    }
  }

  const int TOP = Y + 140;
  if (m_tab == 0)
  {
    if (m_sub == 0)
    {
      struct Tile { Kk::Icon ic; const char *title; const char *sub; };
      const Tile tiles[4] = {
          {Kk::IC_FONT, "文字设置", "字号 · 字体 · 字重"},
          {Kk::IC_TOC, "排版设置", "边距 · 行距 · 缩进"},
          {Kk::IC_IMAGE, "阅读显示", "图片 · 竖排"},
          {Kk::IC_LIST, "阅读线", "样式 · 范围"},
      };
      const int tw = (CW - 16) / 2;
      const int th = 118;
      for (int i = 0; i < 4; i++)
      {
        int x = M + (i & 1) * (tw + 16);
        int y = TOP + (i >> 1) * (th + 12);
        bw_card(renderer, x, y, tw, th, Kk::R_CARD);
        Kk::icon(renderer, tiles[i].ic, x + 34, y + 38, Kk::IC_MD, Kk::INK);
        Kk::text(renderer, x + 24, y + 62, tiles[i].title, 24, true, Kk::INK);
        Kk::text(renderer, x + 24, y + 92, tiles[i].sub, Kk::PX_TINY, false, Kk::SUBTLE);
        g_ui_controls.add(x, y, tw, th, ID_TILE_BASE + i, UI_CTL_TAP);
      }

      /* 前光 */
      Kk::text(renderer, M, TOP + 262, "前光", Kk::PX_H1, true, Kk::INK);
      slider_row(renderer, M, TOP + 306, CW, "冷光", ui_settings().cold, ID_COLD_SLIDER);
      slider_row(renderer, M, TOP + 370, CW, "暖光", ui_settings().warm, ID_WARM_SLIDER);
    }
    else
    {
      static const char *titles[5] = {"", "文字设置", "排版设置", "阅读显示", "阅读线"};
      Kk::icon_button(renderer, M + 24, TOP + 24, 44, Kk::IC_CHEVRON_L, Kk::IC_SM, true, Kk::INK);
      g_ui_controls.add(M, TOP + 2, 48, 44, ID_SUB_BACK, UI_CTL_TAP);
      Kk::text_c(renderer, W / 2, TOP + 12, titles[m_sub], 28, true, Kk::INK);

      int y = TOP + 72;
      if (m_sub == 1)
      {
        bw_card(renderer, M, y, CW, 76, Kk::R_ROW);
        Kk::text(renderer, M + 22, y + 25, "字体", Kk::PX_BODY, false, Kk::INK);
        const char *fn = reading_settings_get_font_name();
        Kk::text_r(renderer, W - M - 46, y + 27, fn ? fn : "内置", Kk::PX_SMALL, false,
                   Kk::SUBTLE);
        Kk::icon(renderer, Kk::IC_CHEVRON_R, W - M - 20, y + 38, 18, Kk::SUBTLE);
        g_ui_controls.add(M, y, CW, 76, ID_FONT, UI_CTL_TAP);
        y += 88;
        char vb[24];
        rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
        stepper(renderer, M, y, CW, 76, "字号", vb, ID_SIZE_MINUS, ID_SIZE_PLUS);
        y += 88;
        static const char *kBoldNames[3] = {"细", "中", "粗"};
        int b = reading_settings_get_bold();
        stepper(renderer, M, y, CW, 76, "字重",
                kBoldNames[b >= 0 && b <= 2 ? b : 0], ID_BOLD_MINUS, ID_BOLD_PLUS);
      }
      else if (m_sub == 2)
      {
        char vb[24];
        rt_snprintf(vb, sizeof(vb), "%.1f", reading_settings_get_spacing() / 10.0f);
        stepper(renderer, M, y, CW, 76, "行距", vb, ID_SPACING_MINUS, ID_SPACING_PLUS);
        y += 88;
        rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin());
        stepper(renderer, M, y, CW, 76, "边距", vb, ID_MARGIN_MINUS, ID_MARGIN_PLUS);
        y += 88;
        rt_snprintf(vb, sizeof(vb), "%d px", reading_settings_get_letter());
        stepper(renderer, M, y, CW, 76, "字间距", vb, ID_LETTER_MINUS, ID_LETTER_PLUS);
        y += 88;
        rt_snprintf(vb, sizeof(vb), "%d%%", reading_settings_get_para());
        stepper(renderer, M, y, CW, 76, "段距", vb, ID_PARA_MINUS, ID_PARA_PLUS);
      }
      else if (m_sub == 3)
      {
        bw_card(renderer, M, y, CW, 76, Kk::R_ROW);
        Kk::text(renderer, M + 22, y + 25, "书内图片", Kk::PX_BODY, false, Kk::INK);
        Kk::toggle(renderer, W - M - 20, y + 38, reading_settings_get_book_images() != 0);
        g_ui_controls.add(M, y, CW, 76, ID_IMAGES, UI_CTL_TAP);
        y += 88;
        bw_card(renderer, M, y, CW, 76, Kk::R_ROW);
        Kk::text(renderer, M + 22, y + 25, "全屏沉浸", Kk::PX_BODY, false, Kk::INK);
        Kk::toggle(renderer, W - M - 20, y + 38, reading_settings_get_immersive() != 0);
        g_ui_controls.add(M, y, CW, 76, ID_IMMERSIVE, UI_CTL_TAP);
        y += 88;
        value_row(renderer, M, y, CW, 76, "竖排方向", "暂不支持", true);
        Kk::text_c(renderer, W / 2, y + 92, "竖排排版引擎接入后可开启", Kk::PX_TINY,
                   false, Kk::SUBTLE);
      }
      else if (m_sub == 4)
      {
        ui_round_fill(renderer, M, y, CW, 56, 28, Kk::PAPER);
        ui_round_stroke(renderer, M, y, CW, 56, 28, 2, Kk::INK);
        static const char *names[3] = {"无", "虚线", "点线"};
        const int cell = CW / 3;
        for (int i = 0; i < 3; i++)
        {
          int x = M + cell * i;
          if (i == m_line_style)
            ui_round_fill(renderer, x + 3, y + 3, cell - 6, 50, 25, Kk::INK);
          Kk::text_c(renderer, x + cell / 2, y + 16, names[i], Kk::PX_SMALL, false,
                     i == m_line_style ? Kk::PAPER : Kk::INK);
          g_ui_controls.add(x, y, cell, 56, ID_LINE_BASE + i, UI_CTL_TAP);
        }
        y += 88;
        value_row(renderer, M, y, CW, 76, "显示范围", "正文区域", false);
        Kk::text_c(renderer, W / 2, y + 92, "阅读辅助线仅在阅读页显示", Kk::PX_TINY, false,
                   Kk::SUBTLE);
      }
    }
  }
  else if (m_tab == 1)
  {
    Kk::text(renderer, M, TOP, "翻页效果", Kk::PX_SMALL, false, Kk::SUBTLE);
    segmented(renderer, M, TOP + 28, CW, 56, "普通", "水波纹", m_water,
              ID_EFFECT_NORMAL, ID_EFFECT_WAVE);

    int y = TOP + 108;
    bw_card(renderer, M, y, CW, 76, Kk::R_ROW);
    Kk::text(renderer, M + 22, y + 25, "全刷间隔", Kk::PX_BODY, false, Kk::INK);
    {
      static char fb[48];
      int v = screen_get_full_refresh_period();
      if (v == 0) rt_snprintf(fb, sizeof(fb), "每次 GC16");
      else if (v < 0) rt_snprintf(fb, sizeof(fb), "极速黑白");
      else rt_snprintf(fb, sizeof(fb), "每 %d 页", v);
      Kk::text_r(renderer, W - M - 46, y + 27, fb, Kk::PX_SMALL, false, Kk::SUBTLE);
    }
    Kk::icon(renderer, Kk::IC_CHEVRON_R, W - M - 20, y + 38, 18, Kk::SUBTLE);
    g_ui_controls.add(M, y, CW, 76, ID_FULL_CYCLE, UI_CTL_TAP);

    y += 88;
    bw_card(renderer, M, y, CW, 76, Kk::R_ROW);
    Kk::text(renderer, M + 22, y + 22, "自动翻页", Kk::PX_BODY, false, Kk::INK);
    Kk::text(renderer, M + 22, y + 50, "按设定间隔自动翻到下一页", Kk::PX_TINY, false, Kk::SUBTLE);
    Kk::toggle(renderer, W - M - 20, y + 38, ui_settings().auto_turn != 0);
    g_ui_controls.add(M, y, CW, 76, ID_AUTO_TURN, UI_CTL_TAP);

    y += 88;
    char vb[16];
    rt_snprintf(vb, sizeof(vb), "%d 秒", ui_settings().turn_sec);
    stepper(renderer, M, y, CW, 76, "翻页间隔", vb, ID_TURN_MINUS, ID_TURN_PLUS);
    Kk::text_c(renderer, W / 2, y + 96, "水波纹翻页效果将在后续版本开放", Kk::PX_TINY, false,
               Kk::SUBTLE);
  }
  else
  {
    struct Hint { Kk::Icon ic; const char *text; };
    const Hint hints[5] = {
        {Kk::IC_CHEVRON_L, "左右两侧 1/3 点击翻页"},
        {Kk::IC_GRID, "中央双击切换全屏沉浸"},
        {Kk::IC_TOC, "长按打开目录"},
        {Kk::IC_CHEVRON_U, "底部 120px 上滑呼出工具栏"},
        {Kk::IC_LIST, "左右滑动翻页"},
    };
    for (int i = 0; i < 5; i++)
    {
      int y = TOP + i * 88;
      bw_card(renderer, M, y, CW, 76, Kk::R_ROW);
      Kk::icon(renderer, hints[i].ic, M + 34, y + 38, 28, Kk::INK);
      Kk::text(renderer, M + 66, y + 25, hints[i].text, Kk::PX_BODY, false, Kk::INK);
    }
    Kk::text_c(renderer, W / 2, TOP + 470, "手势阈值：位移 <12px 且 <300ms 判为点击", Kk::PX_TINY,
               false, Kk::SUBTLE);
  }

  /* 完成 */
  {
    const int bh = 60;
    int by = Kk::H - 96;
    renderer->needs_gray(Kk::INK);
    ui_round_fill(renderer, M, by, CW, bh, 30, Kk::INK);
    Kk::text_c(renderer, W / 2, by + (bh - Kk::PX_BODY) / 2 - 2, "完成", Kk::PX_BODY, false,
               Kk::PAPER);
    g_ui_controls.add(M, by, CW, bh, ID_EXIT, UI_CTL_TAP);
  }

  /* 字体列表 */
  if (m_font_list_open)
  {
    int lx = M, lw = CW;
    int cnt = m_font_count > 12 ? 12 : m_font_count;
    int item_h = 56;
    int ly = 292;
    ui_round_fill(renderer, lx, ly, lw, cnt * item_h + 16, Kk::R_CARD, Kk::PAPER);
    ui_round_stroke(renderer, lx, ly, lw, cnt * item_h + 16, Kk::R_CARD, 2, Kk::INK);
    int cur = reading_settings_get_font_index();
    for (int i = 0; i < cnt; i++)
    {
      int iy = ly + 8 + i * item_h;
      if (i == cur)
        ui_round_fill(renderer, lx + 8, iy + 4, lw - 16, item_h - 8, 20, Kk::INK);
      Kk::text(renderer, lx + 26, iy + (item_h - Kk::PX_SMALL) / 2 - 2, m_fonts[i],
               Kk::PX_SMALL, false, i == cur ? Kk::PAPER : Kk::INK);
      g_ui_controls.add(lx + 8, iy + 4, lw - 16, item_h - 8, ID_FONT_ITEM_BASE + i, UI_CTL_TAP);
    }
  }

  epd_font_ft_set_size(saved);
  ui_gray_end();
}

UiEventResult ReadingSettingsPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  Renderer *r = UiServices::renderer();
  UiSettingsData &s = ui_settings();

  if (id >= ID_FONT_ITEM_BASE && id < ID_FONT_ITEM_BASE + 20)
  {
    reading_settings_set_font(id - ID_FONT_ITEM_BASE);
    m_font_list_open = false;
    ui_reader_quiesce();
    reading_settings_commit(r);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TAB_BASE && id < ID_TAB_BASE + 3)
  {
    m_tab = id - ID_TAB_BASE;
    m_sub = 0;
    return UiEventResult::HANDLED;
  }
  if (id >= ID_TILE_BASE && id < ID_TILE_BASE + 4)
  {
    m_sub = id - ID_TILE_BASE + 1;
    return UiEventResult::HANDLED;
  }
  if (id == ID_SUB_BACK)
  {
    m_sub = 0;
    return UiEventResult::HANDLED;
  }
  if (id >= ID_LINE_BASE && id < ID_LINE_BASE + 3)
  {
    m_line_style = id - ID_LINE_BASE;
    return UiEventResult::HANDLED;
  }
  if (id == ID_SHEET_BG)
  {
    ui_reader_quiesce();
    reading_settings_commit(r);
    ui_reader_mark_settings_changed();
    /* 如果是从阅读工具栏进来的，连工具栏一起收起，直接回正文 */
    int levels = 1;
    if (app.depth() >= 2)
    {
      UiPage *below = app.at(app.depth() - 2);
      if (below && !strcmp(below->name(), "reader_toolbar")) levels = 2;
    }
    app.requestPop(levels);
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_BACK:
  case ID_EXIT:
    ui_reader_quiesce();
    reading_settings_commit(r);
    ui_reader_mark_settings_changed();
    {
      int levels = 1;
      if (app.depth() >= 2)
      {
        UiPage *below = app.at(app.depth() - 2);
        if (below && !strcmp(below->name(), "reader_toolbar")) levels = 2;
      }
      app.requestPop(levels);
    }
    return UiEventResult::HANDLED;
  case ID_FONT:
    if (!m_font_list_open) scan_fonts();
    m_font_list_open = !m_font_list_open;
    app.markDirty();
    return UiEventResult::HANDLED;
  case ID_EFFECT_NORMAL:
    m_water = false;
    return UiEventResult::HANDLED;
  case ID_EFFECT_WAVE:
    m_water = true;
    return UiEventResult::HANDLED;
  case ID_FULL_CYCLE:
    screen_cycle_full_refresh_period(true);
    ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
    screen_save_full_refresh_period();
    return UiEventResult::HANDLED;
  case ID_AUTO_TURN:
    s.auto_turn = !s.auto_turn;
    ui_settings_save();
    return UiEventResult::HANDLED;
  case ID_TURN_MINUS:
    if (s.turn_sec > 3) s.turn_sec--;
    ui_settings_save();
    return UiEventResult::HANDLED;
  case ID_TURN_PLUS:
    if (s.turn_sec < 60) s.turn_sec++;
    ui_settings_save();
    return UiEventResult::HANDLED;
  case ID_SIZE_MINUS:    reading_settings_step_size(-1); break;
  case ID_SIZE_PLUS:     reading_settings_step_size(1); break;
  case ID_SPACING_MINUS: reading_settings_step_spacing(-1); break;
  case ID_SPACING_PLUS:  reading_settings_step_spacing(1); break;
  case ID_MARGIN_MINUS:  reading_settings_step_margin(-1); break;
  case ID_MARGIN_PLUS:   reading_settings_step_margin(1); break;
  case ID_LETTER_MINUS:  reading_settings_step_letter(-1); break;
  case ID_LETTER_PLUS:   reading_settings_step_letter(1); break;
  case ID_PARA_MINUS:    reading_settings_step_para(-1); break;
  case ID_PARA_PLUS:     reading_settings_step_para(1); break;
  case ID_IMAGES:        reading_settings_toggle_book_images(); break;
  case ID_IMMERSIVE:     reading_settings_toggle_immersive(); break;
  case ID_BOLD_MINUS:    reading_settings_step_bold(-1); break;
  case ID_BOLD_PLUS:     reading_settings_step_bold(1); break;
  default:
    return UiEventResult::IGNORED;
  }
  ui_reader_quiesce();
  reading_settings_commit(r);
  app.markDirty();
  return UiEventResult::HANDLED;
}

void ReadingSettingsPage::scan_fonts()
{
  m_font_count = 0;
  int n = reading_settings_get_font_count();
  if (n > 20) n = 20;
  for (int i = 0; i < n; i++)
  {
    const char *nm = font_manager_get_name(i);
    if (!nm) nm = "内置";
    rt_strncpy(m_fonts[i], nm, sizeof(m_fonts[i]) - 1);
    m_fonts[i][sizeof(m_fonts[i]) - 1] = 0;
    m_font_count++;
  }
}

void ReadingSettingsPage::apply_frontlight(int id, int x)
{
  int M = Kk::MARGIN;
  int tx0 = M, tx1 = Kk::W - M;
  int pct = (x - tx0) * 100 / (tx1 - tx0);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  if (id == ID_COLD_SLIDER) ui_settings().cold = pct;
  else if (id == ID_WARM_SLIDER) ui_settings().warm = pct;
  else return;
  ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
}

void ReadingSettingsPage::onDragStart(UiApp &app, int id, int x, int y)
{
  (void)y;
  apply_frontlight(id, x);
  app.markDirty();
}
void ReadingSettingsPage::onDragMove(UiApp &app, int id, int x, int y)
{
  (void)y;
  apply_frontlight(id, x);
  app.markDirty();
}
void ReadingSettingsPage::onDragEnd(UiApp &app, int id, int x, int y)
{
  (void)y;
  apply_frontlight(id, x);
  ui_settings_save();
  app.markDirty();
}

UiEventResult ReadingSettingsPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    ui_reader_quiesce();
    reading_settings_commit(UiServices::renderer());
    ui_reader_mark_settings_changed();
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
