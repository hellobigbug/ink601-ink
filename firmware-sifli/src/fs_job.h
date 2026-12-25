/*
 * 后台文件任务：复制 / 移动 / 删除在独立线程执行，带进度。
 * 旧实现在 UI 线程同步小缓冲拷贝，大文件会触发 20 秒看门狗复位。
 */
#ifndef FS_JOB_H
#define FS_JOB_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int fs_job_busy(void);          /* 正在执行或结果尚未取走 */
int fs_job_state(void);         /* 0 空闲 1 执行中 2 成功 3 失败 */
int fs_job_pct(void);
uint32_t fs_job_done_bytes(void);
uint32_t fs_job_total_bytes(void);
const char *fs_job_status_text(void);

int fs_job_start_transfer(const char *src, const char *dst, int move);
int fs_job_start_remove(const char *path);
void fs_job_ack(void);          /* UI 处理完结果后回到空闲 */

/* 存储暂停时任务线程是否停在安全点（无任务也返回 1）。 */
int fs_job_worker_parked(void);

#ifdef __cplusplus
}
#endif

#endif
