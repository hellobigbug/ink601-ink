#pragma once
/*
 * ui_battery_log — 每小时记一个电量点，设置里的电池页画曲线用。
 *
 * 设备没有库仑计，电量是“读电压 + 查放电曲线”算出来的，所以这里同时记电压和百分比。
 * 记录落在根分区的小文件里（和 /ui.cfg 同一处），按小时采样，最多保留一个月（720 个点）。
 */
#include <stdint.h>

struct UiBatterySample
{
  uint32_t t;        /* 采样时刻（RTC 秒；未校时为 0） */
  uint16_t mv;       /* 电压 mV */
  uint8_t pct;       /* 电量百分比 0..100 */
  uint8_t charging;  /* 1 = 充电中 */
};

const int UI_BATTERY_LOG_MAX = 720;   /* 30 天 × 24 小时 */

void ui_battery_log_init(void);
/* 主循环里调用：距离上一个点满一小时才记一次 */
void ui_battery_log_poll(uint32_t mv, int pct, bool charging);
int ui_battery_log_count(void);
const UiBatterySample *ui_battery_log_at(int index);   /* 0 = 最早的一个点 */
