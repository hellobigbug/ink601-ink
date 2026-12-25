#include <rtthread.h>
#include <dfs_posix.h>
#include <string.h>
#include "blackbox.h"
#include "nand_extra.h"
#include "fs_guard.h"

/* RTC BKP 寄存器（BKP0R=0x500cb030，每格 4 字节），跨复位保持。
 * 5=崩溃魔数+CFSR 低 16 位，6=故障 PC，9=故障 LR。
 * 5/6/9 在 SDK 枚举里是 OTA_FORCE_MODE/WDT_STATUS/MODULE_RECORD，本固件不使用这些语义。
 * 7 是启动阶段码（bc601_board_init.c / bc601_early_debug.c 写入），只读不改。
 * 注意：board init 早期调试曾把控制台指针写进 BKP8/9，会覆盖故障 LR，已移除。 */
#define BB_BKP5 (*(volatile uint32_t *)0x500cb044u)
#define BB_BKP6 (*(volatile uint32_t *)0x500cb048u)
#define BB_BKP7 (*(volatile uint32_t *)0x500cb04cu)
#define BB_BKP9 (*(volatile uint32_t *)0x500cb054u)

#define BB_MAGIC 0xBB5A0000u
/* BKP8 用来区分「硬件异常」和「协议栈断言」两种现场，BKP6/BKP9 的含义随之不同。 */
#define BB_BKP8 (*(volatile uint32_t *)0x500cb050u)
#define BB_KIND_FAULT  0xFA017000u
#define BB_KIND_ASSERT 0xA55E7000u

#define BB_CFSR (*(volatile uint32_t *)0xE000ED28u)
#define BB_HFSR (*(volatile uint32_t *)0xE000ED2Cu)

/* 日志写到 TF 卡上用户看得见的目录：插上电脑或用文件页都能直接看到。
 * 内部 /cache 卷和根分区用户看不到，而且根分区只有 3 MB，日志会把它写满。 */
#define BB_LOG_DIR  "/sdcard/logs"
#define BB_LOG_PATH BB_LOG_DIR "/blackbox.log"
#define BB_LOG_MAX  (256 * 1024)

extern volatile int g_usb_storage_ready;

/* 与 cpuport.c 的 exception_stack_frame 布局一致（钩子收到的就是它）。 */
struct bb_frame
{
    uint32_t r0, r1, r2, r3, r12, lr, pc, psr;
};

static rt_err_t bb_fault_hook(void *context)
{
    struct bb_frame *f = (struct bb_frame *)context;
    /* 只做寄存器存储，绝不 printf/malloc/碰盘。 */
    BB_BKP6 = f->pc;
    BB_BKP9 = f->lr;
    BB_BKP8 = BB_KIND_FAULT;
    BB_BKP5 = BB_MAGIC | (BB_CFSR & 0xFFFFu);
    /* 故障现场存好就复位：SDK 默认处理会停在 HardFault 优先级里死循环，
     * 看门狗又关着，不复位就只能拔电池。崩溃记录下次启动会写进日志。 */
    {
        extern void rt_hw_cpu_reset(void);
        for (volatile int i = 0; i < 200000; ++i) { }   /* 留一点时间让串口把已排队的内容吐完 */
        rt_hw_cpu_reset();
    }
    return -RT_ERROR;
}

/* RT_ASSERT 的钩子：协议栈断言（比如蓝牙 GAP 状态机超时）默认会停在死循环里，
 * 只能拔电池。这里记下函数和行号后直接复位，下次启动把现场写进日志。 */
static void bb_assert_hook(const char *ex_string, const char *func, rt_size_t line)
{
    (void)ex_string;
    BB_BKP6 = (uint32_t)line;
    BB_BKP9 = (uint32_t)func;
    BB_BKP8 = BB_KIND_ASSERT;
    BB_BKP5 = BB_MAGIC;
    {
        extern void rt_hw_cpu_reset(void);
        for (volatile int i = 0; i < 200000; ++i) { }
        rt_hw_cpu_reset();
    }
}

