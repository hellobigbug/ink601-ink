#pragma once
#include <stdint.h>

// 书签存储（/bookmarks.cfg）：最多 32 条，按写入顺序保存。
struct BookmarkEntry
{
  char path[256];
  char title[100];
  uint16_t section;
  uint16_t page;
  /* 章节内正文偏移；大章节跨分段后页码会重复，书签必须靠它定位。
   * 旧格式没有这一列时为 0，按页码回退。 */
  uint32_t offset;
  /* 全书进度千分比（0..1000）。字号、行距、边距一改页码就变，
   * 书签显示和回跳都以内容位置为准；旧格式没有这一列时为 0。 */
  uint16_t permille;
};

void bookmarks_load(void);
int bookmarks_count(void);
const BookmarkEntry &bookmark_at(int index);
int bookmarks_find(const char *path, int section, int page, uint32_t offset = 0,
                   uint16_t permille = 0);
// 添加/取消当前页书签；返回 1=已添加 0=已移除 -1=失败
int bookmarks_toggle(const char *path, const char *title, int section, int page,
                     uint32_t offset = 0, uint16_t permille = 0);
void bookmarks_remove(int index);
/* 可撤销删除：删除立即落盘（断电不复活），同时在内存里留一份快照，
 * 5 秒内可 bookmarks_undo_remove() 按原下标插回、恢复原顺序。
 * 连续删除只保留最近一条快照（前一条即为定局），
 * bookmarks_undo_only_latest() 为真时界面须明示这一点。 */
bool bookmarks_remove_undoable(int index);
bool bookmarks_undo_remove(void);
/* 是否还有可撤销的删除（超时自动作废并返回 false）。 */
bool bookmarks_undo_pending(void);
bool bookmarks_undo_only_latest(void);
/* 作废撤销机会（超时/翻页/离开页面时调用；删除本身早已落盘）。 */
void bookmarks_undo_clear(void);
/* 删除或迁移某本书的全部书签。 */
void bookmarks_remove_path(const char *path);
void bookmarks_replace_path(const char *old_path, const char *new_path);
