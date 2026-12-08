/* startup.c —— 启动代码：向量表 / Reset_Handler / standby 唤醒恢复
 *
 * ★ 全文件最重要的一条硬件事实（ADR-07）：
 *   PM_STANDBY 唤醒后**执行流回到 WFI 之后的下一条指令**，不重新跑 main。
 *   上下文保存在 retention SRAM（原厂结构叫 pm_reg_ctx，148 B），唤醒时由 PMU 的
 *   唤醒桩把它恢复回寄存器。所以：
 *     - 「冷上电」走 Reset_Handler：memcpy .data + 清 .bss + 跳 main；
 *     - 「standby 唤醒」走 SystemInitFromStandby：**不做** memcpy .data、**不清** .bss，
 *       只把被掉电域复位掉的外设状态（cache / FPU / 时钟）补回来，然后 return。
 *   把 memcpy .data 写进唤醒路径是原厂固件的一类典型缺陷：它会把 PSRAM retention 段
 *   里还活着的运行期数据（排版缓存、帧缓冲）用 Flash 里的初值覆盖掉，表现为
 *   「唤醒后书架回到初始状态 / 屏幕花一下」。
 *
 * ★ RW_IRAM_RET 的「运行地址 ≠ 文件偏移」：
 *   该段 VA = 0x20041240，而原厂镜像里它的加载偏移是 0x2C6E90（INK_HW_IRAM_RET_FILE_OFF）。
 *   烧录工具按文件偏移写 Flash，如果链接脚本没显式给出 `AT>` 加载地址，
 *   运行时按 VA 去 XIP 窗口取到的其实是 DWARF 调试信息而不是代码 ——
 *   表现是「复位后立刻 HardFault，且换一批板子时好时坏」。
 *   INK601 的链接脚本（src/linker/sf32lb52x_nand.ld）对 .retm_text / .retm_data
 *   一律显式写 `AT> FLASH`，把这个坑从源头消掉。
 */
#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

#if defined(INK_TARGET_SF32)

#define REG32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

/* 契约未给出的寄存器：PMU 的上电复位标志。集成阶段按 SF32LB52X 参考手册替换。 */
#ifndef INK_SF32_PMU_POR_FLAG
#define INK_SF32_PMU_POR_FLAG 0x500C0004u
#endif
#define INK_SF32_POR_MASK 0x1u

#define INK_SF32_SCB_CCR 0xE000ED14u
#define INK_SF32_CCR_DCACHE (1u << 16)
#define INK_SF32_CCR_ICACHE (1u << 17)

#define INK_PM_CTX_MAGIC 0x494E4B36u /* 'INK6'：用来判断 retention 里的上下文是否有效 */
#define INK_PM_REG_CTX_BYTES 148u    /* 原厂 pm_reg_ctx 大小，INK601 沿用同一个预算 */
#define INK_SF32_SYS_EXC 16u
#define INK_SF32_IRQ_COUNT 64u

/* 链接脚本导出的边界符号（见 src/linker/sf32lb52x_nand.ld）。 */
extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;
extern uint32_t _sidata_ret;
extern uint32_t _sdata_ret;
extern uint32_t _edata_ret;
extern uint32_t _sretm_bss;
extern uint32_t _eretm_bss;

int main(void);
void Reset_Handler(void);
void Default_Handler(void);
void SystemInitFromStandby(void);

/* standby 上下文：放 IRAM1（0x20062FC0，4 KB）。这个段在 standby 期间由 AON 域保持，
 * 唤醒后原值仍在 —— 这正是「唤醒不重新跑 main」能成立的前提。 */
typedef struct {
    uint32_t magic;
    uint32_t regs[16]; /* r0..r12 / sp / lr / pc，由唤醒桩按原厂顺序存取 */
    uint32_t xpsr;
    uint8_t reserved[INK_PM_REG_CTX_BYTES - (18u * 4u)];
} ink_pm_reg_ctx_t;

/* 大小必须是 148 B：唤醒桩是按字节偏移搬寄存器的，多一个字节都会搬错。 */
typedef char ink_pm_ctx_size_check[(sizeof(ink_pm_reg_ctx_t) == INK_PM_REG_CTX_BYTES) ? 1 : -1];

__attribute__((section(".pm_ctx"), used))
static ink_pm_reg_ctx_t s_pm_ctx;

typedef void (*ink_isr_fn_t)(void);

/* 向量表放 Flash（XIP 窗口 0x10000000 起）。只在目标构建里存在：
 * 主机构建没有中断控制器，留着只会让链接器多一份没人用的只读数据。 */
