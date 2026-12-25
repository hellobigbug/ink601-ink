
#include "SF32Paper.h"
#include "SF32PaperRenderer.h"
#include <hourglass.h>
#include <errno.h>
#include "SF32_ButtonControls.h"
#include "SF32_TouchControls.h"
#ifndef SF32LB57X
#include "battery/ADCBattery.h"
#endif
extern "C" {
#include "dfs_fs.h"
#include "mem_map.h"
#include "rtdevice.h"
#include "bf0_hal_aon.h"
#include "spi_msd.h"
#include "bf0_pm.h"
#ifndef _WIN32
    #include "drv_flash.h"
#endif /* _WIN32 */
#include "font_ft.h"
#include "nand_extra.h"
#include "blackbox.h"
extern const EpdFont regular_font;
extern const EpdFont bold_font;
extern const EpdFont italic_font;
extern const EpdFont bold_italic_font;
extern void SD_card_power_off();
extern void SD_card_power_on();
extern rt_err_t msd_reinit(void);
/* spi_msd.c 里定义、头文件没声明：开机阶段初始化失败时会自己把 spi 设备注销 */
extern int rt_spi_msd_init(void);
extern void PowerDownCustom(void);
}
extern Battery *battery;

/* 异步刷新扫描完成信号量（单一定义，跨编译单元共享） */
struct rt_semaphore SF32PaperRenderer::s_scan_sem;

/* 诊断：统计 UI 4bpp 帧缓冲里的灰阶分布（msh fbhist） */
extern "C" void sf32_fb_histogram(void)
{
    uint32_t hist[16] = {0};
    const uint8_t *p = framebuffer1;
    const size_t n = sizeof(framebuffer1);
    for (size_t i = 0; i < n; i++)
    {
        hist[p[i] & 0x0F]++;
        hist[p[i] >> 4]++;
    }
    rt_kprintf("fbhist (%u px):", (unsigned)(n * 2));
    for (int i = 0; i < 16; i++)
        rt_kprintf(" %d=%u", i, (unsigned)hist[i]);
    rt_kprintf("\n");
}

/* 诊断：按 UI 竖屏坐标读取 4bpp 帧缓冲（msh fbdump 使用）
 * 旋转为 EPD_ROT_INVERTED_PORTRAIT：bx=y, by=EPD_HEIGHT-1-x */
extern "C" int sf32_fb_get_px(int x, int y)
{
    int bx = y;
    int by = EPD_HEIGHT - 1 - x;
    if (bx < 0 || bx >= EPD_WIDTH || by < 0 || by >= EPD_HEIGHT)
        return -1;
    uint8_t b = framebuffer1[by * (EPD_WIDTH / 2) + bx / 2];
    return (bx & 1) ? (b >> 4) : (b & 0x0F);
}

extern "C" {
extern void epd_display_request_gl16(void);
extern void epd_display_request_partial(void);
}
extern "C" void sf32_fb_black_bar_wave(int y0, int y1, int wave);

/* 诊断：在 UI 行 [y0,y1] 画一条全宽黑带并立即刷屏（msh fbblack）
 * 用于判断屏幕最底部条带是否能被正常驱动。 */
extern "C" void sf32_fb_black_bar(int y0, int y1)
{
    sf32_fb_black_bar_wave(y0, y1, 0);
}

