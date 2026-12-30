/*
 * 后台文件任务实现。32KB 缓冲拷贝（旧实现 512B），按累计字节报告进度。
 * 任务期间可被存储暂停（USB 卸载/深睡）：在安全点停住，恢复后继续。
 */
#include "fs_job.h"

#include <rtthread.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "ui/ui_core.h"

namespace
{

struct Job
{
  int type;                 /* 0 复制 1 移动 2 删除 */
  char src[384];
  char dst[384];
  volatile int state;       /* 0 空闲 1 执行中 2 成功 3 失败 */
  volatile uint32_t done;
  volatile uint32_t total;
  volatile int parked;
  char status[80];
};

Job s_job;
volatile int s_alive = 0;
/* 暂停等待信号量：存储暂停广播唤醒恢复，1s 超时兜底（同 ui_covers）。 */
struct rt_semaphore s_wake;
volatile int s_wake_ready = 0;

void pause_check()
{
  if (ui_storage_pause_req)
  {
    s_job.parked = 1;
    while (ui_storage_pause_req)
      rt_sem_take(&s_wake, rt_tick_from_millisecond(1000));
    s_job.parked = 0;
  }
}

uint32_t tree_size(const char *path, int depth)
{
  if (depth > 16) return 0;
  DIR *d = opendir(path);
  if (!d)
  {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (uint32_t)st.st_size;
  }
  uint32_t sum = 0;
  struct dirent *ent;
  while ((ent = readdir(d)) != NULL)
  {
    if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
    char full[384];
    rt_snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
    sum += tree_size(full, depth + 1);
  }
  closedir(d);
  return sum;
}

bool copy_file(const char *src, const char *dst)
{
  FILE *in = fopen(src, "rb");
  if (!in) return false;
  FILE *out = fopen(dst, "wb");
  if (!out) { fclose(in); return false; }
  char small[4096];
  char *buf = (char *)rt_malloc(32768);
  const size_t cap = buf ? 32768 : sizeof(small);
  if (!buf) buf = small;
  bool ok = true;
  size_t n;
  while ((n = fread(buf, 1, cap, in)) > 0)
  {
    pause_check();
    if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    s_job.done += (uint32_t)n;
  }
  if (buf != small) rt_free(buf);
  fclose(in);
  if (fclose(out) != 0) ok = false;
  if (!ok) unlink(dst);
  return ok;
}

bool copy_rec(const char *src, const char *dst, int depth)
{
  if (depth > 8) return false;
  pause_check();
  DIR *d = opendir(src);
  if (!d) return copy_file(src, dst);
  if (mkdir(dst, 0777) != 0)
  {
    struct stat st;
    if (stat(dst, &st) != 0) { closedir(d); return false; }
  }
  bool ok = true;
  struct dirent *ent;
  while (ok && (ent = readdir(d)) != NULL)
  {
    if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
    char sp[384], dp[384];
    rt_snprintf(sp, sizeof(sp), "%s/%s", src, ent->d_name);
    rt_snprintf(dp, sizeof(dp), "%s/%s", dst, ent->d_name);
    if (!copy_rec(sp, dp, depth + 1)) ok = false;
  }
  closedir(d);
  return ok;
}

bool remove_rec(const char *path, int depth)
{
  if (depth > 16) return false;   /* 防御异常深目录（PC 可经 U 盘模式创建） */
  pause_check();
  DIR *d = opendir(path);
  if (!d) return unlink(path) == 0;
  bool ok = true;
  struct dirent *ent;
  while ((ent = readdir(d)) != NULL)
  {
    if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
    char full[384];
    rt_snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
    if (!remove_rec(full, depth + 1)) ok = false;
  }
  closedir(d);
  if (rmdir(path) != 0) ok = false;
  return ok;
}

void worker(void *param)
{
  (void)param;
  const int type = s_job.type;
  if (type != 2) s_job.total = tree_size(s_job.src, 0);
  bool ok;
  if (type == 2)
  {
    ok = remove_rec(s_job.src, 0);
  }
  else if (type == 1)
  {
    ok = (rename(s_job.src, s_job.dst) == 0);
    if (!ok)
    {
      ok = copy_rec(s_job.src, s_job.dst, 0);
      if (ok) ok = remove_rec(s_job.src, 0);
    }
  }
  else
  {
    ok = copy_rec(s_job.src, s_job.dst, 0);
  }
  const char *verb = type == 2 ? "删除" : (type == 1 ? "移动" : "复制");
  rt_snprintf(s_job.status, sizeof(s_job.status), "%s%s", verb, ok ? "完成" : "失败");
  s_job.state = ok ? 2 : 3;
  s_alive = 0;
}

int start(int type, const char *src, const char *dst)
{
  if (s_alive || s_job.state != 0) return -1;
  memset(&s_job, 0, sizeof(s_job));
  s_job.type = type;
  rt_snprintf(s_job.src, sizeof(s_job.src), "%s", src);
  if (dst) rt_snprintf(s_job.dst, sizeof(s_job.dst), "%s", dst);
  s_job.state = 1;
  rt_snprintf(s_job.status, sizeof(s_job.status), "正在%s…",
              type == 2 ? "删除" : (type == 1 ? "移动" : "复制"));
  if (!s_wake_ready)
  {
    rt_sem_init(&s_wake, "fswake", 0, RT_IPC_FLAG_FIFO);
    ui_worker_wake_register(&s_wake);
    s_wake_ready = 1;
  }
  s_alive = 1;
  rt_thread_t t = rt_thread_create("fsjob", worker, RT_NULL, 16384, 25, 20);
  if (!t)
  {
    s_alive = 0;
    s_job.state = 0;
    return -1;
  }
  rt_thread_startup(t);
  return 0;
}

}  // namespace

extern "C" {

int fs_job_busy(void) { return s_job.state != 0; }
int fs_job_state(void) { return s_job.state; }
int fs_job_pct(void)
{
  if (s_job.total == 0) return s_job.state == 2 ? 100 : 0;
  uint32_t p = (uint32_t)((uint64_t)s_job.done * 100 / s_job.total);
  return p > 100 ? 100 : (int)p;
}
uint32_t fs_job_done_bytes(void) { return s_job.done; }
uint32_t fs_job_total_bytes(void) { return s_job.total; }
const char *fs_job_status_text(void) { return s_job.status; }

int fs_job_start_transfer(const char *src, const char *dst, int move)
{
  if (!src || !dst) return -1;
  return start(move ? 1 : 0, src, dst);
}

int fs_job_start_remove(const char *path)
{
  if (!path) return -1;
  return start(2, path, RT_NULL);
}

void fs_job_ack(void)
{
  if (!s_alive) s_job.state = 0;
}

int fs_job_worker_parked(void)
{
  if (!s_alive) return 1;
  return s_job.parked ? 1 : 0;
}

}  /* extern "C" */
