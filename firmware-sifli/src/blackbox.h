#ifndef BLACKBOX_H
#define BLACKBOX_H

/* 崩溃黑匣子（2026-12-21）。
 * 硬fault 钩子把 PC/LR/故障状态写进 RTC BKP 寄存器（跨复位保持）然后复位，
 * 下次启动把快照追加到 TF 卡的 /sdcard/logs/blackbox.log 并清除。
 * 不在 fault 上下文里碰文件系统，避免二次损坏。
 * msh: blackbox 查看, blackbox clear 清空。 */

#ifdef __cplusplus
extern "C" {
#endif

/* 安装 fault 钩子，并把上一次崩溃快照落盘。需在 cache 卷挂载后调用。 */
void blackbox_init(void);

/* 记录一条启动里程碑（best-effort，cache 未就绪时静默跳过）。 */
void blackbox_note(const char *tag);

/* 上一次启动有没有崩溃记录（1=有）。蓝牙自动启动前用它避免无限重启。 */
int blackbox_had_crash(void);

#ifdef __cplusplus
}
#endif

#endif /* BLACKBOX_H */
