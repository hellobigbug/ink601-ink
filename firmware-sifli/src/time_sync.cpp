/*
 * 时间同步模块。校时在独立线程做（NTP 每台服务器最长等 5 秒），
 * 不占用 UI 主循环与 PAN 工作线程。RTC 存 UTC，显示按设置时区换算。
 */
#include "time_sync.h"

#include <rtdevice.h>
#include <string.h>
#include <stdio.h>

#include "ntp.h"
#include "pan.h"
#include "ui/ui_settings.h"
#include "mem_section.h"

extern volatile int ui_request_redraw;

namespace
{

rt_mailbox_t s_mb = RT_NULL;
rt_thread_t s_thread = RT_NULL;
/* 线程栈放 PSRAM，不占 SRAM 堆（开机时堆很紧，见 web_upload.cpp 的同一说明）。 */
static struct rt_thread s_thread_obj;
L2_NON_RET_BSS_SECT_BEGIN(tsync_stack)
L2_NON_RET_BSS_SECT(tsync_stack, ALIGN(8) static uint8_t s_thread_stack[4096]);
L2_NON_RET_BSS_SECT_END
volatile int s_state = 0;          /* 0 空闲 1 同步中 2 成功 3 失败 */
time_t s_last_ok = 0;
char s_status[64] = "尚未同步";
volatile int s_busy = 0;

const char *const kHosts[] = {
    "ntp.aliyun.com",
    "ntp.tencent.com",
    "cn.pool.ntp.org",
    "time.windows.com",
};

rt_device_t rtc_dev()
{
  static rt_device_t rtc = RT_NULL;
  static int looked = 0;
  if (!looked) { rtc = rt_device_find("rtc"); looked = 1; }
  return rtc;
}

/* Howard Hinnant 的 civil/days 换算（与锁屏页同一套算法）。 */
long days_from_civil(long y, unsigned m, unsigned d)
{
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long)doe - 719468;
}

void civil_from_days(long z, long *y, unsigned *m, unsigned *d)
{
  z += 719468;
  const long era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const long yy = (long)yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = yy + (*m <= 2);
}

void set_status(const char *text)
{
  rt_snprintf(s_status, sizeof(s_status), "%s", text);
}

void do_sync()
{
  if (s_busy) return;
  s_busy = 1;
  s_state = 1;
  set_status("正在同步…");
  ui_request_redraw = 1;

  time_t got = 0;
  if (!pan_service_is_pan_connected())
  {
    set_status("蓝牙网络未连接");
    s_state = 3;
    s_busy = 0;
    ui_request_redraw = 1;
    return;
  }

  for (unsigned i = 0; i < sizeof(kHosts) / sizeof(kHosts[0]); ++i)
  {
    if (!pan_service_is_pan_connected()) break;
    got = ntp_get_time(kHosts[i]);
    if (got > 0) break;
  }

  if (got > 0)
  {
    rt_device_t rtc = rtc_dev();
    if (rtc)
    {
      rt_uint32_t raw = (rt_uint32_t)got;
      rt_device_control(rtc, RT_DEVICE_CTRL_RTC_SET_TIME, &raw);
    }
    s_last_ok = got;
    s_state = 2;
    char local[40];
    time_t lt = got + (time_t)ui_settings().tz_min * 60;
    int hh = (int)((lt / 3600) % 24), mm = (int)((lt / 60) % 60);
    rt_snprintf(local, sizeof(local), "同步成功 %02d:%02d", hh, mm);
    set_status(local);
    rt_kprintf("[tsync] ok utc=%ld\n", (long)got);
  }
  else
  {
    s_state = 3;
    set_status("同步失败，请检查网络");
    rt_kprintf("[tsync] failed\n");
  }
  s_busy = 0;
  ui_request_redraw = 1;
}

void worker_entry(void *param)
{
  (void)param;
  const rt_tick_t period = rt_tick_from_millisecond(60000);
  for (;;)
  {
    rt_uint32_t msg = 0;
    rt_err_t r = rt_mb_recv(s_mb, &msg, period);
    if (r == RT_EOK && msg == 1)
    {
      do_sync();
      continue;
    }
    /*  periodic：自动校时开启且 PAN 在线时，每 24 小时补一次；
     *  从未成功过则每分钟重试（开机后首次联网尽快对上时间）。 */
    if (ui_settings().time_auto && pan_service_is_pan_connected() && !s_busy)
    {
      time_t now = 0;
      time_sync_get_utc(&now);
      if (s_last_ok == 0 || (now > 0 && now - s_last_ok >= 24 * 3600))
        do_sync();
    }
  }
}

}  // namespace

