#pragma once
/**
 * ui_power.h — 处理器频率档位（省电与频率合并后的唯一状态，电池页设置）
 *
 * 自动档（原省电模式）：没有人操作、也没有在刷屏时降到 48 MHz 低电压档；
 * 一有触摸或按键，或者在刷墨水屏之前，立刻升回 240 MHz。
 * 固定档位一直按该频率运行。
 */
#ifdef __cplusplus
extern "C" {
#endif

/* 读取设置并生效（开机时和用户切换开关时调用） */
void ui_power_init(void);

/* 处理器频率档位：0 全速 240 MHz，1 均衡 144 MHz，2 省电 48 MHz，3 自动（空闲降速）。
 * 固定档位会一直按该频率运行；自动档就是原来的省电模式。 */
void ui_power_set_freq(int level);
int ui_power_freq_level(void);
const char *ui_power_freq_name(int level);

/* 需要全速：用户操作、刷屏、重活之前调用。只允许在线程里调用。 */
void ui_power_activity(void);

/* 允许降速：主循环确认界面空闲时调用。非自动档什么都不做。 */
void ui_power_idle(void);

#ifdef __cplusplus
}
#endif
