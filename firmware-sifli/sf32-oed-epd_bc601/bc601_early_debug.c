/* bc601_early_debug.c — 自研固件最早期诊断（只依赖寄存器，不依赖任何初始化）
 *
 * 每调用一次 bc_early_mark("[Xn]")：
 *   1. 往 RTC 备份寄存器 BKP7R(0x500cb04c) 写阶段码（跨复位保持，可事后用官方固件的 msh 读回）
 *   2. 往调试串口 UART1(TX=PA19, 1000000bps) 打印同一阶段码
 *
 * 阶段码编码（第三位为十六进制数字）：
 *   [M0]~[MF]  SystemInit / bootloader 主流程 → 0xBC6000NN
 *   [P1]~[P5]  HAL_PreInit 后半               → 0xBC6001NN   (s[1]=='P')
 *   [Q1]~[QF]  HAL_PreInit 前半               → 0xBC6002NN   (s[1]=='Q')
 *   B1~B8      rt_hw_board_init               → 0xBC61000N  (在 bc601_board_init.c 里)
 * bit[15:12] = 启动次数计数：每次执行到 [M0] 就加 1(模 16)，用来识别芯片反复复位。
 *
 * 注意：本文件在 bootloader 和主程序里都会被编译；SystemInit 早于 .bss 清零，
 *       所以这里的静态变量必须自带魔数判断，不能假定初值为 0。
 */
#include <stdint.h>
#include <string.h>
#include "bf0_hal.h"

#define BC_BKP7R       (*(volatile uint32_t *)0x500cb04Cu)
#define BC_UART_MAGIC  0x55AA1234u

static uint32_t bc_pass;
static uint32_t bc_uart_magic;

static void bc_uart_init(void)
{
    /* 先记下 ROM 留下的 USART1 配置(BKP8R: 高16位=CR1, 低16位=BRR)，供事后分析 */
    *(volatile uint32_t *)0x500cb050u = ((hwp_usart1->CR1 & 0xFFFFu) << 16) | (hwp_usart1->BRR & 0xFFFFu);

    /* ⚠️ 只做最小改动：仅把 TX 引脚复用为 USART1、仅打开发送使能。
     * 接收使能、波特率、其余控制位以及 RX 引脚全部保持 ROM 原样——刷机工具靠这些原样配置
     * 才能进入调试模式；之前把 CR1 整个重写(接收位被关)导致设备无法连接，只能靠磁铁下载模式救回。 */
    HAL_PIN_Set(PAD_PA31, USART1_TXD, PIN_NOPULL, 1);  /* BC-601: PA19 被 EPD_OE 占用，迁到 PA31 */
    hwp_usart1->CR1 |= USART_CR1_TE;
    bc_uart_magic = BC_UART_MAGIC;
}

static void bc_putc(char c)
{
    uint32_t guard = 0;
    while ((hwp_usart1->ISR & UART_FLAG_TXE) == 0)
    {
        if (++guard > 200000u)
            return;
    }
    hwp_usart1->TDR = (uint32_t)(uint8_t)c;
}

void bc_early_mark(const char *s)
{
    uint32_t c = (uint32_t)s[2];
    uint32_t stage = (c >= '0' && c <= '9') ? c - '0' : ((c | 0x20u) - 'a' + 10u);
    uint32_t base  = (s[1] == 'P') ? 0xBC600100u   /* HAL_PreInit 后半段 */
                   : (s[1] == 'Q') ? 0xBC600200u   /* HAL_PreInit 前半段 */
                   : (s[1] == 'C') ? 0xBC600300u   /* 调度器/线程启动 */
                   : (s[1] == 'B') ? 0xBC610000u   /* rt_hw_board_init / 内核启动 */
                   :                 0xBC600000u;  /* SystemInit / bootloader */

    if (s[1] == 'M' && stage == 0)
        bc_pass = (((BC_BKP7R >> 12) & 0xFu) + 1u) & 0xFu;
    BC_BKP7R = base | (bc_pass << 12) | stage;

    #ifdef BC601_NO_UART_MARK
    /* 纯备份寄存器模式：完全不碰 UART/HAL_PIN_Set，排查早期外设访问挂起 */
#else
    if (bc_uart_magic != BC_UART_MAGIC)
        bc_uart_init();
    bc_putc(s[0]); bc_putc(s[1]); bc_putc(s[2]); bc_putc(s[3]);
    bc_putc('\r'); bc_putc('\n');
#endif
}

/* 诊断用：在当前位置反复打印阶段码约 sec 秒，给串口监听留出抓取时间 */
void bc_early_hold(const char *s, uint32_t sec)
{
    uint32_t i, n = sec * 20u;
    for (i = 0; i < n; i++)
    {
        HAL_Delay_us(50000);
        bc_early_mark(s);
    }
}

/* 仅在 SBL 里使用的 ROM 版调用：ROM bootloader 会把 "SFBL" 标签和错误码通过
 * 同一个 UART 打出来，所以 SBL 主流程打印阶段码时直接走这条通道即可。 */
#ifdef CFG_BOOTLOADER
#include <board.h>

void boot_uart_tx(USART_TypeDef *uart, uint8_t *data, int len);

static void bc_sbl_put(const char *s)
{
    boot_uart_tx(hwp_usart1, (uint8_t *)s, (int)strlen(s));
}

/* sbl_entry_mark 在 SBL 的 main() 开头调用一次：
 *   - 初始化 UART1（TX=PA19，1M 波特率沿用 ROM 设置）
 *   - 打印 "[SBL]"（SBL 入口）
 * 只做“使能发送 + TX 引脚复用”，不改波特率/接收，避免破坏 ROM/刷机工具的串口状态。 */
void sbl_entry_mark(const char *s)
{
    HAL_PIN_Set(PAD_PA31, USART1_TXD, PIN_NOPULL, 1);  /* BC-601: PA19 被 EPD_OE 占用，迁到 PA31 */
    hwp_usart1->CR1 |= USART_CR1_TE;
    bc_sbl_put(s);
    bc_sbl_put("\r\n");
}

/* 调试用：打印 "标签=0x%08x"，用于观察 SBL 变量（镜像长度、地址等） */
void sbl_entry_hex(const char *s, uint32_t v)
{
    char buf[48];
    int n = 0;
    const char *p;
    for (p = s; *p && n < 24; p++) buf[n++] = *p;
    buf[n++] = '='; buf[n++] = '0'; buf[n++] = 'x';
    for (int i = 28; i >= 0; i -= 4)
    {
        uint8_t d = (v >> i) & 0xF;
        buf[n++] = d < 10 ? '0' + d : 'A' + d - 10;
    }
    buf[n++] = '\r'; buf[n++] = '\n';
    HAL_PIN_Set(PAD_PA31, USART1_TXD, PIN_NOPULL, 1);  /* BC-601: PA19 被 EPD_OE 占用，迁到 PA31 */
    hwp_usart1->CR1 |= USART_CR1_TE;
    boot_uart_tx(hwp_usart1, (uint8_t *)buf, n);
}
#endif /* CFG_BOOTLOADER */