/* wave: 0=GC16 full, 1=GL16 diff, 2=fast partial (diagnostic for edge artifacts) */
extern "C" void sf32_fb_black_bar_wave(int y0, int y1, int wave)
{
    int x, y;
    if (y0 < 0) y0 = 0;
    if (y1 > EPD_WIDTH - 1) y1 = EPD_WIDTH - 1;
    for (y = y0; y <= y1; y++)
    {
        int bx = y;
        for (x = 0; x < EPD_HEIGHT; x++)
        {
            int by = EPD_HEIGHT - 1 - x;
            uint8_t *p = &framebuffer1[by * (EPD_WIDTH / 2) + bx / 2];
            if (bx & 1) *p &= 0x0F;
            else        *p &= 0xF0;
        }
    }
    rt_device_t lcd = rt_device_find("lcd");
    if (!lcd)
    {
        rt_kprintf("fbblack: no lcd\n");
        return;
    }
    rt_device_open(lcd, RT_DEVICE_OFLAG_RDWR);
    if (wave == 1) epd_display_request_gl16();
    else if (wave == 2) epd_display_request_partial();
    else epd_display_request_full();
    rt_graphix_ops(lcd)->set_window(0, 0, LCD_HOR_RES_MAX - 1, LCD_VER_RES_MAX - 1);
    rt_graphix_ops(lcd)->draw_rect((const char *)framebuffer1, 0, 0,
                                   LCD_HOR_RES_MAX - 1, LCD_VER_RES_MAX - 1);
    rt_kprintf("fbblack rows %d..%d done\n", y0, y1);
}


void SF32Paper::sleep_filesystem()
{
#ifdef RT_USING_SPI_MSD
    SD_card_power_off();
#endif
}

void SF32Paper::wakeup_filesystem()
{
#ifdef RT_USING_SPI_MSD
    /* sleep_filesystem() 只是把引脚复用成 GPIO 下拉（并未断电），
     * 所以唤醒只需复用回 SPI1，无需重初始化卡。 */
    SD_card_power_on();
#endif
}
void SF32Paper::power_up()
{
    switch (SystemPowerOnModeGet())
    {
        case PM_REBOOT_BOOT:
        case PM_COLD_BOOT:
        {
            // power on as normal
            break;
        }
        case PM_HIBERNATE_BOOT:
        case PM_SHUTDOWN_BOOT:
        {
            if (PMUC_WSR_RTC & pm_get_wakeup_src())
            {
                // RTC唤醒
                NVIC_EnableIRQ(RTC_IRQn);
                // power on as normal
            }
            #ifdef BSP_USING_CHARGER
            else if ((PMUC_WSR_PIN0 << (pm_get_charger_pin_wakeup())) & pm_get_wakeup_src())
            {
            }
            #endif
            else if (PMUC_WSR_PIN_ALL & pm_get_wakeup_src())
            {
                rt_thread_mdelay(1000); // 延时1秒
                int val = rt_pin_read(34);//EPD_KEY3
                rt_kprintf("Power key level after 1s: %d\n", val);
                if (val != 1)
                {
                    // 按键已松开，认为是误触发，直接关机
                    rt_kprintf("Not long press, shutdown now.\n");
#ifndef SF32LB57X
                    PowerDownCustom();
#endif
                    while (1) {};
                }
                else
                {
                    // 长按，正常开机
                    rt_kprintf("Long press detected, power on as normal.\n");
                    
                }
            }
            else if (0 == pm_get_wakeup_src())
            {
                RT_ASSERT(0);
            }
            break;
        }
        default:
        {
            RT_ASSERT(0);
        }
    }
 
    if (epd_font_ft_init_builtin(32) != 0) {
        rt_kprintf("ERROR: Vector font init failed!\n");
    }
}
void SF32Paper::prepare_to_sleep()
{
#ifdef RT_USING_SPI_MSD
    SD_card_power_off();
#endif
    if (battery) 
    {
#ifndef SF32LB57X
        ADCBattery* adc_battery = static_cast<ADCBattery*>(battery);
        adc_battery->stop_battery_monitor();
#endif
    }
   
#ifndef SF32LB57X
    PowerDownCustom();
#endif
}
Renderer *SF32Paper::get_renderer()
{
#if 1 //Disable italic&bold font to save memory for support chinese font
  return new SF32PaperRenderer(
      &regular_font,
      &regular_font, //&bold_font,
      &regular_font, //&italic_font,
      &regular_font, //&bold_italic_font,
      hourglass_data,
      hourglass_width,
      hourglass_height);
#else
  return new SF32PaperRenderer(
      &regular_font,
      &bold_font,
      &italic_font,
      &bold_italic_font,
      hourglass_data,
      hourglass_width,
      hourglass_height);
#endif
}
/* TF 卡自愈：复位后卡可能停在旧状态（开机 ACMD41 超时 → rt_spi_msd_init 失败并把
 * spi 设备注销），此时 sd0 根本没注册，/sdcard 只是内部 Flash 上的空目录，书全部打不开。
 * 这里做「引脚断电 → 重新注册 sd0 → 挂载」，最多 3 次。返回 0 表示 /sdcard 已挂好。
 * 已经挂好时再调是安全的：dfs_mount 发现路径已挂会直接返回 -EINVAL，不动现有挂载。 */
