#include "EpubList.h"
#include <string.h>
#include <strings.h>


#ifndef UNIT_TEST
  #include <rtdbg.h>
#else
  #define rt_thread_delay(t)
  #define LOG_E(args...)
  #define LOG_I(args...)
  #define LOG_D(args...)
#endif
#include "epub_mem.h"
extern "C" int book_epub_metadata_cached(const char *path, char *title, size_t title_cap,
                                         char *author, size_t author_cap);
static const char *TAG = "PUBLIST";

#define PADDING 20
#define EPUBS_PER_PAGE 4  

void EpubList::next()
{
  if (state.num_epubs == 0) return;
  // 正常切换到下一个电子书项
  if (state.selected_item >= 0 && state.selected_item < state.num_epubs - 1)
    state.selected_item++;
  else
    state.selected_item = 0;
}

void EpubList::prev()
{
  if (state.num_epubs == 0) return;
  if (state.selected_item <= 0)
    state.selected_item = state.num_epubs - 1;
  else
    state.selected_item--;
}

void EpubList::switch_book(int target_index)
{
  if (state.num_epubs == 0) return;
  if (target_index < 0 || target_index >= state.num_epubs)
    return;
  state.selected_item = target_index;
}


/* 只在已知书库目录内递归：书籍常放在 Documents/ 等子目录，旧实现只扫一层导致书架为空。
 * 但整张 TF 卡有 Android/Pictures/Music 等巨树，全量递归会在 show_busy 漏斗下卡死，
 * 所以仅对白名单目录名下探，其余目录一律不进入。 */
static bool is_book_dir(const char *name)
{
  static const char *kDirs[] = {"Documents", "Books", "books", "book", "Book",
                                "Ebooks", "ebooks", "电子书", "书籍", "小说", "下载", "Download"};
  for (unsigned i = 0; i < sizeof(kDirs) / sizeof(kDirs[0]); i++)
    if (strcmp(name, kDirs[i]) == 0) return true;
  return false;
}

void EpubList::scan_dir(const std::string &base, int depth)
{
  if (depth > 2 || state.num_epubs >= MAX_EPUB_LIST_SIZE) return;
  DIR *dir = opendir(base.c_str());
  if (!dir) return;
  struct dirent *ent;
  std::string prefix = (base == "/") ? "/" : base + "/";
  while ((ent = readdir(dir)) != NULL)
  {
    if (ent->d_name[0] == '.') continue;   /* 隐藏文件/目录 */
    if (ent->d_type == DT_DIR)
    {
      if (is_book_dir(ent->d_name))
        scan_dir(prefix + ent->d_name, depth + 1);
      if (state.num_epubs >= MAX_EPUB_LIST_SIZE) break;
      continue;
    }
    int name_length = strlen(ent->d_name);
    int stem_length = 0;
    if (name_length > 5 && strcasecmp(ent->d_name + name_length - 5, ".epub") == 0)
      stem_length = name_length - 5;
    else if (name_length > 4 && strcasecmp(ent->d_name + name_length - 4, ".txt") == 0)
      stem_length = name_length - 4;
    else
      continue;
    if (state.num_epubs >= MAX_EPUB_LIST_SIZE)
    {
      ulog_e(TAG, "Too many epubs, max is %d", MAX_EPUB_LIST_SIZE);
      break;
    }
    /* 快速扫描：只登记文件名，不在扫描阶段解包 EPUB。
     * TF 卡逐扇区读很慢/会超时，逐本 Epub::load 会让扫描卡几十秒。
     * 书名先用文件名（去掉 .epub），封面/元数据在后台按需提取。 */
    {
      bool dup = false;
      for (int k = 0; k < state.num_epubs; k++)
      {
        if (!strcmp(state.epub_list[k].path, (prefix + ent->d_name).c_str()))
        {
          dup = true;
          break;
        }
      }
      if (!dup)
      {
        EpubListItem &slot = state.epub_list[state.num_epubs];
        /* 扫描结果会整块覆盖书架状态，这里必须清零：否则新发现的书会继承
         * 上一次扫描遗留的进度与百分比。 */
        memset(&slot, 0, sizeof(slot));
        std::string full = prefix + ent->d_name;
        strncpy(slot.path, full.c_str(), MAX_PATH_SIZE - 1);
        slot.path[MAX_PATH_SIZE - 1] = '\0';
        std::string base = ent->d_name;
        if (stem_length > 0 && (int)base.size() > stem_length) base.resize((size_t)stem_length);
        strncpy(slot.title, base.c_str(), MAX_TITLE_SIZE - 1);
        slot.title[MAX_TITLE_SIZE - 1] = '\0';
        /* EPUB 内嵌书名优先于文件名（只查已缓存元数据，扫描阶段不解包）。 */
        if (stem_length > 0 && strcasecmp(ent->d_name + name_length - 5, ".epub") == 0)
        {
          char meta_title[MAX_TITLE_SIZE] = {0};
          char author[64];
          if (book_epub_metadata_cached(slot.path, meta_title, sizeof(meta_title),
                                        author, sizeof(author)) == 0 && meta_title[0])
          {
            strncpy(slot.title, meta_title, MAX_TITLE_SIZE - 1);
            slot.title[MAX_TITLE_SIZE - 1] = '\0';
          }
        }
        state.num_epubs++;
      }
    }
  }
  closedir(dir);
}

