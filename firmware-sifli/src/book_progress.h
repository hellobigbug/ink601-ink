#ifndef BOOK_PROGRESS_H
#define BOOK_PROGRESS_H

#ifdef __cplusplus
extern "C" {
#endif

#define BOOK_PROGRESS_MAX_PATH 256
#define BOOK_PROGRESS_MAX_BOOKS 24

typedef struct
{
    char path[BOOK_PROGRESS_MAX_PATH];
    unsigned short current_section;
    unsigned short current_page;
} book_progress_entry;

/* 保存所有书的进度；last_path 为“最近阅读”的书路径（可为 NULL） */
void book_progress_save(const book_progress_entry *entries, int count, const char *last_path);

/* 读取进度；last_path/last_path_size 返回最近阅读路径（可为 NULL）。
 * 返回解析到的条目数。 */
int book_progress_load(book_progress_entry *entries, int max_count,
                       char *last_path, int last_path_size);

#ifdef __cplusplus
}
#endif

#endif /* BOOK_PROGRESS_H */
