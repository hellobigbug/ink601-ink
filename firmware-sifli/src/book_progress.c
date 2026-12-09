#include <rtthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <dfs_posix.h>

#include "book_progress.h"

#define PROGRESS_FILE "/progress.cfg"
#define PROGRESS_BUF_SIZE 8192

static char s_buf[PROGRESS_BUF_SIZE];

void book_progress_save(const book_progress_entry *entries, int count, const char *last_path)
{
    int len = 0;
    int i;

    if (count <= 0)
        return;
    if (count > BOOK_PROGRESS_MAX_BOOKS)
        count = BOOK_PROGRESS_MAX_BOOKS;

    if (last_path && last_path[0])
    {
        len += snprintf(s_buf + len, sizeof(s_buf) - len, "last=%s\n", last_path);
    }
    for (i = 0; i < count && len < (int)sizeof(s_buf) - 80; i++)
    {
        if (!entries[i].path[0])
            continue;
        len += snprintf(s_buf + len, sizeof(s_buf) - len, "%s\t%u\t%u\n",
                        entries[i].path,
                        (unsigned)entries[i].current_section,
                        (unsigned)entries[i].current_page);
    }

    int fd = open(PROGRESS_FILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
    {
        rt_kprintf("[progress] open for write failed\n");
        return;
    }
    write(fd, s_buf, len);
    close(fd);
}

int book_progress_load(book_progress_entry *entries, int max_count,
                       char *last_path, int last_path_size)
{
    char *line;
    int cnt = 0;

    int fd = open(PROGRESS_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    int n = read(fd, s_buf, sizeof(s_buf) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    s_buf[n] = '\0';

    if (last_path && last_path_size > 0)
        last_path[0] = '\0';

    line = s_buf;
    while (line && *line)
    {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';

        if (!strncmp(line, "last=", 5))
        {
            if (last_path && last_path_size > 0)
            {
                strncpy(last_path, line + 5, last_path_size - 1);
                last_path[last_path_size - 1] = '\0';
            }
        }
        else if (cnt < max_count)
        {
            char *t1 = strchr(line, '\t');
            if (t1)
            {
                *t1 = '\0';
                char *t2 = strchr(t1 + 1, '\t');
                if (t2 && line[0])
                {
                    *t2 = '\0';
                    strncpy(entries[cnt].path, line, BOOK_PROGRESS_MAX_PATH - 1);
                    entries[cnt].path[BOOK_PROGRESS_MAX_PATH - 1] = '\0';
                    entries[cnt].current_section = (unsigned short)atoi(t1 + 1);
                    entries[cnt].current_page = (unsigned short)atoi(t2 + 1);
                    cnt++;
                }
            }
        }

        line = nl ? nl + 1 : NULL;
    }
    return cnt;
}
