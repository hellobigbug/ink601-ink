#pragma once

#include <stdint.h>

const int MAX_EPUB_LIST_SIZE = 20;
const int MAX_PATH_SIZE = 256;
const int MAX_TITLE_SIZE = 100;

// nice and simple state that can be persisted easily
typedef struct
{
  char path[MAX_PATH_SIZE];//存储 EPUB 文件的路径
  char title[MAX_TITLE_SIZE];//存储 EPUB 文件的标题
  uint16_t current_section;//记录当前阅读的章节编号（从0开始）
  uint16_t current_page;//记录当前章节内的页码（从0开始）
  uint16_t pages_in_current_section;//记录当前章节总共有多少页
  /* 章节内规范化正文偏移。大章节按分段加载后页码会在分段内重复，
   * 恢复进度必须靠这一项；旧进度没有它时为 0，等价于章首。 */
  uint32_t current_offset;
  /* 全书进度千分比（0..1000），离开阅读页时由会话按内容位置算出。
   * 书架显示用；未在本次开机打开过的书为 0。 */
  uint16_t progress_permille;
  /* 全书章节数；0 表示未知（本次开机还没打开过、也没有旧记录）。
   * 只有一章的书在书架上不再写「第 1 章」，避免把不分章节的书当成章节书。 */
  uint16_t total_sections;
} EpubListItem;

// this is held in the RTC memory
typedef struct
{
  int previous_rendered_page;
  int previous_selected_item;
  int selected_item;
  int num_epubs;
  bool is_loaded;
  EpubListItem epub_list[MAX_EPUB_LIST_SIZE];
} EpubListState;

// this is held in the RTC memory
typedef struct
{
  int previous_rendered_page;//记录当前选中的目录项索引
  int previous_selected_item;//记录上一次选中的目录项索引
  int selected_item;//记录上次渲染的页面索引
} EpubTocState;