extern "C" int tf_remount(void)
{
    /* 已经挂好就直接返回：断电重初始化会打断正在读写的书（打开中的章节、封面扫描）。
     * dfs_mount 对已挂载的路径只查表返回 -EINVAL，不会碰设备；没挂过则这次直接挂上。 */
    if (rt_device_find("sd0"))
    {
        rt_set_errno(0);
        int mr0 = dfs_mount("sd0", "/sdcard", "elm", 0, 0);
        if (mr0 == 0)
        {
            LOG_I("[tf] remount: mounted without power cycle");
            return 0;
        }
        if (rt_get_errno() == -EINVAL)
            return 0;   /* 路径已挂载：视为就绪 */
    }

    for (int i = 0; i < 3; i++)
    {
        SD_card_power_off();
        rt_thread_mdelay(60);
        SD_card_power_on();
        rt_thread_mdelay(60);

        if (!rt_device_find("sd0"))
        {
            /* sd0 不在：整条初始化链重来（内部会重新 attach spi 设备并 msd_init） */
            if (rt_spi_msd_init() != RT_EOK)
            {
                LOG_E("[tf] remount: spi msd init failed try%d", i);
                rt_thread_mdelay(150);
                continue;
            }
        }
        else
        {
            msd_reinit();
        }
        if (!rt_device_find("sd0"))
        {
            LOG_E("[tf] remount: sd0 still missing try%d", i);
            continue;
        }

        mkdir("/sdcard", 0777);
        /* sd0 是 STANDALONE：被别处 open 过时 dfs_mount 会 EBUSY，先关一次 */
        rt_device_t sd = rt_device_find("sd0");
        if (sd && (sd->open_flag & RT_DEVICE_OFLAG_OPEN))
            rt_device_close(sd);
        int mr = dfs_mount("sd0", "/sdcard", "elm", 0, 0);
        LOG_I("[tf] remount try%d r=%d", i, mr);
        if (mr == 0)
            return 0;
        rt_thread_mdelay(100);
    }
    LOG_E("[tf] remount failed");
    return -1;
}

