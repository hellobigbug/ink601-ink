#include "page_reader.h"

#include "page_menu.h"

#include "EpubList/EpubReader.h"
#include "Renderer/Renderer.h"

PageReader::PageReader(Renderer *renderer, EpubListItem &item)
    : m_renderer(renderer), m_item(item), m_reader(nullptr), m_loaded(false),
      m_partial_refresh(false), m_header_height(0), m_footer_height(0),
      m_partial_x(0), m_partial_y(0), m_partial_w(0), m_partial_h(0)
{
}

PageReader::~PageReader()
{
  delete m_reader;
  m_reader = nullptr;
}

void PageReader::enter(UiApp &app)
{
  app.resetMargins();

  if (!m_reader)
  {
    m_reader = new EpubReader(m_item, m_renderer);
  }
  if (!m_loaded)
  {
    // TODO: 集成层需保证文件系统已唤醒（旧 main 在收到按键后先 wakeup_filesystem）。
    // 另注：现有 load() 的返回值语义不明确，沿用 main.cpp 的做法忽略返回值。
    m_reader->load();
    m_loaded = true;
  }
}

void PageReader::leave(UiApp &app)
{
  app.resetMargins();
}

void PageReader::draw(UiApp &app, Renderer *renderer)
{
  app.resetMargins();

  const int lh = renderer->get_line_height();
  m_header_height = lh + 18;
  // EpubReader 首次 parse 时会 set_margin_bottom(line_height + 10)，
  // 这里与其保持一致，避免页脚区域抖动。
  m_footer_height = lh + 10;

  // 正文排版区：顶部让出状态栏(35) + 页眉，底部让出页脚
  renderer->set_margin_top(UiApp::STD_MARGIN_TOP + m_header_height);
  renderer->set_margin_left(UiApp::STD_MARGIN_LEFT);
  renderer->set_margin_right(UiApp::STD_MARGIN_RIGHT);
  renderer->set_margin_bottom(m_footer_height);

  if (m_reader)
  {
    // EpubReader::render() 会 clear_screen() 并可能内部 flush，
    // 正文/页码均由阅读引擎绘制；页眉页脚随后覆盖式绘制。
    m_reader->render();
  }
  else
  {
    renderer->clear_screen();
    drawPlaceholderBody(renderer);
  }

  // 页眉页脚使用绝对坐标，临时清空页边距
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  drawHeader(renderer);
  drawFooter(renderer);

  // 记录局刷区域（正文区，绝对坐标）
  m_partial_x = 0;
  m_partial_y = UiApp::STD_MARGIN_TOP + m_header_height;
  m_partial_w = renderer->get_page_width();
  int full_h = renderer->get_page_height();
  m_partial_h = full_h - m_partial_y - m_footer_height;
  if (m_partial_h < 0)
  {
    m_partial_h = 0;
  }

  app.resetMargins();
}

void PageReader::drawHeader(Renderer *renderer)
{
  const int page_w = renderer->get_page_width();
  const int y0 = UiApp::STD_MARGIN_TOP;

  renderer->fill_rect(0, y0, page_w, m_header_height, 255);

  const char *title = m_item.title[0] != '\0' ? m_item.title : m_item.path;
  renderer->draw_text(0, y0 + 2, title, true);

  char info[32];
  rt_snprintf(info, sizeof(info), "%d/%d",
              m_item.current_page + 1,
              m_item.pages_in_current_section > 0 ? m_item.pages_in_current_section : 1);
  int info_w = renderer->get_text_width(info);
  renderer->draw_text(page_w - info_w, y0 + 2, info, false, true);

  // TODO: 书名过长时会与右侧页码重叠，需要截断/省略号处理
  renderer->fill_rect(0, y0 + m_header_height - 2, page_w, 2, 0);
}