static void bb_append(const char *line)
{
    /* U 盘模式下 TF 卡归电脑所有，固件再写会破坏文件系统。 */
    if (g_usb_storage_ready)
        return;
    /* 空间不够就不写：写满之后 FAT 写入会断言崩机。 */
    if (!fs_guard_room_at("/sdcard", strlen(line) + 4096u, 512u * 1024u))
        return;
    mkdir(BB_LOG_DIR, 0777);
    int fd = open(BB_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0)
        return;
    write(fd, line, strlen(line));
    close(fd);
}

/* 上一次启动有没有留下崩溃记录（蓝牙自动启动前会看这个）。 */
static int s_had_crash;

int blackbox_had_crash(void)
{
    return s_had_crash;
}

void blackbox_note(const char *tag)
{
    char buf[64];
    rt_snprintf(buf, sizeof(buf), "note %s\n", tag ? tag : "?");
    bb_append(buf);
}

void blackbox_init(void)
{
    extern void rt_hw_exception_install(rt_err_t (*exception_handle)(void *context));
    rt_hw_exception_install(bb_fault_hook);
    rt_assert_set_hook(bb_assert_hook);

    /* 日志过大则轮转，避免无限增长。 */
    struct stat st;
    if (stat(BB_LOG_PATH, &st) == 0 && st.st_size > BB_LOG_MAX)
        unlink(BB_LOG_PATH);

    uint32_t snap = BB_BKP5;
    if ((snap & 0xFFFF0000u) == BB_MAGIC)
    {
        s_had_crash = 1;
        char buf[128];
        if (BB_BKP8 == BB_KIND_ASSERT)
        {
            rt_snprintf(buf, sizeof(buf),
                        "ASSERT func=%08x line=%u stage=%08x\n",
                        (unsigned)BB_BKP9, (unsigned)BB_BKP6, (unsigned)BB_BKP7);
        }
        else
        {
            rt_snprintf(buf, sizeof(buf),
                        "CRASH pc=%08x lr=%08x cfsr_lo=%04x stage=%08x\n",
                        (unsigned)BB_BKP6, (unsigned)BB_BKP9,
                        (unsigned)(snap & 0xFFFFu), (unsigned)BB_BKP7);
        }
        BB_BKP8 = 0;
        bb_append(buf);
        BB_BKP5 = 0; /* 清除快照，避免重复落盘 */
    }

    bb_append("boot\n");
}

static void bb_dump(void)
{
    rt_kprintf("BKP live: magic=%08x pc=%08x lr=%08x stage=%08x\n",
               (unsigned)BB_BKP5, (unsigned)BB_BKP6,
               (unsigned)BB_BKP9, (unsigned)BB_BKP7);
    int fd = open(BB_LOG_PATH, O_RDONLY, 0);
    if (fd < 0)
    {
        rt_kprintf("(empty)\n");
        return;
    }
    char buf[128];
    int n;
    while ((n = read(fd, buf, sizeof(buf) - 1)) > 0)
    {
        buf[n] = 0;
        rt_kprintf("%s", buf);
    }
    close(fd);
}

static void blackbox(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "sim") == 0)
    {
        /* 受控自测：写假崩溃快照后复位，验证下次启动落盘，不真炸机。 */
        BB_BKP6 = 0x10001234u;
        BB_BKP9 = 0x10005678u;
        BB_BKP5 = BB_MAGIC | 0x1234u;
        rt_kprintf("blackbox sim: snapshot written, resetting\n");
        rt_thread_mdelay(50);
        extern void rt_hw_cpu_reset(void);
        rt_hw_cpu_reset();
        return;
    }
    if (argc >= 2 && strcmp(argv[1], "clear") == 0)
    {
        unlink(BB_LOG_PATH);
        BB_BKP5 = 0;
        rt_kprintf("blackbox cleared\n");
        return;
    }
    bb_dump();
}
MSH_CMD_EXPORT(blackbox, crash and boot log [clear]);