__attribute__((section(".isr_vector"), used))
const ink_isr_fn_t g_ink_vector_table[INK_SF32_SYS_EXC + INK_SF32_IRQ_COUNT] = {
    [0] = (ink_isr_fn_t)(uintptr_t)&_estack,
    [1] = Reset_Handler,
    [2] = Default_Handler, /* NMI */
    [3] = Default_Handler, /* HardFault */
    [4] = Default_Handler, /* MemManage */
    [5] = Default_Handler, /* BusFault */
    [6] = Default_Handler, /* UsageFault */
    [7] = Default_Handler, /* SecureFault */
    [11] = Default_Handler, /* SVCall */
    [12] = Default_Handler, /* DebugMon */
    [14] = Default_Handler, /* PendSV */
    [15] = Default_Handler, /* SysTick */
    /* 外部中断全部指向默认处理：骨架阶段不接具体外设 ISR，
     * 但槽位必须填满 —— 留 NULL 会让「未预期中断」直接跑飞。 */
    [16 ... (INK_SF32_SYS_EXC + INK_SF32_IRQ_COUNT - 1u)] = Default_Handler,
};

static void sys_enable_caches(void)
{
    /* standby 掉的是 HCPU 主域，SCB 的 CCR 跟着复位，cache 状态必须重开，
     * 否则唤醒后第一帧送显就会读到陈旧数据。 */
    REG32(INK_SF32_SCB_CCR) |= (INK_SF32_CCR_DCACHE | INK_SF32_CCR_ICACHE);
    __asm__ volatile("dsb sy" : : : "memory");
    __asm__ volatile("isb sy" : : : "memory");
}

static bool is_cold_boot(void)
{
    return (REG32(INK_SF32_PMU_POR_FLAG) & INK_SF32_POR_MASK) != 0u;
}

void Default_Handler(void)
{
    /* 量产构建不含 shell：这里既不打栈回溯也不复位，停住让看门狗接手。
     * 打印一串寄存器对用户没有意义，反而会拖慢故障恢复。 */
    for (;;) {
        __asm__ volatile("wfi");
    }
}

void SystemInitFromStandby(void)
{
    /* ★ 唤醒路径。执行流是从 WFI 之后进来的（PMU 唤醒桩把 s_pm_ctx 里的现场
     * 恢复回寄存器之后才跳到这里），所以这里：
     *   1. 不 memcpy .data —— PSRAM retention 段 RW_PSRAM_SAVE_DATA 里的
     *      .data/.bss 原值仍在，用 Flash 初值覆盖等于把运行期状态清掉；
     *   2. 不清 .bss —— 同上，retention .bss 里存的是排版缓存索引与残影表；
     *   3. 只补被掉电域复位的东西：cache、FPU、时钟树（时钟由 BSP 补）。
     * 返回后继续执行 WFI 的下一条指令。 */
    sys_enable_caches();
    if (s_pm_ctx.magic != INK_PM_CTX_MAGIC) {
        /* 上下文无效 = retention 掉了（电压跌落 / 冷上电误入唤醒桩）。
         * 此时不能「装作没事继续跑」，必须走完整冷启动。 */
        Reset_Handler();
    }
}

void Reset_Handler(void)
{
    uint32_t *src;
    uint32_t *dst;

    sys_enable_caches();

    /* 冷上电：.data 的初值在 Flash XIP 窗口里，必须搬进 SRAM。 */
    src = &_sidata;
    for (dst = &_sdata; dst < &_edata; ++dst) {
        *dst = *src++;
    }
    /* 常驻段（IRAM_RET）同理；它的加载地址由链接脚本的 AT> 给出，
     * 与运行地址 0x20041240 无关 —— 这就是「VA ≠ 文件偏移」那个坑的正解。 */
    src = &_sidata_ret;
    for (dst = &_sdata_ret; dst < &_edata_ret; ++dst) {
        *dst = *src++;
    }

    for (dst = &_sbss; dst < &_ebss; ++dst) {
        *dst = 0u;
    }
    /* retention .bss 只在冷上电时清：standby 唤醒走 SystemInitFromStandby，
     * 那里绝不能清它。 */
    if (is_cold_boot()) {
        for (dst = &_sretm_bss; dst < &_eretm_bss; ++dst) {
            *dst = 0u;
        }
        s_pm_ctx.magic = INK_PM_CTX_MAGIC;
    }

    (void)main();
    for (;;) {
        /* main 在 INK601 里不返回；万一返回也不能跳回 BootROM。 */
    }
}

#else /* !INK_TARGET_SF32 */

/* 主机构建没有向量表与复位入口。留一个 typedef 避免「空翻译单元」报警告。 */
typedef int ink_startup_tu_guard_t;

#endif /* INK_TARGET_SF32 */
