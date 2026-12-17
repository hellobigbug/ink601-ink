#include "bookmarks.h"

#include <rtthread.h>
#include <string.h>
#include <stdlib.h>
#include <dfs_posix.h>

namespace
{
const int MAX_BM = 32;
const char *CFG = "/bookmarks.cfg";
BookmarkEntry s_bm[MAX_BM];
int s_count = 0;
bool s_loaded = false;

void save()
{
  int fd = open(CFG, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return;
  for (int i = 0; i < s_count; i++)
  {
    char line[440];
    int n = rt_snprintf(line, sizeof(line), "%u|%u|%lu|%s|%s\n",
                        (unsigned)s_bm[i].section, (unsigned)s_bm[i].page,
                        (unsigned long)s_bm[i].offset,
                        s_bm[i].path, s_bm[i].title);
    if (n > 0) write(fd, line, n);
  }
  close(fd);
}

/* 解析一行书签。新格式：章节|页|偏移|路径|标题；旧格式：章节|页|路径|标题。 */
void parse_line(char *line)
{
  if (s_count >= MAX_BM) return;
  char *p1 = strchr(line, '|');
  char *p2 = p1 ? strchr(p1 + 1, '|') : nullptr;
  char *p3 = p2 ? strchr(p2 + 1, '|') : nullptr;
  char *p4 = p3 ? strchr(p3 + 1, '|') : nullptr;
  if (!p1 || !p2 || !p3) return;

  BookmarkEntry &e = s_bm[s_count];
  memset(&e, 0, sizeof(e));
  e.section = (uint16_t)atoi(line);
  e.page = (uint16_t)atoi(p1 + 1);
  if (p4)
  {
    *p1 = *p2 = *p3 = *p4 = '\0';
    e.offset = (uint32_t)strtoul(p2 + 1, nullptr, 10);
    strncpy(e.path, p3 + 1, sizeof(e.path) - 1);
    strncpy(e.title, p4 + 1, sizeof(e.title) - 1);
  }
  else
  {
    /* 旧格式没有偏移列，按页码定位。 */
    *p1 = *p2 = *p3 = '\0';
    e.offset = 0;
    strncpy(e.path, p2 + 1, sizeof(e.path) - 1);
    strncpy(e.title, p3 + 1, sizeof(e.title) - 1);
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

int bookmarks_find(const char *path, int section, int page, uint32_t offset)
{
  bookmarks_load();
  for (int i = 0; i < s_count; i++)
  {
    if (s_bm[i].section != section || strcmp(s_bm[i].path, path)) continue;
    /* 旧书签没有偏移，只能按页码比对；新书签按偏移比对，避免大章节分段后页码重复。 */
    const bool same = s_bm[i].offset ? (s_bm[i].offset == offset) : (s_bm[i].page == page);
    if (same) return i;
  }
  return -1;
}

int bookmarks_toggle(const char *path, const char *title, int section, int page, uint32_t offset)
{
  bookmarks_load();
  int idx = bookmarks_find(path, section, page, offset);
  if (idx >= 0)
  {
    bookmarks_remove(idx);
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
