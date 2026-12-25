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
    /* 章节内规范化正文偏移；大章节跨分段后页码会重复，必须靠它定位。
     * 旧格式没有这一列时为 0，等价于章首。 */
    unsigned int current_offset;
    /* 全书进度千分比（0..1000），按内容位置估算，书架直接显示，不必重新打开书。 */
    unsigned short current_permille;
    /* 全书章节数；0 表示未知（旧文件没有这一列）。 */
    unsigned short total_sections;
} book_progress_entry;

/* 保存所有书的进度；last_path 为“最近阅读”的书路径（可为 NULL） */
void book_progress_save(const book_progress_entry *entries, int count, const char *last_path);

/* 读取进度；last_path/last_path_size 返回最近阅读路径（可为 NULL）。
 * 返回解析到的条目数。 */
int book_progress_load(book_progress_entry *entries, int max_count,
                       char *last_path, int last_path_size);

/* 把千分比写成百分比文本：不足 10% 时保留一位小数（0.8%），其余四舍五入取整。 */
void book_progress_format(char *buf, int size, int permille);

#ifdef __cplusplus
}
#endif

#endif /* BOOK_PROGRESS_H */
