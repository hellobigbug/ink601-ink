#include "ui_battery_log.h"

#include <rtthread.h>
#include <rtdevice.h>
#include <string.h>
#include <dfs_posix.h>

#include "fs_guard.h"
#include "epub_mem.h"

namespace
{
const char *kPath = "/battery_log.bin";
const uint32_t kMagic = 0x31424154u;   /* "BAT1" */

/* 720 个点约 5.8 KB：放 PSRAM，不占 SRAM 堆。 */
UiBatterySample *s_log = nullptr;
int s_cap = 0;
int s_count = 0;
bool s_loaded = false;
rt_tick_t s_last_tick = 0;

uint32_t rtc_seconds(void)
{
  static rt_device_t rtc = RT_NULL;
  static int looked = 0;
  if (!looked)
  {
    rtc = rt_device_find("rtc");
    looked = 1;
  }
  if (!rtc) return 0;
  rt_uint32_t raw = 0;
  if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) != RT_EOK) return 0;
  return (uint32_t)raw;
}

void save(void)
{
  /* 根分区写满后 FAT 写入会断言崩机：空间不够就放弃这次保存。 */
  if (!fs_guard_room(4u * 1024u, 128u * 1024u)) return;
  int fd = open(kPath, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return;
  const uint32_t magic = kMagic;
  const uint32_t count = (uint32_t)s_count;
  write(fd, &magic, sizeof(magic));
  write(fd, &count, sizeof(count));
  if (s_count > 0) write(fd, s_log, sizeof(UiBatterySample) * (size_t)s_count);
  close(fd);
}
}

void ui_battery_log_init(void)
{
  if (s_loaded) return;
  s_loaded = true;
  s_count = 0;
  if (!s_log)
  {
    s_log = (UiBatterySample *)epub_mem_malloc(sizeof(UiBatterySample) * (size_t)UI_BATTERY_LOG_MAX);
    s_cap = s_log ? UI_BATTERY_LOG_MAX : 0;
  }
  if (!s_log)
  {
    rt_kprintf("[batt] log buffer alloc failed\n");
    return;
  }
  int fd = open(kPath, O_RDONLY);
  if (fd >= 0)
  {
    uint32_t magic = 0, count = 0;
    if (read(fd, &magic, sizeof(magic)) == (int)sizeof(magic) &&
        read(fd, &count, sizeof(count)) == (int)sizeof(count) && magic == kMagic &&
        count <= (uint32_t)s_cap)
    {
      const int n = (int)count;
      const int want = (int)(sizeof(UiBatterySample) * (size_t)n);
      if (n > 0 && read(fd, s_log, (size_t)want) == want) s_count = n;
    }
    close(fd);
  }
  s_last_tick = rt_tick_get();
  rt_kprintf("[batt] log loaded n=%d\n", s_count);
}

void ui_battery_log_poll(uint32_t mv, int pct, bool charging)
{
  if (!s_loaded) ui_battery_log_init();
  if (!s_log || s_cap <= 0) return;
  const rt_tick_t now = rt_tick_get();
  /* 开机后先补一个点（历史记录为空时），之后每小时一个。 */
  if (s_count > 0 && now - s_last_tick < rt_tick_from_millisecond(3600u * 1000u)) return;
  s_last_tick = now;

  UiBatterySample s;
  s.t = rtc_seconds();
  s.mv = (uint16_t)(mv > 65535u ? 65535u : mv);
  s.pct = (uint8_t)(pct < 0 ? 0 : (pct > 100 ? 100 : pct));
  s.charging = charging ? 1 : 0;

  if (s_count >= s_cap)
  {
    memmove(s_log, s_log + 1, sizeof(UiBatterySample) * (size_t)(s_cap - 1));
    s_count = s_cap - 1;
  }
  s_log[s_count++] = s;
  save();
  rt_kprintf("[batt] sample mv=%u pct=%d chg=%d n=%d\n", (unsigned)s.mv, (int)s.pct,
             (int)s.charging, s_count);
}

int ui_battery_log_count(void)
{
  if (!s_loaded) ui_battery_log_init();
  return s_count;
}

const UiBatterySample *ui_battery_log_at(int index)
{
  if (!s_loaded) ui_battery_log_init();
  if (index < 0 || index >= s_count) return nullptr;
  return &s_log[index];
}
