#include "reading_stats.h"

#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <dfs_posix.h>

#include "fs_guard.h"

#define STATS_FILE "/stats.cfg"

static int s_minutes = 0;
static int s_pages = 0;
static bool s_loaded = false;

static void stats_save(void)
{
    /* 根分区写满后 FAT 写入会断言崩机：空间不够就只留内存里的数 */
    if (!fs_guard_room(256u, 128u * 1024u))
        return;
    int fd = open(STATS_FILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return;
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "minutes=%d\npages=%d\n", s_minutes, s_pages);
    if (n > 0 && (size_t)n < sizeof(buf))
        write(fd, buf, n);
    close(fd);
}

void reading_stats_load(void)
{
    if (s_loaded)
        return;
    s_loaded = true;
    int fd = open(STATS_FILE, O_RDONLY);
    if (fd < 0)
        return;
    char buf[128];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return;
    buf[n] = '\0';
    const char *m = strstr(buf, "minutes=");
    const char *p = strstr(buf, "pages=");
    if (m) s_minutes = atoi(m + 8);
    if (p) s_pages = atoi(p + 6);
    if (s_minutes < 0) s_minutes = 0;
    if (s_pages < 0) s_pages = 0;
}

void reading_stats_add(int minutes, int pages)
{
    reading_stats_load();
    if (minutes > 0) s_minutes += minutes;
    if (pages > 0) s_pages += pages;
    stats_save();
}

int reading_stats_minutes(void)
{
    reading_stats_load();
    return s_minutes;
}

int reading_stats_pages(void)
{
    reading_stats_load();
    return s_pages;
}
