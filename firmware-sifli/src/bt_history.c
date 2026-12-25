#include "bt_history.h"

#include <rtthread.h>
#include <dfs_posix.h>
#include <sys/stat.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "fs_guard.h"
#include "time_sync.h"

extern volatile int g_usb_storage_ready;

#define BT_HIST_DIR        "/sdcard/logs"
#define BT_HIST_TMP        "/sdcard/logs/bt_history.tmp"
#define BT_HIST_MAX_BYTES  (24 * 1024)
#define BT_HIST_KEEP_LINES 120
#define HIST_LINE_MAX      200

static volatile uint32_t s_seq;

uint32_t bt_history_seq(void)
{
  return s_seq;
}

static void hist_sanitize(char *dst, int cap, const char *src)
{
  int o = 0;
  if (src && cap > 0)
  {
    for (int i = 0; src[i] && o < cap - 1; ++i)
    {
      char c = src[i];
      if (c == '|' || c == '\n' || c == '\r')
        c = ' ';
      dst[o++] = c;
    }
  }
  if (cap > 0) dst[o] = 0;
  while (o > 0 && dst[o - 1] == ' ')
    dst[--o] = 0;
}

static void hist_now(char *out, int cap)
{
  int y = 0, mo = 0, d = 0, h = 0, mi = 0;
  if (!time_sync_get_local(&y, &mo, &d, &h, &mi))
  {
    rt_snprintf(out, cap, "--");
    return;
  }
  rt_snprintf(out, cap, "%02d-%02d %02d:%02d", mo, d, h, mi);
}

/* 文件过大时只留最后 BT_HIST_KEEP_LINES 行，避免无限增长。 */
static void hist_trim(void)
{
  struct stat st;
  if (stat(BT_HISTORY_PATH, &st) != 0 || st.st_size <= BT_HIST_MAX_BYTES)
    return;

  int fd = open(BT_HISTORY_PATH, O_RDONLY);
  if (fd < 0) return;
  char buf[256];
  int n, lines = 0;
  while ((n = read(fd, buf, sizeof(buf))) > 0)
  {
    for (int i = 0; i < n; ++i)
      if (buf[i] == '\n') lines++;
  }
  close(fd);
  if (lines <= BT_HIST_KEEP_LINES) return;

  int skip = lines - BT_HIST_KEEP_LINES;
  int in = open(BT_HISTORY_PATH, O_RDONLY);
  if (in < 0) return;
  int out = open(BT_HIST_TMP, O_WRONLY | O_CREAT | O_TRUNC);
  if (out < 0) { close(in); return; }

  int ln = 0;
  while ((n = read(in, buf, sizeof(buf))) > 0)
  {
    int start = 0;
    for (int i = 0; i < n; ++i)
    {
      if (ln < skip)
      {
        if (buf[i] == '\n') ln++;
        start = i + 1;
      }
    }
    if (start < n)
      write(out, buf + start, (size_t)(n - start));
  }
  close(out);
  close(in);
  unlink(BT_HISTORY_PATH);
  rename(BT_HIST_TMP, BT_HISTORY_PATH);
}

static void hist_append(const char *line)
{
  if (!line || !line[0]) return;
  if (g_usb_storage_ready) return;   /* U 盘模式：TF 卡归电脑所有 */
  size_t len = strlen(line);
  if (!fs_guard_room_at("/sdcard", len + 1024, 512 * 1024)) return;
  mkdir(BT_HIST_DIR, 0777);
  int fd = open(BT_HISTORY_PATH, O_WRONLY | O_CREAT | O_APPEND);
  if (fd < 0) return;
  write(fd, line, len);
  close(fd);
  s_seq++;
  hist_trim();
}

void bt_history_add_conn(const char *name, const char *mac)
{
  char t[24], n[64], m[24], line[HIST_LINE_MAX];
  hist_now(t, sizeof(t));
  hist_sanitize(m, sizeof(m), mac ? mac : "");
  hist_sanitize(n, sizeof(n), name ? name : "");
  rt_snprintf(line, sizeof(line), "C|%s|%s|%s\n", t, m, n);
  hist_append(line);
}

void bt_history_add_name(const char *mac, const char *name)
{
  if (!mac || !mac[0] || !name || !name[0]) return;
  char m[24], n[64], line[HIST_LINE_MAX];
  hist_sanitize(m, sizeof(m), mac);
  hist_sanitize(n, sizeof(n), name);
  if (!n[0]) return;
  rt_snprintf(line, sizeof(line), "N|%s|%s\n", m, n);
  hist_append(line);
}

