#include "overlay_reader_toolbar.h"

#include <rtthread.h>
#include <stdio.h>

#include "page_reader.h"
#include "page_reading_settings.h"
#include "reading_settings.h"
#include "epub_screen.h"
#include "EpubList/EpubReader.h"
#include "Renderer/Renderer.h"
#include "ui_board.h"

extern EpubListState epub_list_state;

namespace
{
  const int ID_BG = 802;
  const int ID_BACK = 800;
  const int ID_CLOSE = 801;
  const int ID_SIZE_MINUS = 810, ID_SIZE_PLUS = 811;
  const int ID_SPACING_MINUS = 812, ID_SPACING_PLUS = 813;
  const int ID_MARGIN_MINUS = 814, ID_MARGIN_PLUS = 815;
  const int ID_BOLD_MINUS = 816, ID_BOLD_PLUS = 817;
  const int ID_FONT = 820;
  const int ID_SEG_BASE = 830;   // 830..833
  const int ID_FULL = 840, ID_JUMP = 841, ID_MORE = 842;

  const int PANEL_Y = 624;
  const int SEG_VALUES[4] = {-1, 5, 10, 0};
  const char *SEG_LABELS[4] = {"极速", "每5次", "每10次", "每次"};

  void draw_stepper(Renderer *r, int cx, int y, const char *label, const char *value,
                    int minus_id, int plus_id)
  {
    const int lh = r->get_line_height();
    ui_text(r, cx, y + (48 - lh) / 2, label, true);
    ui_round_stroke(r, cx + 120, y, 48, 48, UiTheme::RADIUS, 2);
    int mw = r->get_text_width("-");
    ui_text(r, cx + 120 + (48 - mw) / 2, y + (48 - lh) / 2, "-");
    int vw = r->get_text_width(value);
    ui_text(r, cx + 172 + (72 - vw) / 2, y + (48 - lh) / 2, value);
    ui_round_stroke(r, cx + 252, y, 48, 48, UiTheme::RADIUS, 2);
    int pw = r->get_text_width("+");
    ui_text(r, cx + 252 + (48 - pw) / 2, y + (48 - lh) / 2, "+");
    g_ui_controls.add(cx + 120, y, 48, 48, minus_id, UI_CTL_TAP);
    g_ui_controls.add(cx + 252, y, 48, 48, plus_id, UI_CTL_TAP);
  }
}

ReaderToolbarPage::ReaderToolbarPage(PageReader *readerPage) : m_page(readerPage) {}

int ReaderToolbarPage::fontBold() const
{
  return reading_settings_get_bold();   /* 与阅读页同字重，避免来回清缓存 */
}

int ReaderToolbarPage::uiFontSize() const
{
  return reading_settings_get_size();   /* 与阅读页同字号，避免正文回流/跳字 */
}

float ReaderToolbarPage::uiLineSpacing() const
{
  return reading_settings_get_spacing() / 10.0f;
}

