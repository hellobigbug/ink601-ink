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
        /* snprintf 返回“本应写入”的长度，缓冲装不下时会大于剩余容量；
         * 不夹紧的话下面的 write(fd, s_buf, len) 会越界读栈/静态缓冲。 */
        int n = snprintf(s_buf + len, sizeof(s_buf) - len, "last=%s\n", last_path);
        if (n > 0 && (size_t)n < sizeof(s_buf) - (size_t)len) len += n;
        else if (len < (int)sizeof(s_buf)) len = (int)sizeof(s_buf) - 1;
    }
    for (i = 0; i < count && len < (int)sizeof(s_buf) - 80; i++)
    {
        if (!entries[i].path[0])
            continue;
        int n = snprintf(s_buf + len, sizeof(s_buf) - len, "%s\t%u\t%u\t%u\t%u\n",
                         entries[i].path,
                         (unsigned)entries[i].current_section,
                         (unsigned)entries[i].current_page,
                         (unsigned)entries[i].current_offset,
                         (unsigned)entries[i].current_pct);
        if (n > 0 && (size_t)n < sizeof(s_buf) - (size_t)len) len += n;
        else break;   /* 放不下整行就停手，保留已写入的完整行 */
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
                    char *t3 = strchr(t2 + 1, '\t');
                    /* 第四列（章节内偏移）、第五列（全书百分比）缺失时保持 0，兼容旧进度文件。 */
                    if (t3) *t3 = '\0';
                    char *t4 = t3 ? strchr(t3 + 1, '\t') : NULL;
                    if (t4) *t4 = '\0';
                    strncpy(entries[cnt].path, line, BOOK_PROGRESS_MAX_PATH - 1);
                    entries[cnt].path[BOOK_PROGRESS_MAX_PATH - 1] = '\0';
                    entries[cnt].current_section = (unsigned short)atoi(t1 + 1);
                    entries[cnt].current_page = (unsigned short)atoi(t2 + 1);
                    entries[cnt].current_offset = t3 ? (unsigned int)strtoul(t3 + 1, NULL, 10) : 0u;
                    entries[cnt].current_pct = t4 ? (unsigned char)strtoul(t4 + 1, NULL, 10) : 0u;
                    if (entries[cnt].current_pct > 100) entries[cnt].current_pct = 100;
                    cnt++;
                }
            }
        }

        line = nl ? nl + 1 : NULL;
    }
    return cnt;
}
