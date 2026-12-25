#include "ui_choice_page.h"

#include "Renderer/Renderer.h"
#include "kk_ui.h"

namespace
{
const int ID_CHOICE_BG = 9400;
const int ID_CHOICE_OPTION_BASE = 9401;
const int ID_CHOICE_CANCEL = 9499;
}

UiChoicePage::UiChoicePage(const char *title, const char *subtitle,
                           const UiChoiceOption *options, int count, int selected,
                           std::function<void(int)> on_pick)
    : m_title(title), m_subtitle(subtitle), m_options(options), m_count(count),
      m_selected(selected), m_on_pick(on_pick)
{
}

void UiChoicePage::draw(UiApp &app, Renderer *r)
{
  (void)app;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  ui_gray_begin();

  const int W = Kk::W, H = Kk::H;
  ui_dither_mask(r, 0, 0, W, H);
  g_ui_controls.add(0, 0, W, H, ID_CHOICE_BG, UI_CTL_TAP);

  bool has_description = false;
  for (int i = 0; i < m_count; ++i)
    if (m_options[i].description && m_options[i].description[0]) has_description = true;

  const int CW = 600, CX = (W - CW) / 2;
  const int oh = has_description ? 88 : 64;
  const int CH = 100 + m_count * (oh + 12) + 74;
  const int CY = 493 - CH / 2;
  Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
  ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);

  Kk::text(r, CX + 32, CY + 26, m_title ? m_title : "选择", 28, true, Kk::INK);
  if (m_subtitle && m_subtitle[0])
    Kk::text(r, CX + 32, CY + 62, m_subtitle, 18, false, Kk::G_SUB);

  const int ox = CX + 32, ow = CW - 64;
  for (int i = 0; i < m_count; ++i)
  {
    const int oy = CY + 100 + i * (oh + 12);
    const bool selected = i == m_selected;
    if (selected) Kk::fill(r, ox, oy, ow, oh, 16, Kk::G_ACCENT);
    else
    {
      Kk::fill(r, ox, oy, ow, oh, 16, Kk::PAPER);
      ui_round_stroke(r, ox, oy, ow, oh, 16, 2, Kk::INK);
    }
    if (selected) Kk::text_crisp(r, ox + 22, oy + 20, m_options[i].label, 22, true, Kk::PAPER);
    else Kk::text(r, ox + 22, oy + 20, m_options[i].label, 22, true, Kk::INK);
    if (has_description && m_options[i].description)
      Kk::text_fit(r, ox + 22, oy + 52, ow - 64, m_options[i].description, 17, false,
                   selected ? Kk::PAPER : Kk::G_SUB);
    if (selected) Kk::icon(r, Kk::IC_CHECK, ox + ow - 30, oy + 22, 20, Kk::PAPER);
    g_ui_controls.add(ox, oy, ow, oh, ID_CHOICE_OPTION_BASE + i, UI_CTL_TAP);
  }

  Kk::text_c(r, W / 2, CY + CH - 58, "取消", 20, false, Kk::G_MUTE);
  g_ui_controls.add(ox, CY + CH - 70, ow, 52, ID_CHOICE_CANCEL, UI_CTL_TAP);
  ui_gray_end();
}

UiEventResult UiChoicePage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture;
  (void)x;
  (void)y;
  if (id == ID_CHOICE_BG || id == ID_CHOICE_CANCEL)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id >= ID_CHOICE_OPTION_BASE && id < ID_CHOICE_OPTION_BASE + m_count)
  {
    const int pick = id - ID_CHOICE_OPTION_BASE;
    if (m_on_pick) m_on_pick(pick);
    app.requestPop(1);
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult UiChoicePage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::HANDLED;
}