void ReaderToolbarPage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  const int W = UiTheme::SCREEN_W;
  const int H = UiTheme::SCREEN_H;
  const int lh = renderer->get_line_height();

  // 白色面板 + 顶部拖手柄
  ui_gray_begin();
  renderer->fill_rect(0, PANEL_Y, W, H - PANEL_Y, 255);
  /* 3px 黑线换成 64×6 拖手柄：与快捷面板同一套「底部抽屉」语言 */
  renderer->needs_gray(UiTheme::G_HAIR);
  ui_round_fill(renderer, W / 2 - 32, PANEL_Y + 10, 64, 6, 3, UiTheme::G_HAIR);
  g_ui_controls.add(0, 0, W, PANEL_Y, ID_BG, UI_CTL_TAP);

  // 头部：圆形返回键 / 书名 / 关闭
  {
    const int cy = 664, rr = 24, bx = UiTheme::MARGIN;
    renderer->fill_circle(bx + rr, cy, rr, 255);
    ui_round_stroke(renderer, bx, cy - rr, rr * 2, rr * 2, rr, 2);
    /* 左向 chevron：两笔 3px 斜线 */
    for (int i = 0; i < 9; i++)
    {
      renderer->fill_rect(bx + rr - 9 + i, cy - 2 - i, 3, 3, 0);
      renderer->fill_rect(bx + rr - 9 + i, cy + 2 + i, 3, 3, 0);
    }
    ui_text(renderer, bx + rr * 2 + 12, cy - lh / 2, "书架");
    g_ui_controls.add(bx, cy - rr, rr * 2 + 12 + renderer->get_text_width("书架"),
                      rr * 2, ID_BACK, UI_CTL_TAP);
  }

  int idx = m_page ? m_page->bookIndex() : -1;
  if (idx >= 0 && idx < epub_list_state.num_epubs)
  {
    const char *title = epub_list_state.epub_list[idx].title;
    int max_w = W - 2 * 190;
    char buf[64];
    int n = 0, last_ok = 0;
    while (title[n] && n < (int)sizeof(buf) - 4)
    {
      unsigned char c = (unsigned char)title[n];
      int len = 1;
      if ((c & 0xE0) == 0xC0) len = 2;
      else if ((c & 0xF0) == 0xE0) len = 3;
      else if ((c & 0xF8) == 0xF0) len = 4;
      if (n + len >= (int)sizeof(buf) - 4) break;
      memcpy(buf + n, title + n, len);
      n += len;
      buf[n] = '\0';
      if (renderer->get_text_width(buf) > max_w) { buf[last_ok] = '\0'; break; }
      last_ok = n;
    }
    int tw = renderer->get_text_width(buf);
    ui_text_gray(renderer, W / 2 - tw / 2, 640 + (48 - lh) / 2, buf, false, UiTheme::GRAY_TEXT);
  }
  ui_ring_button(renderer, W - 52, 664, 24, "×");
  g_ui_controls.add(W - 76, 640, 48, 48, ID_CLOSE, UI_CTL_TAP);

  // 步进器两行
  char vb[24];
  rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_size());
  draw_stepper(renderer, UiTheme::MARGIN, 704, "字号", vb, ID_SIZE_MINUS, ID_SIZE_PLUS);
  rt_snprintf(vb, sizeof(vb), "%.1f", reading_settings_get_spacing() / 10.0f);
  draw_stepper(renderer, 400, 704, "行距", vb, ID_SPACING_MINUS, ID_SPACING_PLUS);
  rt_snprintf(vb, sizeof(vb), "%d", reading_settings_get_margin());
  draw_stepper(renderer, UiTheme::MARGIN, 768, "边距", vb, ID_MARGIN_MINUS, ID_MARGIN_PLUS);
  static const char *kBoldNames[3] = {"细", "中", "粗"};
  int b = reading_settings_get_bold();
  draw_stepper(renderer, 400, 768, "字重", kBoldNames[b >= 0 && b <= 2 ? b : 0],
               ID_BOLD_MINUS, ID_BOLD_PLUS);

  // 字体切换行
  ui_text(renderer, UiTheme::MARGIN, 832 + (48 - lh) / 2, "字体", true);
  ui_round_stroke(renderer, 128, 832, W - UiTheme::MARGIN - 128, 48, UiTheme::R_MD, 2);
  const char *fn = reading_settings_get_font_name();
  char fbuf[48];
  rt_snprintf(fbuf, sizeof(fbuf), "%s  ▸", fn ? fn : "内置");
  ui_text(renderer, 152, 832 + (48 - lh) / 2, fbuf);
  g_ui_controls.add(128, 832, W - UiTheme::MARGIN - 128, 48, ID_FONT, UI_CTL_TAP);

  // 刷新模式分段直选（浅灰容器 + 深灰实心当前项）
  int cur = screen_get_full_refresh_period();
  int seg_x = UiTheme::MARGIN, seg_w = (W - UiTheme::MARGIN * 2) / 4;
  renderer->needs_gray(UiTheme::G_CARD);
  ui_round_fill(renderer, seg_x, 892, seg_w * 4, 52, UiTheme::R_MD, UiTheme::G_CARD);
  for (int i = 0; i < 4; i++)
  {
    int x = seg_x + i * seg_w;
    bool sel = (SEG_VALUES[i] == cur);
    if (sel)
    {
      renderer->needs_gray(UiTheme::G_ACCENT);
      ui_round_fill(renderer, x + 3, 895, seg_w - 6, 46, UiTheme::R_MD, UiTheme::G_ACCENT);
    }
    int tw = renderer->get_text_width(SEG_LABELS[i], sel);
    renderer->set_text_fg(sel ? 15 : 0);
    ui_text(renderer, x + (seg_w - tw) / 2, 892 + (52 - lh) / 2, SEG_LABELS[i], sel);
    renderer->set_text_fg(0);
    g_ui_controls.add(x, 892, seg_w, 52, ID_SEG_BASE + i, UI_CTL_TAP);
  }

  // 动作行：全刷 / 跳页 / 更多
  int aw = (W - UiTheme::MARGIN * 2 - 32) / 3;
  const char *acts[3] = {"全刷", "跳页", "更多设置"};
  int aids[3] = {ID_FULL, ID_JUMP, ID_MORE};
  for (int i = 0; i < 3; i++)
  {
    int x = UiTheme::MARGIN + i * (aw + 16);
    ui_round_stroke(renderer, x, 956, aw, 48, UiTheme::R_MD, 2);
    int tw = renderer->get_text_width(acts[i]);
    ui_text(renderer, x + (aw - tw) / 2, 956 + (48 - lh) / 2, acts[i]);
    g_ui_controls.add(x, 956, aw, 48, aids[i], UI_CTL_TAP);
  }

  ui_gray_end();
}