bool EpubList::load(const char *path)
{
  renderer->show_busy();
  // trigger a proper redraw
  state.previous_rendered_page = -1;
  // read in the list of epubs (append mode: multiple roots e.g. / and /sdcard)
  if (!state.is_loaded)
  {
    state.num_epubs = 0;
    /* New-3：重扫清槽位进度，避免新书继承同索引旧书位置 */
    for (int i = 0; i < MAX_EPUB_LIST_SIZE; i++)
    {
      state.epub_list[i].current_section = 0;
      state.epub_list[i].current_page = 0;
      state.epub_list[i].pages_in_current_section = 0;
      state.epub_list[i].current_offset = 0;
      state.epub_list[i].progress_permille = 0;
      state.epub_list[i].total_sections = 0;
    }
  }
  if (state.num_epubs < MAX_EPUB_LIST_SIZE)
  {
    DIR *probe = opendir(path);
    if (!probe)
    {
      if (strcmp(path, "/") != 0) return false;   /* optional root (TF) absent: quiet */
      renderer->clear_screen();
      uint16_t y = renderer->get_page_height()/2-80;
      renderer->show_img(18, y+41, warning_width, warning_height, warning_data);
      const char * warning = "Storage unavailable";
      renderer->draw_rect(1, y, renderer->get_text_width(warning, true, false)+150, 115, 68);
      renderer->draw_text_box(warning, warning_width+25, y+4, renderer->get_page_width(), 80, true, false);
      perror("");
      renderer->flush_display();
      ulog_e(TAG, "Could not open directory %s", path);
      /* 不再 RT_ASSERT/延时：扫描失败只返回空书架，不能让整个系统崩溃。 */
      return false;
    }
    closedir(probe);
    scan_dir(path, 0);
    std::sort(
        state.epub_list,
        state.epub_list + state.num_epubs,
        [](const EpubListItem &a, const EpubListItem &b)
        {
          return strcmp(a.title, b.title) < 0;
        });
  }
  // sanity check our state
  if (state.selected_item >= state.num_epubs)
  {
    state.selected_item = 0;
    state.previous_rendered_page = -1;
    state.previous_selected_item = -1;
  }
  state.is_loaded = true;
  return true;
}

