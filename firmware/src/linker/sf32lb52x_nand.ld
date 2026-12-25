/* sf32lb52x_nand.ld —— INK601 链接脚本（ADR-16 / ADR-02）
 *
 * ★ 本脚本存在的核心理由：RW_IRAM_RET 段的「运行地址 ≠ 文件偏移」。
 *   原厂固件里该段 VA = 0x20041240，但镜像中的加载偏移是 0x2C6E90
 *   （INK_HW_IRAM_RET_FILE_OFF）。烧录工具按文件偏移写 Flash，链接脚本如果
 *   不显式给出 `AT>`，运行时按 VA 去 XIP 窗口取到的其实是 DWARF 调试信息，
 *   表现为「复位后立刻 HardFault，换一批板子时好时坏」。
 *   这里对 .retm_text / .retm_data 一律显式 `AT> FLASH`，把坑从源头消掉。
 *
 * 内存预算（ADR-16，SRAM 只用 400 KB，其余留给 BootROM / LCPU / 栈扩展）：
 *   IRAM0     0x20000000  260 KB  栈 + 热代码/数据
 *   IRAM_RET  0x20041240  135 KB  常驻驱动：EPD 提交、触摸、PM、波形展开
 *   IRAM1     0x20062FC0    4 KB  standby 上下文（pm_reg_ctx 148 B）
 *   PSRAM     0x60360000   16 MB  帧缓冲 ×2 / 残影表 / 字形缓存 / 排版缓存
 *   FLASH     0x10000000    6 MB  XIP 窗口（映射 APP 槽）
 *
 * 段一览：
 *   .isr_vector  中断向量表（Flash）
 *   .text/.rodata  代码与只读数据（Flash XIP）
 *   .retm_text   常驻代码：唤醒后不重新加载就能跑（IRAM_RET，AT> FLASH）
 *   .retm_data   常驻已初始化数据（IRAM_RET，AT> FLASH）
 *   .data        普通已初始化数据（IRAM0，AT> FLASH）
 *   .bss         普通零初始化数据（IRAM0）
 *   .retm_bss    常驻零初始化数据（IRAM_RET）—— 唤醒路径**不清**它
 *   .pm_ctx      standby 上下文（IRAM1）
 *   .psram_save  PSRAM retention 段：standby 期间保持，唤醒后 .data/.bss 原值仍在
 *   .noinit      掉电不保证、但重启也不需要初值的数据（IRAM0）
 */

OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(Reset_Handler)

MEMORY
{
    FLASH     (rx)  : ORIGIN = 0x10000000, LENGTH = 6M
    IRAM0     (rwx) : ORIGIN = 0x20000000, LENGTH = 260K
    IRAM_RET  (rwx) : ORIGIN = 0x20041240, LENGTH = 135K
    IRAM1     (rw)  : ORIGIN = 0x20062FC0, LENGTH = 4K
    PSRAM     (rwx) : ORIGIN = 0x60360000, LENGTH = 16M
}

/* 栈顶放在 IRAM0 末尾：栈向下生长，_estack 是「栈满」边界，
 * 启动代码把它写进向量表第 0 项。 */
_estack = ORIGIN(IRAM0) + LENGTH(IRAM0);

SECTIONS
{
    .isr_vector :
    {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text .text.*)
        *(.glue_7 .glue_7t)
        . = ALIGN(4);
    } > FLASH

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    /* ---- 常驻代码：必须留在 IRAM_RET，唤醒后不依赖 Flash XIP ----
     * 显式 AT> FLASH：加载地址由链接器算出来写进 .retm_text 的 LMA，
     * 烧录工具按 LMA 落盘，运行期按 VA（0x20041240 起）执行。 */
    .retm_text :
    {
        . = ALIGN(4);
        _sretm_text = .;
        *(.retm_text .retm_text.*)
        *(.ramfunc .ramfunc.*)
        . = ALIGN(4);
        _eretm_text = .;
    } > IRAM_RET AT> FLASH
    _sidata_ret_text = LOADADDR(.retm_text);

    /* ---- 常驻已初始化数据 ---- */
    .retm_data :
    {
        . = ALIGN(4);
        _sdata_ret = .;
        *(.retm_data .retm_data.*)
        . = ALIGN(4);
        _edata_ret = .;
    } > IRAM_RET AT> FLASH
    _sidata_ret = LOADADDR(.retm_data);

    /* ---- 常驻零初始化数据 ----
     * 启动代码只在冷上电时清零；standby 唤醒路径绝不能碰它。 */
    .retm_bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sretm_bss = .;
        *(.retm_bss .retm_bss.*)
        . = ALIGN(4);
        _eretm_bss = .;
    } > IRAM_RET

    /* ---- 普通已初始化数据 ---- */
    _sidata = LOADADDR(.data);
    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data .data.*)
        . = ALIGN(4);
        _edata = .;
    } > IRAM0 AT> FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        __bss_start__ = _sbss;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
        __bss_end__ = _ebss;
    } > IRAM0

    /* ---- standby 上下文（pm_reg_ctx 148 B）---- */
    .pm_ctx (NOLOAD) :
    {
        . = ALIGN(8);
        KEEP(*(.pm_ctx))
        . = ALIGN(8);
    } > IRAM1

    /* ---- 掉电不保值的运行期数据 ---- */
    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        _snoinit = .;
        *(.noinit .noinit.*)
        . = ALIGN(4);
        _enoinit = .;
    } > IRAM0

    /* ---- PSRAM retention 段 ----
     * ADR-07：PSRAM 在 standby 期间是 retention 的，唤醒后这一段里的
     * .data/.bss 原值仍在 —— 所以唤醒恢复序列里**没有** memcpy .data。
     * 帧缓冲 / 残影表 / 字形缓存都落在这里。 */
    .psram_save (NOLOAD) :
    {
        . = ALIGN(8);
        _spsram_save = .;
        *(.psram_save .psram_save.*)
        . = ALIGN(8);
        _epsram_save = .;
    } > PSRAM

    /* 弹性余量交给 bump 分配器（hal_sf32lb52x.c 的 ink_hal_psram_alloc）。 */
    .psram_heap (NOLOAD) :
    {
        . = ALIGN(8);
        _ink_psram_heap_start = .;
        . = ORIGIN(PSRAM) + LENGTH(PSRAM);
        _ink_psram_heap_end = .;
    } > PSRAM

    .sram_ret_heap (NOLOAD) :
    {
        . = ALIGN(8);
        _ink_sram_ret_heap_start = .;
        . = ORIGIN(IRAM_RET) + LENGTH(IRAM_RET);
        _ink_sram_ret_heap_end = .;
    } > IRAM_RET

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.note.*)
        *(.comment)
    }
}

/* 调试信息保留但不进镜像：烧录工具按 LMA 落盘，DWARF 留在 ELF 里给 gdb 用。 */
PROVIDE(_ink_fw_version = 0x00010000);