UiEventResult ReaderToolbarPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  Renderer *r = UiServices::renderer();
  bool relayout = false;

  switch (id)
  {
  case ID_BG:
  case ID_CLOSE:
    app.requestPop(1);
    return UiEventResult::HANDLED;
  case ID_BACK:
    app.requestPop(2);   /* 工具栏 + 阅读页 → 书架 */
    return UiEventResult::HANDLED;
  case ID_SIZE_MINUS:    reading_settings_step_size(-1); relayout = true; break;
  case ID_SIZE_PLUS:     reading_settings_step_size(1); relayout = true; break;
  case ID_SPACING_MINUS: reading_settings_step_spacing(-1); relayout = true; break;
  case ID_SPACING_PLUS:  reading_settings_step_spacing(1); relayout = true; break;
  case ID_MARGIN_MINUS:  reading_settings_step_margin(-1); relayout = true; break;
  case ID_MARGIN_PLUS:   reading_settings_step_margin(1); relayout = true; break;
  case ID_BOLD_MINUS:    reading_settings_step_bold(-1); relayout = true; break;
  case ID_BOLD_PLUS:     reading_settings_step_bold(1); relayout = true; break;
  case ID_FONT:          reading_settings_step_font(1); relayout = true; break;
  case ID_FULL:
    ui_board_epd_request_full();
    app.markDirty();
    return UiEventResult::HANDLED;
  case ID_JUMP:
    app.requestPop(1);
    if (m_page) m_page->startJumpOverlay();
    return UiEventResult::HANDLED;
  case ID_MORE:
    app.push(new ReadingSettingsPage(reading_settings_get_size()));
    return UiEventResult::HANDLED;
  default:
    if (id >= ID_SEG_BASE && id < ID_SEG_BASE + 4)
    {
      screen_set_full_refresh_period(SEG_VALUES[id - ID_SEG_BASE]);
      ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  if (relayout)
  {
    /* P0-2：先可靠停排版线程（阻塞确认退出），再 commit 改字体/清缓存，
     * 避免 cache_clear 与后台排版并发；随后按锚点重建排版。 */
    if (m_page) m_page->quiesceLayout();
    reading_settings_commit(r);
    if (m_page) m_page->rebuildWithAnchor();
    app.markDirty();
  }
  return UiEventResult::HANDLED;
}

UiEventResult ReaderToolbarPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}