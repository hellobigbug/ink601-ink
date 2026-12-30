#include "bookmarks.h"

#include <rtthread.h>
#include <string.h>
#include <stdlib.h>
#include <dfs_posix.h>
#include "fs_guard.h"

namespace
{
const int MAX_BM = 32;
#ifndef BOOKMARKS_CFG_PATH
#define BOOKMARKS_CFG_PATH "/bookmarks.cfg"   /* 宿主测试可改指临时文件 */
#endif
const char *CFG = BOOKMARKS_CFG_PATH;
BookmarkEntry s_bm[MAX_BM];
int s_count = 0;
bool s_loaded = false;

/* 删除撤销快照：只留最近一条。删除先落盘、撤销再插回落盘，
 * 5 秒窗口内断电/崩机也不会让已删书签复活。 */
const rt_tick_t UNDO_WINDOW_MS = 5000;
BookmarkEntry s_undo_entry;
int s_undo_index = -1;
rt_tick_t s_undo_at = 0;
bool s_undo_only_latest = false;   /* 本次快照顶替了上一条未撤销的删除 */

bool undo_expired()
{
  return s_undo_index >= 0 &&
         (rt_tick_t)(rt_tick_get_millisecond() - s_undo_at) >= UNDO_WINDOW_MS;
}

void save()
{
  /* 根分区写满后 FAT 写入会断言崩机：空间不够就放弃这次保存。 */
  if (!fs_guard_room(16u * 1024u, 128u * 1024u)) return;
  int fd = open(CFG, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return;
  for (int i = 0; i < s_count; i++)
  {
    char line[440];
    int n = rt_snprintf(line, sizeof(line), "%u|%u|%lu|%u|%s|%s\n",
                        (unsigned)s_bm[i].section, (unsigned)s_bm[i].page,
                        (unsigned long)s_bm[i].offset,
                        (unsigned)s_bm[i].permille,
                        s_bm[i].path, s_bm[i].title);
    if (n > 0) write(fd, line, n);
  }
  close(fd);
}

/* 解析一行书签。
 * 六段：章节|页|偏移|千分比|路径|标题
 * 五段：章节|页|偏移|路径|标题（旧）
 * 四段：章节|页|路径|标题（更旧，没有偏移） */
void parse_line(char *line)
{
  if (s_count >= MAX_BM) return;
    char *field[7];
    int n = 0;
    field[n++] = line;
    for (char *p = line; *p && n < 7; p++)
        if (*p == '|') { *p = '\0'; field[n++] = p + 1; }
    if (n < 4) return;

  BookmarkEntry &e = s_bm[s_count];
  memset(&e, 0, sizeof(e));
    e.section = (uint16_t)atoi(field[0]);
    e.page = (uint16_t)atoi(field[1]);
    if (n >= 6)
  {
        e.offset = (uint32_t)strtoul(field[2], nullptr, 10);
        e.permille = (uint16_t)strtoul(field[3], nullptr, 10);
        strncpy(e.path, field[4], sizeof(e.path) - 1);
        strncpy(e.title, field[5], sizeof(e.title) - 1);
    }
    else if (n == 5)
    {
        e.offset = (uint32_t)strtoul(field[2], nullptr, 10);
        strncpy(e.path, field[3], sizeof(e.path) - 1);
        strncpy(e.title, field[4], sizeof(e.title) - 1);
  }
  else
  {
    /* 旧格式没有偏移列，按页码定位。 */
    e.offset = 0;
        strncpy(e.path, field[2], sizeof(e.path) - 1);
        strncpy(e.title, field[3], sizeof(e.title) - 1);
  }
  s_count++;
}
}

void bookmarks_load(void)
{
  if (s_loaded) return;
  s_loaded = true;
  s_count = 0;
  int fd = open(CFG, O_RDONLY);
  if (fd < 0) return;

  /*
   * 按块读、按行解析：32 条书签每行可达 400 字节，整文件超过 12 KB，
   * 一次性读进定长缓冲会截断后半部分书签。
   */
  char chunk[256];
  char line[512];
  int used = 0;
  while (s_count < MAX_BM)
  {
    int n = read(fd, chunk, sizeof(chunk));
    if (n <= 0) break;
    for (int i = 0; i < n && s_count < MAX_BM; i++)
    {
      const char c = chunk[i];
      if (c == '\n')
      {
        line[used] = '\0';
        if (used > 0) parse_line(line);
        used = 0;
      }
      else if (used < (int)sizeof(line) - 1)
      {
        line[used++] = c;
      }
      /* 超长行直接丢弃尾部，避免溢出 */
    }
  }
  if (used > 0 && s_count < MAX_BM)
  {
    line[used] = '\0';
    parse_line(line);
  }
  close(fd);
}

int bookmarks_count(void)
{
  bookmarks_load();
  return s_count;
}

const BookmarkEntry &bookmark_at(int index)
{
  bookmarks_load();
  if (index < 0 || index >= s_count) index = 0;
  return s_bm[index];
}

int bookmarks_find(const char *path, int section, int page, uint32_t offset, uint16_t permille)
{
  bookmarks_load();
  for (int i = 0; i < s_count; i++)
  {
    if (s_bm[i].section != section || strcmp(s_bm[i].path, path)) continue;
        /* 新书签按正文偏移比对；没有偏移的旧书签按千分比，再没有才按页码。 */
        bool same;
        if (s_bm[i].offset) same = (s_bm[i].offset == offset);
        else if (s_bm[i].permille) same = (s_bm[i].permille == permille);
        else same = (s_bm[i].page == page);
    if (same) return i;
  }
  return -1;
}

int bookmarks_toggle(const char *path, const char *title, int section, int page,
                     uint32_t offset, uint16_t permille)
{
  bookmarks_load();
    int idx = bookmarks_find(path, section, page, offset, permille);
  if (idx >= 0)
  {
    /* 取消标记也是一次删除，同样给撤销机会。 */
    bookmarks_remove_undoable(idx);
    return 0;
  }
  if (s_count >= MAX_BM) return -1;
  BookmarkEntry &e = s_bm[s_count++];
  memset(&e, 0, sizeof(e));
  strncpy(e.path, path ? path : "", sizeof(e.path) - 1);
  strncpy(e.title, title ? title : "", sizeof(e.title) - 1);
  e.section = (uint16_t)(section < 0 ? 0 : section);
  e.page = (uint16_t)(page < 0 ? 0 : page);
  e.offset = offset;
    e.permille = permille;
  save();
  return 1;
}

void bookmarks_remove(int index)
{
  bookmarks_load();
  if (index < 0 || index >= s_count) return;
  for (int i = index; i + 1 < s_count; i++) s_bm[i] = s_bm[i + 1];
  s_count--;
  save();
}

bool bookmarks_remove_undoable(int index)
{
  bookmarks_load();
  if (index < 0 || index >= s_count) return false;
  s_undo_only_latest = (s_undo_index >= 0 && !undo_expired());
  s_undo_entry = s_bm[index];
  s_undo_index = index;
  s_undo_at = rt_tick_get_millisecond();
  bookmarks_remove(index);   /* 立即落盘，快照只管撤销 */
  return true;
}

bool bookmarks_undo_pending(void)
{
  bookmarks_load();
  if (undo_expired()) bookmarks_undo_clear();
  return s_undo_index >= 0;
}

bool bookmarks_undo_only_latest(void)
{
  return bookmarks_undo_pending() && s_undo_only_latest;
}

void bookmarks_undo_clear(void)
{
  s_undo_index = -1;
  s_undo_only_latest = false;
}

bool bookmarks_undo_remove(void)
{
  if (!bookmarks_undo_pending()) return false;
  if (s_count >= MAX_BM)
  {
    /* 删除后又添加满 32 条：插不回去，撤销作废（界面撤下撤销条）。 */
    bookmarks_undo_clear();
    return false;
  }
  int at = s_undo_index;
  if (at > s_count) at = s_count;
  for (int i = s_count; i > at; i--) s_bm[i] = s_bm[i - 1];
  s_bm[at] = s_undo_entry;
  s_count++;
  bookmarks_undo_clear();
  save();
  return true;
}

void bookmarks_remove_path(const char *path)
{
  bookmarks_load();
  if (!path || !path[0]) return;
  /* 整本书的书签都删了，撤销快照不能再把其中一条复活。 */
  if (s_undo_index >= 0 && !strcmp(s_undo_entry.path, path)) bookmarks_undo_clear();
  bool changed = false;
  for (int i = s_count - 1; i >= 0; --i)
  {
    if (strcmp(s_bm[i].path, path)) continue;
    for (int k = i; k + 1 < s_count; ++k) s_bm[k] = s_bm[k + 1];
    s_count--;
    changed = true;
  }
  if (changed) save();
}

void bookmarks_replace_path(const char *old_path, const char *new_path)
{
  bookmarks_load();
  if (!old_path || !new_path || !old_path[0] || !new_path[0]) return;
  if (s_undo_index >= 0 && !strcmp(s_undo_entry.path, old_path))
  {
    strncpy(s_undo_entry.path, new_path, sizeof(s_undo_entry.path) - 1);
    s_undo_entry.path[sizeof(s_undo_entry.path) - 1] = 0;
  }
  bool changed = false;
  for (int i = 0; i < s_count; ++i)
  {
    if (strcmp(s_bm[i].path, old_path)) continue;
    strncpy(s_bm[i].path, new_path, sizeof(s_bm[i].path) - 1);
    s_bm[i].path[sizeof(s_bm[i].path) - 1] = 0;
    changed = true;
  }
  if (changed) save();
}
