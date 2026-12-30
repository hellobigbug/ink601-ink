#include "ui_choice_page.h"

#include "Renderer/Renderer.h"
#include "kk_ui.h"

namespace
{
const int ID_CHOICE_BACK = 9400;   /* 页眉返回（原全屏兜底热区 id，整页后作返回） */
const int ID_CHOICE_OPTION_BASE = 9401;
const int ID_CHOICE_CANCEL = 9499;
/* 整页行高 80：页眉下 168..968 最多 10 行（字体选择正好 10 项）。 */
const int kMaxOptions = 10;
}

UiChoicePage::UiChoicePage(const char *title, const char *subtitle,
                           const UiChoiceOption *options, int count, int selected,
                           std::function<void(int)> on_pick)
    : m_title(title), m_subtitle(subtitle), m_options(options),
      m_count(count > kMaxOptions ? kMaxOptions : count),
      m_selected(selected), m_on_pick(on_pick)
{
}

void UiChoicePage::draw(UiApp &app, Renderer *r)
{
  (void)app;
  Kk::page_background(r);   /* 全屏纸白，无 backdrop 暗化 */
  ui_gray_begin();

  const int y0 = Kk::full_page_header(r, m_title ? m_title : "选择", ID_CHOICE_BACK,
                                      m_subtitle);
  for (int i = 0; i < m_count; ++i)
  {
    Kk::full_page_choice(r, y0 + i * Kk::ROW_H, m_options[i].label,
                         m_options[i].description, i == m_selected,
                         ID_CHOICE_OPTION_BASE + i, i + 1 < m_count);
  }
  /* 选项少时底部留取消整行；10 项满屏时只靠页眉返回/右滑，不挤压行高。 */
  const int cancel_y = y0 + m_count * Kk::ROW_H;
  if (cancel_y + Kk::ROW_H <= Kk::SAFE_BOTTOM)
    Kk::full_page_action(r, cancel_y, "取消", ID_CHOICE_CANCEL, false, false, false);
  ui_gray_end();
}

UiEventResult UiChoicePage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture;
  (void)x;
  (void)y;
  if (id == ID_CHOICE_BACK || id == ID_CHOICE_CANCEL)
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