extern "C" {

void time_sync_init(void)
{
  if (s_thread) return;
  s_mb = rt_mb_create("tsync", 4, RT_IPC_FLAG_FIFO);
  if (!s_mb) return;
  if (rt_thread_init(&s_thread_obj, "tsync", worker_entry, RT_NULL,
                     s_thread_stack, sizeof(s_thread_stack), 22, 10) == RT_EOK)
  {
    s_thread = &s_thread_obj;
    rt_thread_startup(&s_thread_obj);
  }
}

void time_sync_request(void)
{
  if (s_mb) rt_mb_send(s_mb, 1);
}

void time_sync_on_pan_connected(void)
{
  if (ui_settings().time_auto) time_sync_request();
}

int time_sync_state(void) { return s_state; }
time_t time_sync_last_ok(void) { return s_last_ok; }
const char *time_sync_status_text(void) { return s_status; }

int time_sync_get_utc(time_t *utc)
{
  if (utc) *utc = 0;
  rt_device_t rtc = rtc_dev();
  if (!rtc) return -1;
  rt_uint32_t raw = 0;
  if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) != RT_EOK) return -1;
  if (utc) *utc = (time_t)raw;
  return 0;
}

int time_sync_get_local(int *y, int *mo, int *d, int *h, int *mi)
{
  time_t utc = 0;
  time_sync_get_utc(&utc);
  if (utc <= 0)
  {
    if (y) *y = 2026; if (mo) *mo = 1; if (d) *d = 1;
    if (h) *h = 0; if (mi) *mi = 0;
    return 0;
  }
  time_t lt = utc + (time_t)ui_settings().tz_min * 60;
  long days = (long)(lt / 86400);
  long sec = (long)(lt % 86400);
  if (sec < 0) { sec += 86400; --days; }
  long yy; unsigned mm, dd;
  civil_from_days(days, &yy, &mm, &dd);
  if (y) *y = (int)yy;
  if (mo) *mo = (int)mm;
  if (d) *d = (int)dd;
  if (h) *h = (int)(sec / 3600);
  if (mi) *mi = (int)((sec / 60) % 60);
  return 1;
}

int time_sync_set_manual(int y, int mo, int d, int h, int mi)
{
  if (y < 2020 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 ||
      h < 0 || h > 23 || mi < 0 || mi > 59)
    return -1;
  static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int dim = mdays[mo - 1];
  if (mo == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) dim = 29;
  if (d > dim) return -1;

  long days = days_from_civil(y, (unsigned)mo, (unsigned)d);
  time_t local = (time_t)(days * 86400 + h * 3600 + mi * 60);
  time_t utc = local - (time_t)ui_settings().tz_min * 60;
  rt_device_t rtc = rtc_dev();
  if (!rtc) return -1;
  rt_uint32_t raw = (rt_uint32_t)utc;
  if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_SET_TIME, &raw) != RT_EOK) return -1;
  set_status("已手动设置");
  s_state = 0;
  ui_request_redraw = 1;
  return 0;
}

void time_sync_tz_label(int tz_min, char *buf, int cap)
{
  if (!buf || cap <= 0) return;
  const char *name = "";
  switch (tz_min)
  {
  case -480: name = " 太平洋"; break;
  case -300: name = " 纽约"; break;
  case 0:    name = " 伦敦"; break;
  case 60:   name = " 柏林"; break;
  case 180:  name = " 莫斯科"; break;
  case 330:  name = " 印度"; break;
  case 480:  name = " 北京"; break;
  case 540:  name = " 东京"; break;
  case 600:  name = " 悉尼"; break;
  case 720:  name = " 奥克兰"; break;
  default: break;
  }
  int sign = tz_min < 0 ? '-' : '+';
  int a = tz_min < 0 ? -tz_min : tz_min;
  if (a % 60 == 0)
    rt_snprintf(buf, cap, "UTC%c%d%s", sign, a / 60, name);
  else
    rt_snprintf(buf, cap, "UTC%c%d:%02d%s", sign, a / 60, a % 60, name);
}

}  /* extern "C" */
