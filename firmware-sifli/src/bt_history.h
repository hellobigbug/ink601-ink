#ifndef BT_HISTORY_H
#define BT_HISTORY_H

#include <rtthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 蓝牙连接记录与文件传输记录，存放在 /sdcard/logs/bt_history.log。 */
#define BT_HISTORY_PATH "/sdcard/logs/bt_history.log"

/* 一条记录（连接或文件传输）。 */
typedef struct
{
  char time[16];   /* MM-DD HH:MM，RTC 无效时为 "--" */
  char name[64];   /* 设备名或文件名 */
  char mac[20];    /* 设备 MAC，连接记录使用 */
  char source[10]; /* 蓝牙 / 网页 */
  uint32_t bytes;  /* 文件大小 */
  uint8_t ok;      /* 文件传输是否成功 */
} bt_history_item_t;

void bt_history_add_conn(const char *name, const char *mac);
void bt_history_add_name(const char *mac, const char *name);
void bt_history_add_file(const char *source, const char *name, uint32_t bytes, int ok);

/* kind: 0=连接记录，1=文件传输记录 */
int bt_history_count(int kind);
/* 从最新一条开始分页取出；返回实际写入条数。 */
int bt_history_get_page(int kind, int page, int page_size, bt_history_item_t *out, int cap);
/* 按 MAC 查最近一次已知设备名（N 记录或带名字的 C 记录）。命中返回 1。 */
int bt_history_lookup_name(const char *mac, char *out, int cap);
/* 每次新增记录递增，界面用来判断要不要重读。 */
uint32_t bt_history_seq(void);

#ifdef __cplusplus
}
#endif

#endif
