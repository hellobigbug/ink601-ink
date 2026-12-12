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
    char line[420];
    int n = rt_snprintf(line, sizeof(line), "%u|%u|%s|%s\n",
                        (unsigned)s_bm[i].section, (unsigned)s_bm[i].page,
                        s_bm[i].path, s_bm[i].title);
    write(fd, line, n);
  }
  close(fd);
}
}

void bookmarks_load(void)
{
  if (s_loaded) return;
  s_loaded = true;
  s_count = 0;
  int fd = open(CFG, O_RDONLY);
  if (fd < 0) return;
  char buf[4096];
  int n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0) return;
  buf[n] = '\0';
  char *line = buf;
  while (line && *line && s_count < MAX_BM)
  {
    char *nl = strchr(line, '\n');
    if (nl) *nl = '\0';
    char *p1 = strchr(line, '|');
    char *p2 = p1 ? strchr(p1 + 1, '|') : nullptr;
    char *p3 = p2 ? strchr(p2 + 1, '|') : nullptr;
    if (p1 && p2 && p3)
    {
      *p1 = *p2 = *p3 = '\0';
      BookmarkEntry &e = s_bm[s_count];
      memset(&e, 0, sizeof(e));
      e.section = (uint16_t)atoi(line);
      e.page = (uint16_t)atoi(p1 + 1);
      strncpy(e.path, p2 + 1, sizeof(e.path) - 1);
      strncpy(e.title, p3 + 1, sizeof(e.title) - 1);
      s_count++;
    }
    line = nl ? nl + 1 : nullptr;
  }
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

int bookmarks_find(const char *path, int section, int page)
{
  bookmarks_load();
  for (int i = 0; i < s_count; i++)
  {
    if (s_bm[i].section == section && s_bm[i].page == page && !strcmp(s_bm[i].path, path))
      return i;
  }
  return -1;
}

int bookmarks_toggle(const char *path, const char *title, int section, int page)
{
  bookmarks_load();
  int idx = bookmarks_find(path, section, page);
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
