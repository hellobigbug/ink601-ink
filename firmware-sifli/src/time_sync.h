/*
 * 时间同步：NTP 自动校时（经蓝牙 PAN 网络）、时区换算、手动设置。
 * RTC 一律存 UTC；本地时间 = UTC + ui_settings().tz_min 分钟。
 */
#ifndef TIME_SYNC_H
#define TIME_SYNC_H

#include <rtthread.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 创建校时工作线程（主循环初始化时调用一次）。 */
void time_sync_init(void);

/* 请求一次 NTP 校时（非阻塞，工作线程执行）。 */
void time_sync_request(void);

/* PAN 网络连通后调用：开启自动校时则触发同步。 */
void time_sync_on_pan_connected(void);

/* 0 空闲 1 同步中 2 上次成功 3 上次失败 */
int time_sync_state(void);

/* 上次成功校时的 UTC 秒；0 表示从未成功。 */
time_t time_sync_last_ok(void);

/* 供界面显示的状态短语（如“同步成功”“蓝牙网络未连接”）。 */
const char *time_sync_status_text(void);

/* 读 RTC（UTC）。返回 0 成功。 */
int time_sync_get_utc(time_t *utc);

/* 按当前时区取本地年月日时分（RTC 无效时返回 0 并置默认值）。 */
int time_sync_get_local(int *y, int *mo, int *d, int *h, int *mi);

/* 以本地时间手动设置 RTC（内部换算回 UTC）。返回 0 成功。 */
int time_sync_set_manual(int y, int mo, int d, int h, int mi);

/* 时区标签，如 "UTC+8 北京"；buf 建议 >= 40。 */
void time_sync_tz_label(int tz_min, char *buf, int cap);

#ifdef __cplusplus
}
#endif

#endif