void EpubList::render()
{
  ulog_d(TAG, "Rendering EPUB list");
  // what page are we on?
  int current_page = state.selected_item / EPUBS_PER_PAGE;
  // 计算单元格高度，并为底部按钮预留区域与底部间距
  const int bottom_area_height = 100; // 底部三按钮区域高度
  const int bottom_margin = 30;       // 与屏幕底部的间距
  int cell_height = (renderer->get_page_height() - bottom_area_height - bottom_margin) / EPUBS_PER_PAGE;
  ulog_d(TAG, "Cell height is %d", cell_height);
  int start_index = current_page * EPUBS_PER_PAGE;
  int ypos = 0;
  // starting a fresh page or rendering from scratch?
  ulog_i(TAG, "Current page is %d, previous page %d, redraw=%d", current_page, state.previous_rendered_page, m_needs_redraw);
  if (current_page != state.previous_rendered_page || m_needs_redraw)
  {
    m_needs_redraw = false;
    renderer->show_busy();
    renderer->clear_screen();
    state.previous_selected_item = -1;
    // trigger a redraw of the items
    state.previous_rendered_page = -1;
  }
  for (int i = start_index; i < start_index + EPUBS_PER_PAGE && i < state.num_epubs; i++)
  {
    
    // do we need to draw a new page of items?
    if (current_page != state.previous_rendered_page)
    {
      ulog_i(TAG, "Rendering item %d", i);
      Epub *epub = new Epub(state.epub_list[i].path);
      epub->load();
      // draw the cover page
      int image_xpos = PADDING;
      int image_ypos = ypos + PADDING;
      int image_height = cell_height - PADDING * 2;
      int image_width = 2 * image_height / 3;
      size_t image_data_size = 0;
      uint8_t *image_data = epub->get_item_contents(epub->get_cover_image_item(), &image_data_size);
      renderer->draw_image(epub->get_cover_image_item(), image_data, image_data_size, image_xpos, image_ypos, image_width, image_height);
      epub_mem_free(image_data);
      // draw the title
      int text_xpos = image_xpos + image_width + PADDING;
      int text_ypos = ypos + PADDING / 2;
      int text_width = renderer->get_page_width() - (text_xpos + PADDING);
      int text_height = cell_height - PADDING * 2;
      // use the text block to layout the title
      TextBlock *title_block = new TextBlock(LEFT_ALIGN);
      title_block->add_span(state.epub_list[i].title, false, false);
      title_block->layout(renderer, epub, text_width);
      // work out the height of the title
      int title_height = title_block->line_breaks.size() * renderer->get_line_height();
      // center the title in the cell
      int y_offset = title_height < text_height ? (text_height - title_height) / 2 : 0;
      // draw each line of the title making sure we don't run over the cell
      for (int i = 0; i < title_block->line_breaks.size() && y_offset + renderer->get_line_height() < text_height; i++)
      {
        title_block->render(renderer, i, text_xpos, text_ypos + y_offset);
        y_offset += renderer->get_line_height();
      }
       // 计算整体区域范围
    int area_start_x = image_xpos;
    int area_start_y = image_ypos;
    int area_end_x = std::max(image_xpos + image_width, text_xpos + text_width);
    int area_end_y = std::max(image_ypos + image_height, text_ypos + title_height);
    
      delete title_block;
      delete epub;
    }

    // clear the selection box around the previous selected item
    if (state.previous_selected_item == i)
    {
      for (int i = 0; i < 5; i++)
      {
        renderer->draw_rect(i, ypos + PADDING / 2 + i, renderer->get_page_width() - 2 * i, cell_height - PADDING - 2 * i, 255);
      }
    }
    // 当不处于底部按钮选择模式时，绘制列表高亮
    // 若处于底部模式，则擦除列表高亮，避免同时双高亮
    if (!m_bottom_mode)
    {
      if (state.selected_item == i)
      {
        for (int line = 0; line < 5; line++)
        {
          renderer->draw_rect(line, ypos + PADDING / 2 + line, renderer->get_page_width() - 2 * line, cell_height - PADDING - 2 * line, 0);
        }
      }
    }
    else
    {
      if (state.selected_item == i)
      {
        // 擦除之前的黑色高亮边框
        for (int line = 0; line < 5; line++)
        {
          renderer->draw_rect(line, ypos + PADDING / 2 + line, renderer->get_page_width() - 2 * line, cell_height - PADDING - 2 * line, 255);
        }
      }
    }
    ypos += cell_height;
  }
  state.previous_selected_item = state.selected_item;
  state.previous_rendered_page = current_page;
  // 绘制底部三按钮区域
  int page_w = renderer->get_page_width();
  int page_h = renderer->get_page_height();
  int area_y = page_h - bottom_area_height - bottom_margin;
  // 背景
  renderer->fill_rect(0, area_y, page_w, bottom_area_height, 255);
  // 三个等宽按钮
  int btn_gap = 10;
  int btn_w = (page_w - btn_gap * 4) / 3;
  int btn_h = 80;
  int btn_y = area_y + (bottom_area_height - btn_h) / 2;
  int btn_x0 = btn_gap;                    // 上一页
  int btn_x1 = btn_gap * 2 + btn_w;        // 主页面
  int btn_x2 = btn_gap * 3 + btn_w * 2;    // 下一页

  // 高亮边框：当处于底部模式时，高亮当前选择
  auto draw_button = [&](int x, const char* text, bool selected)
  {
    if (selected)
    {
      // 加粗描边，表示选中
      for (int i = 0; i < 5; ++i)
      {
        renderer->draw_rect(x + i, btn_y + i, btn_w - 2 * i, btn_h - 2 * i, 0);
      }
    }
    else
    {
      // 非选中用细描边
      renderer->draw_rect(x, btn_y, btn_w, btn_h, 68);
    }
    int t_w = renderer->get_text_width(text);
    int t_h = renderer->get_line_height();
    int tx = x + (btn_w - t_w) / 2;
    int ty = btn_y + (btn_h - t_h) / 2;
    renderer->draw_text(tx, ty, text, false, true);
  };

  draw_button(btn_x0, "上一页", m_bottom_mode && m_bottom_idx == 0);
  draw_button(btn_x1, "主页面", m_bottom_mode && m_bottom_idx == 1);
  draw_button(btn_x2, "下一页", m_bottom_mode && m_bottom_idx == 2);

}
