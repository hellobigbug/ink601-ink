#ifndef READING_STATS_H
#define READING_STATS_H

#ifdef __cplusplus
extern "C" {
#endif

/* 累计阅读统计（分钟、翻页数），落盘在根分区 /stats.cfg。
 * 以前这两个数只在内存里，重启就归零，“阅读统计”页名不副实。 */
void reading_stats_load(void);
/* 累加一次阅读会话；minutes/pages 为本次会话的增量。 */
void reading_stats_add(int minutes, int pages);
int reading_stats_minutes(void);
int reading_stats_pages(void);

#ifdef __cplusplus
}
#endif

#endif /* READING_STATS_H */