void PageReader::drawFooter(Renderer *renderer)
{
  const int page_w = renderer->get_page_width();
  const int page_h = renderer->get_page_height();
  const int y0 = page_h - m_footer_height;

  // 该区域会覆盖 EpubReader 自己绘制的“x页/y页”进度文本（页码已在页眉显示）
  renderer->fill_rect(0, y0, page_w, m_footer_height, 255);
  renderer->fill_rect(0, y0, page_w, 1, 150);

  char section[32];
  rt_snprintf(section, sizeof(section), "第 %d 节", m_item.current_section + 1);
  renderer->draw_text(0, y0 + 1, section, false, true);

  const char *hint = "SELECT 菜单  UPGLIDE 返回";
  int hint_w = renderer->get_text_width(hint, false, true);
  renderer->draw_text(page_w - hint_w, y0 + 1, hint, false, true);
}

void PageReader::drawPlaceholderBody(Renderer *renderer)
{
  const int lh = renderer->get_line_height();
  const int page_w = renderer->get_page_width();
  const int page_h = renderer->get_page_height();

  renderer->draw_text(0, 6, "文本渲染占位（EpubReader 未接入）", true);
  renderer->draw_text(0, 6 + lh + 4, "TODO: 接入 EpubReader 后由阅读引擎绘制正文", false, true);

  int y = (lh + 10) * 3;
  for (int i = 0; i < 12; i++)
  {
    if (y + lh > page_h)
    {
      break;
    }
    int w = page_w - (i % 3) * (page_w / 6);
    renderer->fill_rect(0, y, w, lh / 2, 200);
    y += lh + 12;
  }
}

void PageReader::openMenu(UiApp &app)
{
  PageMenu *menu = new PageMenu("阅读菜单");
  menu->setOverlay(true);
  // 关闭菜单 + 本阅读页，回到下面的页面（通常是书库）
  menu->addItem("返回书库", [](UiApp &ui) { ui.requestPop(2); });
  // TODO: 字号/字体/行距应走 reading_settings / font_manager，
  // 修改后需用 EpubReader::save_anchor / restore_by_anchor 保持阅读位置。
  menu->addItem("字号 +（TODO）", [](UiApp &) { rt_kprintf("[ui] TODO: font size +\n"); });
  menu->addItem("字号 -（TODO）", [](UiApp &) { rt_kprintf("[ui] TODO: font size -\n"); });
  menu->addItem("重新排版（TODO）", [](UiApp &) { rt_kprintf("[ui] TODO: relayout\n"); });
  menu->addBackItem("关闭菜单");
  app.push(menu);
}

UiEventResult PageReader::handleEvent(UiApp &app, UIAction action)
{
  switch (action)
  {
  case UP:
  case PREV_OPTION:
    if (!m_reader)
    {
      return UiEventResult::IGNORED;
    }
    m_reader->prev();
    m_partial_refresh = true;
    return UiEventResult::HANDLED;

  case DOWN:
  case NEXT_OPTION:
    if (!m_reader)
    {
      return UiEventResult::IGNORED;
    }
    m_reader->next();
    m_partial_refresh = true;
    return UiEventResult::HANDLED;

  case SELECT:
    openMenu(app);
    return UiEventResult::HANDLED;

  case UPGLIDE:
    // TODO: 旧固件中 UPGLIDE(长按) 用于半屏覆盖操作层；新 UI 暂映射为“返回”。
    return UiEventResult::POP;

  case SELECT_BOX:
    // TODO: 触控命中测试后再定位/翻页
    return UiEventResult::IGNORED;

  case NONE:
  default:
    return UiEventResult::IGNORED;
  }
}

UiRefreshMode PageReader::preferredRefresh() const
{
  return m_partial_refresh ? UiRefreshMode::PARTIAL : UiRefreshMode::FULL;
}

void PageReader::getPartialRect(int &x, int &y, int &width, int &height) const
{
  x = m_partial_x;
  y = m_partial_y;
  width = m_partial_w;
  height = m_partial_h;
}

void PageReader::onRefreshDone()
{
  m_partial_refresh = false;
}