void SF32Paper::start_filesystem()
{
    LOG_I("SF32Paper::start_filesystem");
#ifdef RT_USING_SPI_MSD
    /* 官方顺序：先上电 + 引脚复用回 SPI1，再初始化卡（BSP_TF_Power_Up 之后才
     * rt_spi_msd_init）。反过来的话卡是在引脚被复用成 GPIO 时初始化的，
     * 复位后偶发初始化“能过但块读全错”。 */
    SD_card_power_on();
    rt_thread_mdelay(50);
    for (int i = 0; i < 3; i++)
    {
        rt_err_t r = msd_reinit();
        LOG_I("[tf] msd_reinit try%d=%d", i, (int)r);
        if (r == RT_EOK) break;
        SD_card_power_on();
        rt_thread_mdelay(200);
    }
#endif
#ifndef _WIN32
#ifndef FS_REGION_START_ADDR
    LOG_E("Need to define file system start address!");
#endif

    char *name[2];

    LOG_I("===auto_mnt_init===\n");

    memset(name, 0, sizeof(name));

#ifdef RT_USING_SDIO
    //Waitting for SD Card detection done.
    int sd_state = mmcsd_wait_cd_changed(3000);
    if (MMCSD_HOST_PLUGED == sd_state)
    {
        LOG_I("SD-Card plug in\n");
#ifdef BSP_USING_SDMMC2
        name[0] = (char *)"sd1";
#else
        name[0] = (char *)"sd0";
#endif
    }
    else
    {
        LOG_E("No SD-Card detected, state: %d\n", sd_state);
    }
#endif /* RT_USING_SDIO */

#if defined(RT_USING_SPI_MSD)
    uint16_t time_out = 100;
    LOG_I("Waitting for SD Card detection done...");
    while (time_out --)
    {
        rt_thread_mdelay(30);
        if (rt_device_find("sd0"))
        {
            LOG_I("Found SD-Card");
            name[0] = (char *)"sd0";
            break;
        }
    }
#endif

    name[1] = (char *)"flash0";
    register_mtd_device(FS_REGION_START_ADDR, FS_REGION_SIZE, name[1]);


    /* 内部存储固定挂 /；TF 卡（若在）挂 /sdcard，书架追加扫描、USB 优先暴露 */
    if (dfs_mount("flash0", "/", "elm", 0, 0) == 0)
    {
        LOG_I("mount fs on flash0 to root success\n");
    }
    else
    {
        LOG_E("mount fs on flash0 to root fail\n");
    }
    if (rt_device_find("sd0"))
    {
        mkdir("/sdcard", 0777);
        /* 卡是 MBR+FAT32@1MB：FatFs FF_MULTI_PARTITION 按 VolToPart 自动解析分区 1。
         * 上电后卡要 ~100ms 才稳定，挂载失败按官方做法重试（含一次重新识别）。 */
        int mr = -1;
        for (int i = 0; i < 3; i++)
        {
            SD_card_power_on();
            if (i > 0) msd_reinit();
            mr = dfs_mount("sd0", "/sdcard", "elm", 0, 0);
            LOG_I("[tf] mount sd0 try%d r=%d", i, mr);
            if (mr == 0) break;
            rt_thread_mdelay(200);
        }
        if (mr == 0)
        {
            LOG_I("mount TF sd0 to /sdcard success\n");
        }
        else
        {
            LOG_E("mount TF sd0 to /sdcard fail\n");
            /* 卡在但挂不上：走自愈（断电重上电 + 重新注册 + 重挂） */
            if (tf_remount() == 0)
                LOG_I("mount TF sd0 to /sdcard success after remount\n");
        }
    }
    else
    {
        /* 开机阶段 sd0 初始化失败：没有设备就永远挂不上，必须重新注册 */
        LOG_E("sd0 not registered, try remount\n");
        if (tf_remount() == 0)
            LOG_I("mount TF sd0 to /sdcard success after remount\n");
    }

    /* NAND 空闲区扩展卷：assets(字体/资源) 与 cache(预渲染/缓存/黑匣子)。
     * 挂上后初始化黑匣子（安装 fault 钩子 + 落盘上次崩溃快照）。 */
    nand_extra_init();
    blackbox_init();
    blackbox_note("fs-ready");

#endif /* _WIN32 */
}
void SF32Paper::stop_filesystem()
{

}
ButtonControls *SF32Paper::get_button_controls(rt_mq_t ui_queue)
{
  return new SF32_ButtonControls(
    [ui_queue](UIAction action)
    {
      rt_mq_send(ui_queue, &action, sizeof(UIAction));
    }
  );
}

TouchControls *SF32Paper::get_touch_controls(Renderer *renderer, rt_mq_t ui_queue)
{
  return new SF32_TouchControls(renderer, [ui_queue](UIAction action)
  {
    rt_mq_send(ui_queue, &action, sizeof(UIAction));
  });
}