void bt_history_add_file(const char *source, const char *name, uint32_t bytes, int ok)
{
  char t[24], s[16], n[64], line[HIST_LINE_MAX];
  hist_now(t, sizeof(t));
  hist_sanitize(s, sizeof(s), source ? source : "");
  hist_sanitize(n, sizeof(n), (name && name[0]) ? name : "未知文件");
  rt_snprintf(line, sizeof(line), "F|%s|%d|%s|%u|%s\n",
              t, ok ? 1 : 0, s, (unsigned)bytes, n);
  hist_append(line);
}

typedef void (*hist_line_cb)(const char *line, void *ctx);

static void hist_scan(hist_line_cb cb, void *ctx)
{
  int fd = open(BT_HISTORY_PATH, O_RDONLY);
  if (fd < 0) return;
  char buf[256];
  char line[HIST_LINE_MAX];
  int pos = 0, n;
  while ((n = read(fd, buf, sizeof(buf))) > 0)
  {
    for (int i = 0; i < n; ++i)
    {
      char c = buf[i];
      if (c == '\n')
      {
        line[pos] = 0;
        if (pos > 0 && cb) cb(line, ctx);
        pos = 0;
      }
      else if (pos < (int)sizeof(line) - 1)
      {
        line[pos++] = c;
      }
    }
  }
  if (pos > 0)
  {
    line[pos] = 0;
    if (cb) cb(line, ctx);
  }
  close(fd);
}

static int split_fields(char *line, char *fields[], int maxf)
{
  int n = 0;
  if (maxf <= 0) return 0;
  fields[n++] = line;
  for (char *p = line; *p; ++p)
  {
    if (*p == '|')
    {
      *p = 0;
      if (n < maxf) fields[n++] = p + 1;
    }
  }
  return n;
}

typedef struct { int kind; int count; } hist_count_ctx_t;

static void hist_count_cb(const char *line, void *ctx)
{
  hist_count_ctx_t *c = (hist_count_ctx_t *)ctx;
  if (c->kind == 0 && line[0] == 'C') c->count++;
  else if (c->kind == 1 && line[0] == 'F') c->count++;
}

int bt_history_count(int kind)
{
  hist_count_ctx_t c = { kind, 0 };
  hist_scan(hist_count_cb, &c);
  return c.count;
}

#define HIST_NAME_TABLE_MAX 16
typedef struct
{
  char mac[20];
  char name[64];
} hist_name_entry_t;

typedef struct
{
  int kind;
  int total;
  int page;
  int page_size;
  int match_idx;
  bt_history_item_t *out;
  int cap;
  int filled;
  hist_name_entry_t names[HIST_NAME_TABLE_MAX];
  int names_n;
} hist_page_ctx_t;

static void hist_name_put(hist_page_ctx_t *c, const char *mac, const char *name)
{
  if (!mac || !mac[0] || !name || !name[0]) return;
  for (int i = 0; i < c->names_n; ++i)
  {
    if (strcmp(c->names[i].mac, mac) == 0)
    {
      rt_strncpy(c->names[i].name, name, sizeof(c->names[i].name) - 1);
      c->names[i].name[sizeof(c->names[i].name) - 1] = 0;
      return;
    }
  }
  if (c->names_n >= HIST_NAME_TABLE_MAX) return;
  rt_strncpy(c->names[c->names_n].mac, mac, sizeof(c->names[0].mac) - 1);
  c->names[c->names_n].mac[sizeof(c->names[0].mac) - 1] = 0;
  rt_strncpy(c->names[c->names_n].name, name, sizeof(c->names[0].name) - 1);
  c->names[c->names_n].name[sizeof(c->names[0].name) - 1] = 0;
  c->names_n++;
}

static const char *hist_name_find(const hist_page_ctx_t *c, const char *mac)
{
  for (int i = 0; i < c->names_n; ++i)
    if (strcmp(c->names[i].mac, mac) == 0) return c->names[i].name;
  return NULL;
}

