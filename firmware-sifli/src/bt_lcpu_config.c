/*
 * 经典蓝牙控制器配置（SF32LB52X rev B / A4 及以上）。
 *
 * 这颗芯片的 LCPU 跑的是 ROM + rev_b 补丁，HCPU 侧的 lcpu_img_install() 不会被调用，
 * 控制器侧的链接数、EM 缓冲布局要靠 HCPU 写 LCPU_CONFIG 区告诉 ROM。SDK 自带的
 * lcpu_rom_config_default() 只填了 BLE 相关项，经典蓝牙控制器因此没被打开：主机栈
 * 初始化能过，但第一条经典 GAP 命令发出去没人回，约 25 秒后 gap_sm_monitor_timeout
 * 断言卡死。
 *
 * 这里的 EM 布局和 act 配置照抄 SDK 的 example/bt/a2dp_sharing 与 example/bt/hfp_relay，
 * 它们是双模（BLE + 经典蓝牙）在 52X rev B 上的已知可用配置。
 */
#include <rtthread.h>
#include <string.h>
#include "bf0_hal.h"
#include "bf0_hal_lcpu_config.h"
#include "lcpu_config_type.h"

void lcpu_rom_config_default(void);

/* ROM 的 EM 缓冲布局：双模，经典 3 条 ACL + 2 条 SCO，BLE 走默认值。 */
static uint16_t g_em_offset[HAL_LCPU_CONFIG_EM_BUF_MAX_NUM] =
{
    0x178, 0x178, 0x740, 0x7A0, 0x848, 0x8B8, 0xB38, 0xCE8, 0xE80, 0x1474, 0x14DC,
    0x1AF4, 0x22F4, 0x22F4, 0x22F4, 0x22F4, 0x22F4, 0x22F4, 0x22F4, 0x22F4, 0x25F4,
    0x2614, 0x268C, 0x26DC, 0x27FC, 0x2810, 0x2824, 0x2914, 0x2924, 0x29E4, 0x2A00,
    0x3A10, 0x4E24, 0x5F04,
};

void lcpu_rom_config(void)
{
    uint8_t rev_id = __HAL_SYSCFG_GET_REVID();

    lcpu_rom_config_default();

    /* rev A 走 LCPU 镜像里的 act_config()/mem_config()，这里不用管。 */
    if (rev_id < HAL_CHIP_REV_ID_A4)
    {
        rt_kprintf("[lcpu] chip rev %d < A4, classic BT config skipped\n", (int)rev_id);
        return;
    }

    hal_lcpu_bluetooth_em_config_t em_offset;
    memcpy((void *)em_offset.em_buf, (void *)g_em_offset, HAL_LCPU_CONFIG_EM_BUF_MAX_NUM * 2);
    em_offset.is_valid = 1;
    HAL_LCPU_CONFIG_set(HAL_LCPU_CONFIG_BT_EM_BUF, &em_offset, sizeof(hal_lcpu_bluetooth_em_config_t));

    hal_lcpu_bluetooth_act_configt_t act_cfg;
    memset(&act_cfg, 0, sizeof(act_cfg));
    act_cfg.bt_max_acl = 3;
    act_cfg.bt_max_sco = 2;
    act_cfg.ble_max_iso = 0;
    /* bit0=bt_max_acl bit1=bt_max_sco bit4=ble_max_iso，其余走 ROM 默认。 */
    act_cfg.bit_valid = 1 << 4 | 1 << 1 | 1 << 0;
    HAL_LCPU_CONFIG_set(HAL_LCPU_CONFIG_BT_ACT_CFG, &act_cfg, sizeof(hal_lcpu_bluetooth_act_configt_t));

    rt_kprintf("[lcpu] chip rev %d, classic BT controller config applied (acl=3 sco=2)\n", (int)rev_id);
}

/* 诊断：LCPU 断言标志 + LCPU_CONFIG 区内容。
 * 经典蓝牙命令没人回时，先看控制器是不是自己炸了（标志 0xa5a5a5a5）。 */
static void lcpu_hexdump(const char *tag, const void *ptr, int len)
{
    const uint8_t *b = (const uint8_t *)ptr;
    rt_kprintf("%s @%08x:\n", tag, (unsigned)(uintptr_t)ptr);
    for (int i = 0; i < len; i += 16)
    {
        rt_kprintf("  %04x:", i);
        for (int j = 0; j < 16 && (i + j) < len; j++)
            rt_kprintf(" %02x", b[i + j]);
        rt_kprintf("\n");
    }
}

static int lcpuinfo(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const int rev = (int)__HAL_SYSCFG_GET_REVID();
    rt_kprintf("chip rev=%d  PMR=%08x\n", rev, (unsigned)hwp_lpsys_aon->PMR);
    /* rev < A4 的 LCPU 配置区布局与 A4 不同，且可能未映射；此时读配置区/断言标志会直接
     * 触发 HardFault 并让下次启动误判“上次崩过”。只在 A4 及以上内存转储。 */
    if (rev < HAL_CHIP_REV_ID_A4)
    {
        rt_kprintf("rev < A4: classic BT config comes from LCPU image; memory dump skipped\n");
        return 0;
    }
    volatile uint32_t *flag = (volatile uint32_t *)LCPU_ASSERT_INFO_ADDR;
    rt_kprintf("LCPU assert flag=%08x (a5a5a5a5 = LCPU asserted)\n", (unsigned)*flag);
    lcpu_hexdump("LCPU_CONFIG", (const void *)LCPU_CONFIG_START_ADDR, LCPU_CONFIG_ROM_A4_SIZE);
    return 0;
}
MSH_CMD_EXPORT(lcpuinfo, dump LCPU assert flag and config area);
