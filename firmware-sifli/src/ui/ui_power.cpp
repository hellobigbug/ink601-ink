#include <rtthread.h>
#include <rtdevice.h>
#include "ui_power.h"

namespace
{
  int s_level = 0;        /* 0 全速 1 均衡 2 省电 3 自动（空闲降速） */
  bool s_save = false;      /* 省电模式是否开启 */
  bool s_fast = true;       /* 当前是否处于全速（开机时的状态就是全速） */
  rt_tick_t s_last_activity = 0;
  const rt_tick_t kIdleDelay = rt_tick_from_millisecond(1500);   /* 最后一次操作后多久才降速 */

  /* 档位 → 运行模式：0/3 都先按全速跑，3 档由空闲检测再降速 */
  const int kMode[4] = {PM_RUN_MODE_HIGH_SPEED, PM_RUN_MODE_NORMAL_SPEED,
                        PM_RUN_MODE_MEDIUM_SPEED, PM_RUN_MODE_HIGH_SPEED};
  const char *kName[4] = {"全速 240 MHz", "均衡 144 MHz", "省电 48 MHz", "自动"};
}

void ui_power_init(void)
{
  s_level = 0;
  s_save = false;
  s_fast = true;
  s_last_activity = rt_tick_get();
}

void ui_power_set_freq(int level)
{
  if (level < 0 || level > 3) level = 0;
  s_level = level;
  s_save = (level == 3);          /* 自动档 = 原来的省电模式 */
  s_last_activity = rt_tick_get();
  rt_pm_run_enter(kMode[s_level]);
  s_fast = (kMode[s_level] == PM_RUN_MODE_HIGH_SPEED);
  rt_kprintf("[power] cpu level %d (%s)\n", s_level, kName[s_level]);
}

int ui_power_freq_level(void)
{
  return s_level;
}

const char *ui_power_freq_name(int level)
{
  if (level < 0 || level > 3) level = 0;
  return kName[level];
}

void ui_power_set_save(int on)
{
  ui_power_set_freq(on ? 3 : 0);
}

int ui_power_save_enabled(void)
{
  return s_level == 3 ? 1 : 0;
}

void ui_power_activity(void)
{
  s_last_activity = rt_tick_get();
  if (s_level != 3 || s_fast) return;   /* 固定档位不跟随操作升降速 */
  /* 升速在调用线程里立即完成，后面的绘图和刷屏都以全速进行 */
  rt_pm_run_enter(PM_RUN_MODE_HIGH_SPEED);
  s_fast = true;
  rt_kprintf("[power] cpu 240 MHz\n");
}

void ui_power_idle(void)
{
  if (s_level != 3 || !s_fast) return;
  if (rt_tick_get() - s_last_activity < kIdleDelay) return;
  /* 降速由系统在空闲线程里完成；期间如果来了操作，会先被升速覆盖 */
  rt_pm_run_enter(PM_RUN_MODE_MEDIUM_SPEED);
  s_fast = false;
  rt_kprintf("[power] cpu 48 MHz\n");
}

#ifdef RT_USING_FINSH
#include <finsh.h>
static void powerinfo(int argc, char **argv)
{
  (void)argc; (void)argv;
  rt_kprintf("[power] save=%d fast=%d run_mode=%d\n", s_save ? 1 : 0, s_fast ? 1 : 0,
             (int)rt_pm_run_mode_get());
}
MSH_CMD_EXPORT(powerinfo, print power saving state);
#endif