static void hist_page_cb(const char *line, void *ctx)
{
  hist_page_ctx_t *c = (hist_page_ctx_t *)ctx;
  const char tag = line[0];
  char tmp[HIST_LINE_MAX];
  rt_strncpy(tmp, line, sizeof(tmp) - 1);
  tmp[sizeof(tmp) - 1] = 0;
  char *f[8];
  int nf = split_fields(tmp, f, 8);

  /* 同一遍扫描里收集设备名，避免为每条记录再读一次文件。 */
  if (tag == 'N')
  {
    if (nf >= 3) hist_name_put(c, f[1], f[2]);
  }
  else if (tag == 'C')
  {
    if (nf >= 4) hist_name_put(c, f[2], f[3]);
  }

  if ((c->kind == 0 && tag != 'C') || (c->kind == 1 && tag != 'F')) return;

  int m = c->match_idx++;
  int pos = (c->total - 1 - m) - c->page * c->page_size;
  if (pos < 0 || pos >= c->page_size || pos >= c->cap) return;

  bt_history_item_t *it = &c->out[pos];
  memset(it, 0, sizeof(*it));

  if (c->kind == 0)
  {
    /* C|time|mac|name */
    if (nf >= 2) rt_strncpy(it->time, f[1], sizeof(it->time) - 1);
    if (nf >= 3) rt_strncpy(it->mac, f[2], sizeof(it->mac) - 1);
    if (nf >= 4) rt_strncpy(it->name, f[3], sizeof(it->name) - 1);
  }
  else
  {
    /* F|time|ok|source|bytes|name */
    if (nf >= 2) rt_strncpy(it->time, f[1], sizeof(it->time) - 1);
    if (nf >= 3) it->ok = (uint8_t)atoi(f[2]);
    if (nf >= 4) rt_strncpy(it->source, f[3], sizeof(it->source) - 1);
    if (nf >= 5) it->bytes = (uint32_t)strtoul(f[4], NULL, 10);
    if (nf >= 6) rt_strncpy(it->name, f[5], sizeof(it->name) - 1);
  }
  c->filled++;
}

typedef struct { const char *mac; char *out; int cap; int found; } hist_name_ctx_t;

static void hist_name_cb(const char *line, void *ctx)
{
  hist_name_ctx_t *c = (hist_name_ctx_t *)ctx;
  if (line[0] != 'N' && line[0] != 'C') return;
  char tmp[HIST_LINE_MAX];
  rt_strncpy(tmp, line, sizeof(tmp) - 1);
  tmp[sizeof(tmp) - 1] = 0;
  char *f[8];
  int nf = split_fields(tmp, f, 8);

  const char *mac = NULL;
  const char *name = NULL;
  if (line[0] == 'N')
  {
    if (nf >= 3) { mac = f[1]; name = f[2]; }
  }
  else
  {
    /* C|time|mac|name */
    if (nf >= 4) { mac = f[2]; name = f[3]; }
  }
  if (!mac || !name || !name[0]) return;
  if (strcmp(mac, c->mac) == 0)
  {
    rt_strncpy(c->out, name, c->cap - 1);
    c->out[c->cap - 1] = 0;
    c->found = 1;
  }
}

int bt_history_lookup_name(const char *mac, char *out, int cap)
{
  if (!mac || !mac[0] || !out || cap <= 0) return 0;
  out[0] = 0;
  hist_name_ctx_t c = { mac, out, cap, 0 };
  hist_scan(hist_name_cb, &c);
  return c.found;
}

int bt_history_get_page(int kind, int page, int page_size, bt_history_item_t *out, int cap)
{
  if (!out || cap <= 0 || page_size <= 0 || page < 0) return 0;
  int total = bt_history_count(kind);
  if (total <= 0) return 0;
  if (page * page_size >= total) return 0;
  hist_page_ctx_t c;
  memset(&c, 0, sizeof(c));
  c.kind = kind;
  c.total = total;
  c.page = page;
  c.page_size = page_size;
  c.out = out;
  c.cap = cap;
  hist_scan(hist_page_cb, &c);

  /* 连接记录没存到名字时，用同一次扫描收集到的设备名补上。 */
  if (kind == 0)
  {
    int n = c.filled;
    if (n > page_size) n = page_size;
    if (n > cap) n = cap;
    for (int i = 0; i < n; ++i)
    {
      bt_history_item_t *it = &out[i];
      if (it->mac[0] && !it->name[0])
      {
        const char *nm = hist_name_find(&c, it->mac);
        if (nm)
          rt_strncpy(it->name, nm, sizeof(it->name) - 1);
      }
    }
  }
  return c.filled;
}
