#include <rtthread.h>
#include <rthw.h>
#include <rtdevice.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <string>
#include <board.h>
#include <bf0_hal.h>
#include <dfs_posix.h>
#include "drivers/usb_device.h"
#include "drivers/usb_common.h"
#include "book_progress.h"
#include "EpubList/EpubList.h"
#include "EpubList/Epub.h"
#include "epub_mem.h"
#include "boards/Board.h"
#include "boards/controls/Actions.h"
#include "epub_screen.h"
#include "boards/SF32PaperRenderer.h"
#include "gui_app_pm.h"
#include "bf0_pm.h"
#include "type.h"
#include "reading_settings.h"
#include "font_manager.h"
#include "font_ft.h"
#include "ulog.h"
#include "ui/ui_app.h"
#include "ui/page_root.h"
#include "ui/page_reader.h"
#include "ui/turn_queue.h"
#include "ui/page_power_menu.h"
#include "ui/ui_settings.h"
#include "ui/refresh_preset.h"
#include "ui/ui_board.h"
#include "ui/ui_power.h"
#include "ui/ui_battery_log.h"
#include "ui/ui_gpu.h"
#include "ui/kk_ui.h"
#include "ui/ui_covers.h"
#include "ui/page_album.h"
#include "fs_job.h"
#include "blackbox.h"
#ifndef SF32LB57X
#include "boards/battery/ADCBattery.h"
#endif

#undef LOG_TAG
#undef DBG_LEVEL
/* 发布版日志降级：默认只留 WARNING 及以上；调试构建加 INK601_DEBUG_LOG
 * （SConstruct 读同名环境变量，INK601_DEBUG_LOG=1 scons ...）恢复全量日志。 */
#ifdef INK601_DEBUG_LOG
#define  DBG_LEVEL            DBG_LOG
#else
#define  DBG_LEVEL            DBG_WARNING
#endif
#define LOG_TAG                "EPUB.main"
#define TIMEOUT_SHUTDOWN_TIME 5 // 默认关机超时（小时）；0 表示不关机
#include <rtdbg.h>



extern "C"
{
  #include "pan.h"
#include "ble_notify.h"
#include "mem_section.h"
#include "bf0_sibles_nvds.h"
#include "bf0_ble_common.h"
  #include "time_sync.h"
#include "web_upload.h"
  int main();
  rt_uint32_t heap_free_size(void);
  extern const uint8_t low_power_map[];
  extern const uint8_t chargeing_map[];
  extern const uint8_t welcome_map[];
  extern const uint8_t shutdown_map[];
  extern const uint32_t bluetooth_icon_width;
  extern const uint32_t bluetooth_icon_height;
  extern const uint8_t bluetooth_connected_map[];
  extern const uint8_t bluetooth_disconnected_map[];
  // 内置 TTF（font/DroidSansFallback.ttf 经 ConvertFont 生成）
#if !KIIKO_FONT_EXTERNAL
  extern const unsigned char epub_ttf_data[];
  extern const int epub_ttf_data_size;
#endif
  void SD_card_power_on(void);
  rt_err_t msd_reinit(void);
  /* TF 卡自愈重挂：sd0 没注册或 /sdcard 没挂上时用（见 SF32Paper.cpp） */
  int tf_remount(void);
  void bc601_tf_power_cycle(void);
  /* 写卡线程的“已停在任务边界”查询：U 盘模式卸载 /sdcard 与 / 之前必须全部为 1，
   * 否则这两个模块仍可能持有句柄写卡 → 卸载瞬间写坏 FAT。 */
  int web_upload_parked(void);
  int bt_file_parked(void);
  extern volatile int g_usb_storage_ready;
  int usbd_vbus_present(void);
  uint8_t usbd_devctl_read(void);
  void usbd_regs_read(uint32_t *power, uint32_t *usbcfg, uint32_t *faddr);
}

const char *TAG = "main";

// 新系统 UI：页面栈与手势识别
static UiApp *g_ui = nullptr;
static UiGestureRecognizer g_ui_gesture;

// 系统页状态（欢迎/低电/充电）；常规页面由 UiApp 页面栈管理
AppUIState ui_state = MAIN_PAGE;
// the state data for the epub list and reader
EpubListState epub_list_state;

// 最近一次真实打开并阅读的书本索引（-1 表示无记录）
int g_last_read_index = -1;

// 空闲休眠是否已执行过落盘（唤醒后清除）
static bool have_idle_state = false;

/* ---- 书籍进度持久化 ---- */
void apply_saved_progress(void)
{
    static book_progress_entry ents[BOOK_PROGRESS_MAX_BOOKS];
    char last[BOOK_PROGRESS_MAX_PATH] = {0};
    int n = book_progress_load(ents, BOOK_PROGRESS_MAX_BOOKS, last, sizeof(last));
    if (n > 0)
    {
        for (int i = 0; i < epub_list_state.num_epubs; i++)
        {
            for (int j = 0; j < n; j++)
            {
                if (!strcmp(epub_list_state.epub_list[i].path, ents[j].path))
                {
                    epub_list_state.epub_list[i].current_section = ents[j].current_section;
                    epub_list_state.epub_list[i].current_page = ents[j].current_page;
                    epub_list_state.epub_list[i].current_offset = ents[j].current_offset;
                    epub_list_state.epub_list[i].progress_permille = ents[j].current_permille;
                    epub_list_state.epub_list[i].total_sections = ents[j].total_sections;
                    break;
                }
            }
        }
    }
    if (last[0])
    {
        for (int i = 0; i < epub_list_state.num_epubs; i++)
        {
            if (!strcmp(epub_list_state.epub_list[i].path, last))
            {
                g_last_read_index = i;
                break;
            }
        }
    }
}

volatile int g_progress_save_pending = 0;

void save_reading_progress(void)
{
    g_progress_save_pending = 0;
    static book_progress_entry ents[BOOK_PROGRESS_MAX_BOOKS];
    int n = epub_list_state.num_epubs;
    if (n <= 0)
        return;
    if (n > BOOK_PROGRESS_MAX_BOOKS)
        n = BOOK_PROGRESS_MAX_BOOKS;
    memset(ents, 0, sizeof(ents));
    for (int i = 0; i < n; i++)
    {
        strncpy(ents[i].path, epub_list_state.epub_list[i].path, BOOK_PROGRESS_MAX_PATH - 1);
        ents[i].current_section = epub_list_state.epub_list[i].current_section;
        ents[i].current_page = epub_list_state.epub_list[i].current_page;
        ents[i].current_offset = epub_list_state.epub_list[i].current_offset;
        ents[i].current_permille = epub_list_state.epub_list[i].progress_permille;
        ents[i].total_sections = epub_list_state.epub_list[i].total_sections;
    }
    const char *last = NULL;
    if (g_last_read_index >= 0 && g_last_read_index < n)
        last = epub_list_state.epub_list[g_last_read_index].path;
    book_progress_save(ents, n, last);
}

/* 把翻页/设置产生的落盘请求放到刷屏之后执行：屏幕刷新先提交，
 * 小文件写入与 EPD 波形扫描异步重叠，不再挡在点击→出画面之间。 */
static void ui_flush_deferred_saves(void)
{
    if (g_progress_save_pending) save_reading_progress();
    reading_settings_flush_save();
    ui_settings_flush_save();
}

static volatile int g_pan_init_state = 0;

L2_NON_RET_BSS_SECT_BEGIN(pan_init_stack)
L2_NON_RET_BSS_SECT(pan_init_stack, ALIGN(8) static uint8_t s_pan_init_stack[16384]);
L2_NON_RET_BSS_SECT_END
static struct rt_thread s_pan_init_thread;

static void pan_init_thread_entry(void *parameter)
{
  const char *local_name = (const char *)parameter;
  rt_err_t result = pan_service_init(local_name);
  if (result != RT_EOK)
  {
    g_pan_init_state = 0;
    bluetooth_ui_enabled = false;
    bluetooth_start_failed = 1;
    ui_settings().bt_enabled = 0;
    ui_settings_save_deferred();
    ui_request_redraw = 1;
    ulog_w("main", "PAN service init failed: %d", result);
    return;
  }

  bluetooth_start_failed = 0;
  g_pan_init_state = 2;
  /* BLE 广播 + 手机通知（ANCS）+ 手机对时（TIPC） */
  ble_notify_init(local_name);
  if (!bluetooth_ui_enabled)
    pan_service_set_enabled(RT_FALSE);

  /* 线程不能退出：SDK 的 sifli_ble_enable() 是从当前线程把协议栈拉起来的，
   * 官方示例里调用它的 main() 一直活着。这个线程一退出，协议栈后续的确认消息
   * 可能没人处理，经典 GAP 状态机就会一直等到超时断言。 */
  while (1)
  {
    rt_thread_mdelay(1000);
  }
}

static rt_err_t pan_init_start(const char *local_name)
{
  if (g_pan_init_state != 0) return RT_EOK;
  bluetooth_start_failed = 0;
  /* 静态线程 + PSRAM 栈：SRAM 堆紧张时 8KB 动态栈会创建失败，蓝牙就起不来。 */
  if (rt_thread_init(&s_pan_init_thread, "pan_init", pan_init_thread_entry, (void *)local_name,
                    s_pan_init_stack, sizeof(s_pan_init_stack), 18, 20) != RT_EOK)
    return -RT_ENOMEM;
  g_pan_init_state = 1;
  rt_thread_startup(&s_pan_init_thread);
  return RT_EOK;
}

/* 串口调试命令：bt on / bt off / bt stat。
 * 不用点界面就能反复起停蓝牙，方便定位协议栈卡在哪一步。 */
static int bt_cmd(int argc, char **argv)
{
  rt_uint32_t total = 0, used = 0, max_used = 0;
  rt_memory_info(&total, &used, &max_used);

  if (argc >= 2 && strcmp(argv[1], "on") == 0)
  {
    bluetooth_ui_enabled = true;
    ui_settings().bt_enabled = 1;
    ui_settings_save_deferred();
    rt_err_t r = (g_pan_init_state == 0) ? pan_init_start("EPD_Reader")
                                         : pan_service_set_enabled(RT_TRUE);
    rt_kprintf("bt on -> %d (init_state %d)\n", (int)r, g_pan_init_state);
  }
  else if (argc >= 2 && strcmp(argv[1], "off") == 0)
  {
    bluetooth_ui_enabled = false;
    ui_settings().bt_enabled = 0;
    ui_settings_save_deferred();
    if (g_pan_init_state == 2)
      pan_service_set_enabled(RT_FALSE);
    rt_kprintf("bt off (init_state %d)\n", g_pan_init_state);
  }

  rt_kprintf("bt: init_state=%d ready=%d acl=%d pan=%d | heap total=%u used=%u max=%u free=%u\n",
             g_pan_init_state,
             pan_service_is_ready() ? 1 : 0,
             pan_service_is_bt_connected() ? 1 : 0,
             pan_service_is_pan_connected() ? 1 : 0,
             (unsigned)total, (unsigned)used, (unsigned)max_used,
             (unsigned)(total - used));
  return 0;
}
MSH_CMD_EXPORT(bt_cmd, bluetooth on|off|stat);

/* 蓝牙协议栈启动时会去 NVDS 读 LE 的 P-256 密钥对，读不到就现场生成一份。
 * 这颗芯片的控制器 ROM 不回生成命令，协议栈就会卡在状态机里直到超时断言。
 * 这里把一对合法的固定密钥写进 NVDS（并打开"用 NVDS 里的固定私钥"开关），
 * 让协议栈跳过生成这一步。必须在蓝牙已经起来（NVDS 初始化完）之后执行。 */
static void bt_write_nvds_tag(uint8_t tag, const uint8_t *data, uint16_t len)
{
  sifli_nvds_write_tag_t *t = (sifli_nvds_write_tag_t *)rt_malloc(sizeof(sifli_nvds_write_tag_t) + len);
  if (t == RT_NULL)
  {
    rt_kprintf("btp256: alloc %u failed\n", (unsigned)len);
    return;
  }
  t->is_flush = 1;
  t->type = BLE_UPDATE_ALWAYS;
  t->value.tag = tag;
  t->value.len = len;
  memcpy(t->value.value, data, len);
  uint8_t ret = sifli_nvds_write_tag_value(t);
  rt_kprintf("btp256: tag 0x%02x len %u -> %d\n", (unsigned)tag, (unsigned)len, (int)ret);
  rt_free(t);
}

static int btp256_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  /* secp256r1 合法密钥对（d 与 d*G），固定值，只用于让协议栈跳过密钥生成。 */
  static const uint8_t priv[32] =
  {
    0xa6, 0x79, 0x91, 0x84, 0x5a, 0xe8, 0x1f, 0xe2, 0x4f, 0xc7, 0xc3, 0x2d, 0xe9, 0xce, 0x27, 0xa3,
    0x0a, 0xff, 0xdd, 0xca, 0xcb, 0xad, 0x1f, 0x8f, 0x39, 0x12, 0x5c, 0x7f, 0x54, 0x5c, 0x31, 0xa0,
  };
  static const uint8_t pub[64] =
  {
    0x28, 0x70, 0xf6, 0xf0, 0x21, 0x2e, 0x91, 0x17, 0x5d, 0x46, 0x21, 0x26, 0x33, 0x07, 0x07, 0xf6,
    0x99, 0xd6, 0xbe, 0xd0, 0xab, 0x97, 0xdf, 0xde, 0xf5, 0x1f, 0xf0, 0xe1, 0x67, 0x03, 0x87, 0xf4,
    0xac, 0x6e, 0x5b, 0xe1, 0x80, 0xf8, 0x32, 0xae, 0xb3, 0xc2, 0x16, 0xa6, 0x52, 0x51, 0x8a, 0xaf,
    0x56, 0x65, 0x34, 0x45, 0xd6, 0xeb, 0x8c, 0x15, 0xe5, 0x07, 0x21, 0x85, 0x99, 0xa0, 0xf0, 0x52,
  };
  static const uint8_t use_fixed = 1;

  bt_write_nvds_tag(NVDS_STACK_TAG_LE_PRIVATE_KEY_P256, priv, sizeof(priv));
  bt_write_nvds_tag(NVDS_STACK_TAG_LE_PUBLIC_KEY_P256, pub, sizeof(pub));
  bt_write_nvds_tag(NVDS_STACK_TAG_LE_DBG_FIXED_P256_KEY, &use_fixed, 1);
  rt_kprintf("btp256: flush -> %d\n", (int)sifli_nvds_flush());
  return 0;
}
MSH_CMD_EXPORT(btp256_cmd, write fixed LE P256 key pair into NVDS);

/* 蓝牙地址按芯片 UID 生成并写进 NVDS（重启后生效）。
 * 出厂默认地址是 12:34:56:78:AB:CD，多台设备会撞地址，手机也容易记错。 */
static int btaddr_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  bd_addr_t addr;
  memset(&addr, 0, sizeof(addr));
  int ret = bt_mac_addr_generate_via_uid_v2(&addr);
  if (ret != 0)
  {
    rt_kprintf("btaddr: uid v2 failed (%d), try random\n", ret);
    ret = bt_mac_addr_generate_rand_addr_via_uid(&addr);
  }
  if (ret != 0)
  {
    rt_kprintf("btaddr: generate failed %d\n", ret);
    return 0;
  }
  rt_kprintf("btaddr: new addr %02x:%02x:%02x:%02x:%02x:%02x\n",
             addr.addr[5], addr.addr[4], addr.addr[3], addr.addr[2], addr.addr[1], addr.addr[0]);
  bt_write_nvds_tag(NVDS_STACK_TAG_BD_ADDRESS, addr.addr, 6);
  rt_kprintf("btaddr: flush -> %d (重启后生效)\n", (int)sifli_nvds_flush());
  return 0;
}
MSH_CMD_EXPORT(btaddr_cmd, generate unique BD address from chip UID);

/* 清掉诊断时写进去的固定 P256 密钥：把"用 NVDS 固定私钥"的开关关掉，
 * 协议栈会回到自己生成密钥。 */
static int btp256_clear_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  static const uint8_t off = 0;
  bt_write_nvds_tag(NVDS_STACK_TAG_LE_DBG_FIXED_P256_KEY, &off, 1);
  rt_kprintf("btp256clear: flush -> %d\n", (int)sifli_nvds_flush());
  return 0;
}
MSH_CMD_EXPORT(btp256_clear_cmd, stop using the fixed NVDS P256 key);

/* 干净重启（不写崩溃记录），用来验证蓝牙按存盘开关自动启动。 */
static int reboot_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  extern void rt_hw_cpu_reset(void);
  rt_kprintf("rebooting\n");
  rt_thread_mdelay(50);
  rt_hw_cpu_reset();
  return 0;
}
MSH_CMD_EXPORT(reboot_cmd, reboot the device);

Battery *battery = nullptr;
// 给open_tp_lcd和close_tp_lcd用的
Renderer *renderer = nullptr;
TouchControls *touch_controls = nullptr;
rt_mq_t ui_queue = RT_NULL;

static void ui_drain_touch_queue(bool dispatch);

/* ---- 系统页（欢迎/低电/充电/关机）沿用旧式状态栏绘制 ---- */

void draw_battery_level(Renderer *renderer, float voltage, float percentage)
{
  renderer->set_margin_top(0);
  int width = 40;
  int height = 20;
  int margin_right = 5;
  int margin_top = 10;
  int xpos = renderer->get_page_width() - width - margin_right;
  int ypos = margin_top;
  int percent_width = width * percentage / 100;
  renderer->fill_rect(xpos, ypos, width, height, 255);
  renderer->fill_rect(xpos + width - percent_width, ypos, percent_width, height, 0);
  renderer->draw_rect(xpos, ypos, width, height, 0);
  renderer->fill_rect(xpos - 4, ypos + height / 4, 4, height / 2, 0);
  renderer->set_margin_top(35);
}

void draw_lightning(Renderer *renderer, int x, int y, int size) {
    const float tilt_factor = 0.3f;
    int tri1_A_x = x + 1;
    int tri1_A_y = y + 1;
    int tri1_B_x = tri1_A_x - size/4;
    int tri1_B_y = tri1_A_y + (int)(size/4 * tilt_factor);
    int tri1_C_x = tri1_A_x + (int)(size/2 * tilt_factor);
    int tri1_C_y = tri1_A_y - size/2;
    renderer->fill_triangle(tri1_A_x, tri1_A_y, tri1_B_x, tri1_B_y, tri1_C_x, tri1_C_y, 0);

    int tri2_D_x = x;
    int tri2_D_y = y;
    int tri2_E_x = tri2_D_x + size/4;
    int tri2_E_y = tri2_D_y - (int)(size/4 * tilt_factor);
    int tri2_F_x = tri2_D_x - (int)(size/2 * tilt_factor);
    int tri2_F_y = tri2_D_y + size/2;
    renderer->fill_triangle(tri2_D_x, tri2_D_y, tri2_E_x, tri2_E_y, tri2_F_x, tri2_F_y, 0);
}

void draw_charge_status(Renderer *renderer, Battery *battery)
{
    const int icon_size = 30;
    int battery_width = 40;
    int margin_right = 0;
    int margin_top = 3;
    int xpos = renderer->get_page_width() - battery_width - margin_right - icon_size - 4;
    int ypos = margin_top;

    if (battery->is_charging())
    {
      draw_lightning(renderer, xpos + icon_size/2, ypos + icon_size/2, icon_size);
    }
}

// 蓝牙状态图标：仅在蓝牙 UI 开启时显示
void draw_bluetooth_status(Renderer *renderer, bool enabled, bool connected)
{
  int battery_width = 40;
  int charge_icon_size = 30;
  int charge_margin_right = 0;
  int charge_margin_top = 3;
  int charge_x = renderer->get_page_width() - battery_width - charge_margin_right - charge_icon_size - 4;
  int xpos = charge_x - (int)bluetooth_icon_width - 3;
  int ypos = charge_margin_top + ((charge_icon_size - (int)bluetooth_icon_height) / 2) +2;

  if (!enabled)
  {
    // show_img 不加 margin 偏移，用全白 buffer 覆盖图标区域以清除旧图标
    static uint8_t white_buf[(24 * 24) / 2];
    static bool white_init = false;
    if (!white_init) { memset(white_buf, 0xFF, sizeof(white_buf)); white_init = true; }
    renderer->show_img(xpos, ypos, (int)bluetooth_icon_width, (int)bluetooth_icon_height, white_buf);
    return;
  }

  const uint8_t *icon = connected ? bluetooth_connected_map : bluetooth_disconnected_map;
  renderer->show_img(xpos, ypos, (int)bluetooth_icon_width, (int)bluetooth_icon_height, icon);
}

void draw_status_bar(Renderer *renderer, Battery *battery)
{
  draw_bluetooth_status(renderer, bluetooth_ui_enabled, g_bluetooth_connected != 0);
  if (battery)
  {
    draw_charge_status(renderer, battery);
    draw_battery_level(renderer, battery->get_voltage(), battery->get_percentage());
  }
}

// 系统页统一刷新入口：策略仍由 ui_refresh 决定，调用方只描述刷新意图。
static void request_flush(int what = UI_REFRESH_WHITE_FULL)
{
  /* 锁屏书票/充电/低电/关机这些页面是绕过界面栈直接画帧缓冲的。
   * 浮层（阅读菜单）下面那张画面的缓存里存的是界面栈的内容，不作废的话
   * 唤醒后浮层会把旧画面当底层恢复，锁屏书票就会整块留在正文上。 */
  if (g_ui) g_ui->invalidateLowerCache();
  ui_refresh_flush_direct(renderer, what);
}

static int lock_year = 0;
static int lock_weekday = 0;
static void lock_clock(int *hh, int *mm, int *mon, int *day)
{
  static rt_device_t rtc = RT_NULL;
  static int looked = 0;
  if (!looked) { rtc = rt_device_find("rtc"); looked = 1; }
  time_t ts = 0;
  if (rtc)
  {
    rt_uint32_t raw = 0;
    if (rt_device_control(rtc, RT_DEVICE_CTRL_RTC_GET_TIME, &raw) == RT_EOK) ts = (time_t)raw;
  }
  *hh = -1; *mm = 0; *mon = 0; *day = 0; lock_year = 0; lock_weekday = 0;
  if (ts <= 0) return;
  long local = (long)ts + (long)ui_settings().tz_min * 60;
  long days = local / 86400;
  int sec = (int)(local % 86400);
  *hh = sec / 3600;
  *mm = (sec / 60) % 60;
  long z = days + 719468;
  long era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  *day = (int)(doy - (153 * mp + 2) / 5 + 1);
  *mon = (int)(mp < 10 ? mp + 3 : mp - 9);
  lock_year = (int)(yoe + era * 400 + (mp >= 10 ? 1 : 0));
  lock_weekday = (int)((days + 4) % 7);
}

static void lock_dots(Renderer *r, int x0, int x1, int y)
{
  r->needs_gray(0x88);
  for (int x = x0; x < x1; x += 10) ui_round_fill(r, x, y, 4, 3, 1, 0x88);
}

static int lock_isqrt(int v)
{
  if (v <= 0) return 0;
  int s = (int)sqrtf((float)v);
  while (s * s > v) s--;
  while ((s + 1) * (s + 1) <= v) s++;
  return s;
}

/* 逐行扫描的圆环：只画 r_in 以外、r_out 以内，并裁剪到 [x0,x1)×[y0,y1) */
static void lock_ring_clip(Renderer *r, int cx, int cy, int r_out, int r_in, uint8_t color,
                           int x0, int y0, int x1, int y1)
{
  if (r_in < 0) r_in = 0;
  if (r_in > r_out) r_in = r_out;
  for (int dy = -r_out; dy <= r_out; dy++)
  {
    int y = cy + dy;
    if (y < y0 || y >= y1) continue;
    int ho = lock_isqrt(r_out * r_out - dy * dy);
    int hi = (dy >= -r_in && dy <= r_in) ? lock_isqrt(r_in * r_in - dy * dy) : -1;
    if (hi < 0)
    {
      int a = cx - ho < x0 ? x0 : cx - ho;
      int b = cx + ho >= x1 ? x1 - 1 : cx + ho;
      if (b >= a) r->fill_rect(a, y, b - a + 1, 1, color);
      continue;
    }
    int l0 = cx - ho, l1 = cx - hi - 1;
    if (l1 >= l0)
    {
      int a = l0 < x0 ? x0 : l0;
      int b = l1 >= x1 ? x1 - 1 : l1;
      if (b >= a) r->fill_rect(a, y, b - a + 1, 1, color);
    }
    int r0 = cx + hi + 1, r1 = cx + ho;
    if (r1 >= r0)
    {
      int a = r0 < x0 ? x0 : r0;
      int b = r1 >= x1 ? x1 - 1 : r1;
      if (b >= a) r->fill_rect(a, y, b - a + 1, 1, color);
    }
  }
}

/* 在票面上打一个圆孔：露出与全屏背景无缝衔接的灰底 + 3px 网点 */
static void lock_punch(Renderer *r, int cx, int cy, int rad)
{
  r->fill_circle(cx, cy, rad, 0x77);
  int y_start = cy - rad;
  int yy = ((y_start % 3) + 3) % 3;
  if (yy != 0) yy = 3 - yy;
  yy += y_start;
  for (; yy <= cy + rad; yy += 3)
  {
    int dy = yy - cy;
    int rem = rad * rad - dy * dy;
    if (rem < 0) continue;
    int half = lock_isqrt(rem);
    int xoff = ((yy / 3) & 1) ? 1 : 0;
    int xa = cx - half, xb = cx + half;
    int m = ((xoff - xa) % 3 + 3) % 3;
    for (int xx = xa + m; xx <= xb; xx += 3)
      r->fill_rect(xx, yy, 1, 1, 0);
  }
}

/* 居中文字，放不下时按 UTF-8 截断加省略号 */
static void lock_text_fit_c(Renderer *r, int cx, int y_top, int max_w, const char *s,
                            int px, bool bold, uint8_t color)
{
  if (!s || !s[0]) return;
  if (Kk::text_width(r, s, px, bold) <= max_w)
  {
    Kk::text_c(r, cx, y_top, s, px, bold, color);
    return;
  }
  char buf[160];
  int n = 0, last = 0;
  const int ew = Kk::text_width(r, "…", px, bold);
  buf[0] = 0;
  while (s[n] && n < (int)sizeof(buf) - 5)
  {
    unsigned char c = (unsigned char)s[n];
    int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    if (n + len >= (int)sizeof(buf) - 2) break;
    memcpy(buf + n, s + n, len);
    n += len;
    buf[n] = 0;
    if (Kk::text_width(r, buf, px, bold) + ew > max_w)
    {
      buf[last] = 0;
      break;
    }
    last = n;
  }
  if (last == 0)
  {
    unsigned char c = (unsigned char)s[0];
    int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    int sl = (int)strlen(s);
    if (len > sl) len = sl;
    memcpy(buf, s, len);
    buf[len] = 0;
  }
  strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
  Kk::text_c(r, cx, y_top, buf, px, bold, color);
}

const char *ui_book_excerpt_for(const char *path);   /* 最近阅读页提取的书摘（reader_session.cpp） */

static void draw_lock_ticket(Renderer *renderer, int last, bool has_book, int hh, int mm,
                             int mon, int day)
{
  /* 息屏书票（定稿画稿）：灰色页面上居中一张 440 × 790 的白色长票，
   * 上面是封面、书名、进度和一句书摘；中间两侧各向内凹一个半圆，一条虚线是撕口；下面是时间和日期。 */
  Renderer *r = renderer;
  const int W = Kk::W;
  const uint8_t bg = Kk::pageBg();
  const uint8_t hair = Kk::themeBw() ? Kk::INK : 214;
  r->fill_rect(0, 0, W, Kk::H, bg);

  const int TX = 159, TY = 130, TW = 440, TH = 790;
  const int CX = W / 2;
  const int TEAR = 708;
  Kk::fill(r, TX, TY, TW, TH, 36, Kk::PAPER);
  if (Kk::themeBw()) ui_round_stroke_ring(r, TX, TY, TW, TH, 36, 2, Kk::INK);

  /* 封面 220 × 284：8 像素圆角 + 细黑描边 */
  const int bw = 220, bh = 284, bx = CX - bw / 2, by = 170;
  if (has_book)
  {
    ui_cover_prefetch(last);
    ui_cover_prefetch_lock(last);
    if (!ui_cover_blit_cover_cached(r, last, bx, by, bw, bh))
      ui_cover_draw_generated(r, bx, by, bw, bh, epub_list_state.epub_list[last].title,
                              epub_list_state.epub_list[last].path);
  }
  else
  {
    ui_cover_draw_generated(r, bx, by, bw, bh, "读书", "obook");
  }
  ui_cover_round_corners(r, bx, by, bw, bh, 8, Kk::PAPER);

  const EpubListItem *it = has_book ? &epub_list_state.epub_list[last] : nullptr;
  int permille = 0;
  if (it)
  {
    permille = it->progress_permille > 1000 ? 1000 : (int)it->progress_permille;
    /* 还没有全书进度的旧记录：退回到本章页码比例，至少不是恒定 0。 */
    if (permille == 0 && it->pages_in_current_section)
      permille = (int)it->current_page * 1000 / (int)it->pages_in_current_section;
  }

  /* 书名 52 号（锁屏展示字号，不在 UI 字阶内）、进度 25 号 */
  const char *title = has_book ? epub_list_state.epub_list[last].title : "尚未开始阅读";
  lock_text_fit_c(r, CX, 462, TW - 60, title, 52, true, Kk::INK);
  char pos[48] = "";
  if (it)
  {
    char pct[24];
    book_progress_format(pct, (int)sizeof(pct), permille);
    if (it->total_sections == 1)
      rt_snprintf(pos, sizeof(pos), "全书 · 已读 %s", pct);
    else
      rt_snprintf(pos, sizeof(pos), "第 %d 章 · 已读 %s", it->current_section + 1, pct);
  }
  if (pos[0]) Kk::text_c(r, CX, 534, pos, Kk::T_SECONDARY, false, Kk::INK);
  r->fill_rect(CX - 50, 589, 100, 2, Kk::INK);

  /* 书摘：最多两行，居中 */
  const char *ex = has_book ? ui_book_excerpt_for(epub_list_state.epub_list[last].path) : nullptr;
  if (!ex || !ex[0]) ex = "合上书，也把这一段风景收好。";
  int starts[2], lens[2];
  char line[256];
  const int n = Kk::wrap_lines(r, ex, TW - 80, Kk::T_NOTE, false, starts, 2, lens);
  for (int q = 0; q < n; q++)
  {
    int len = lens[q];
    if (len >= (int)sizeof(line) - 4) len = sizeof(line) - 4;
    memcpy(line, ex + starts[q], len);
    line[len] = 0;
    if (q == n - 1 && starts[q] + lens[q] < (int)strlen(ex)) strcat(line, "…");
    Kk::text_c(r, CX, 608 + q * 36, line, Kk::T_NOTE, false, Kk::INK);
  }

  /* 撕口：两侧各向内凹一个半圆，中间一条虚线 */
  const int nr = 15;
  for (int dy = -nr; dy <= nr; dy++)
  {
    const int half = (int)sqrtf((float)(nr * nr - dy * dy));
    r->fill_rect(TX, TEAR + dy, half + 1, 1, bg);                 /* 左侧的凹口 */
    r->fill_rect(TX + TW - half, TEAR + dy, half + 1, 1, bg);     /* 右侧的凹口 */
    r->fill_rect(TX + half, TEAR + dy, 2, 1, Kk::INK);
    r->fill_rect(TX + TW - half - 2, TEAR + dy, 2, 1, Kk::INK);
  }
  for (int x = TX + 26; x < TX + TW - 26; x += 14) r->fill_rect(x, TEAR - 1, 6, 2, Kk::INK);

  /* 时间与日期 */
  char tb[16];
  if (hh < 0) rt_snprintf(tb, sizeof(tb), "--:--");
  else rt_snprintf(tb, sizeof(tb), "%d:%02d", hh, mm);
  /* 撕口下面只留时间和日期，整体在下半张票里上下居中 */
  Kk::text_c(r, CX, 756, tb, 64, true, Kk::INK);
  static const char *kWd[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
  char db[48];
  if (mon > 0) rt_snprintf(db, sizeof(db), "%d月%d日 %s", mon, day, kWd[lock_weekday]);
  else rt_snprintf(db, sizeof(db), "时间未校准");
  Kk::text_c(r, CX, 846, db, Kk::T_SECONDARY, false, Kk::INK);
}

static int s_lock_cover_drawn_index = -1;

static void draw_lock_cover(Renderer *renderer, int last, bool has_book, int hh, int mm)
{
  const int W = Kk::W;
  const int H = Kk::H;
  renderer->fill_rect(0, 0, W, H, Kk::PAPER);
  bool drawn = false;
  if (has_book)
  {
    ui_cover_prefetch(last);
    ui_cover_prefetch_lock(last);
    drawn = ui_cover_blit_lock_cached(renderer, last, 0, 0, W, H);
    if (drawn && ui_cover_lock_ready(last)) s_lock_cover_drawn_index = last;
  }
  if (!drawn)
  {
    ui_cover_draw_generated(renderer, 0, 0, W, H,
                            has_book ? epub_list_state.epub_list[last].title : "读书",
                            has_book ? epub_list_state.epub_list[last].path : "obook");
  }
  char tb[8];
  if (hh < 0) rt_snprintf(tb, sizeof(tb), "--:--");
  else rt_snprintf(tb, sizeof(tb), "%02d:%02d", hh, mm);
  /* Small opaque labels remain readable over both light and dark cover artwork. */
  Kk::fill(renderer, 24, 24, 184, 68, 18, Kk::PAPER);
  Kk::text(renderer, 42, 34, tb, 42, true, Kk::INK);
  Kk::fill(renderer, W / 2 - 142, H - 68, 284, 48, 22, Kk::PAPER);
  Kk::text_c(renderer, W / 2, H - 58, "按电源键唤醒", Kk::PX_SMALL, true, Kk::INK);
}

static void draw_lock_plain(Renderer *renderer, int last, bool has_book, int hh, int mm,
                            int mon, int day)
{
  const int W = Kk::W;
  renderer->fill_rect(0, 0, W, Kk::H, Kk::PAPER);
  char tb[8];
  if (hh < 0) rt_snprintf(tb, sizeof(tb), "--:--");
  else rt_snprintf(tb, sizeof(tb), "%02d:%02d", hh, mm);
  Kk::text_c(renderer, W / 2, 260, tb, 120, true, Kk::INK);
  char db[32];
  if (mon > 0) rt_snprintf(db, sizeof(db), "%d 月 %d 日", mon, day);
  else rt_snprintf(db, sizeof(db), "时间未校准");
  Kk::text_c(renderer, W / 2, 410, db, Kk::T_ROW_DENSE, false, Kk::SUBTLE);
  if (has_book)
    Kk::text_c(renderer, W / 2, 480, epub_list_state.epub_list[last].title, Kk::T_ROW, false,
               Kk::INK);
  Kk::text_c(renderer, W / 2, 760, "按电源键唤醒", Kk::PX_SMALL, false, Kk::SUBTLE);
}

static void draw_lock_collage(Renderer *renderer, int hh, int mm)
{
  const int W = Kk::W;
  renderer->fill_rect(0, 0, W, Kk::H, Kk::PAPER);
  const int cols = 3, gap = 8;
  const int cw = (W - gap * (cols + 1)) / cols;   /* ~245 */
  const int ch = 300;
  int n = epub_list_state.num_epubs;
  if (n > 9) n = 9;
  for (int i = 0; i < 9; i++)
  {
    int cx = gap + (i % cols) * (cw + gap);
    int cy = 84 + (i / cols) * (ch + gap);
    if (i < n)
    {
      int ox, oy, ow, oh;
      ui_cover_prefetch(i);
      if (!ui_cover_blit_fit_cached(renderer, i, cx, cy, cw, ch, &ox, &oy, &ow, &oh))
      {
        ui_cover_draw_generated(renderer, cx, cy, cw, ch,
                                epub_list_state.epub_list[i].title,
                                epub_list_state.epub_list[i].path);
      }
    }
  }
  /* 顶部书名带 */
  renderer->fill_rect(0, 0, W, 76, Kk::PAPER);
  Kk::text(renderer, 40, 22, "我的书架", 48, true, Kk::INK);
  char tb[8];
  if (hh < 0) rt_snprintf(tb, sizeof(tb), "--:--");
  else rt_snprintf(tb, sizeof(tb), "%02d:%02d", hh, mm);
  Kk::text_r(renderer, W - 40, 24, tb, Kk::T_SHEET_TITLE, false, Kk::INK);
  /* 底部数量 */
  char nb[24];
  rt_snprintf(nb, sizeof(nb), "%d 本", epub_list_state.num_epubs);
  renderer->needs_gray(Kk::INK);
  ui_round_fill(renderer, W - 240, Kk::H - 120, 200, 84, 16, Kk::INK);
  Kk::text_c(renderer, W - 140, Kk::H - 108, nb, 44, true, Kk::PAPER);
}

void draw_welcome_page(Battery *battery, bool redraw = false)
{
  if (ui_state == WELCOME_PAGE && !redraw) return;
  if (!redraw) s_lock_cover_drawn_index = -1;
  ui_state = WELCOME_PAGE;
  /* 息屏页必须画得出来：诊断图留下的界面冻结在这里解除，否则屏幕会停在旧画面。 */
  ui_freeze_release();
  /* 睡眠态只认电源键：关闭触摸（省电、防误触），丢弃睡眠前残留的触摸事件。 */
  ui_touch_sleeping = 1;
  ui_drain_touch_queue(false);
  if (::touch_controls) ::touch_controls->powerOffTouch();
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);

  ui_gray_begin();
  int hh = -1, mm = 0, mon = 0, day = 0;
  lock_clock(&hh, &mm, &mon, &day);
  int last = g_last_read_index;
  bool has_book = (last >= 0 && last < epub_list_state.num_epubs);
  (void)battery;

  int style = ui_settings().lock_style;
  if (style < 0 || style > 3) style = 0;
  if (style == 1) draw_lock_cover(renderer, last, has_book, hh, mm);
  else if (style == 2) draw_lock_collage(renderer, hh, mm);
  else if (style == 3) draw_lock_plain(renderer, last, has_book, hh, mm, mon, day);
  else draw_lock_ticket(renderer, last, has_book, hh, mm, mon, day);

  ui_gray_end();
  /* System pages land from a white field. A deliberate late redraw only updates artwork. */
  request_flush(redraw ? UI_REFRESH_GRAY_ONCE : UI_REFRESH_WHITE_FULL);
}

void draw_low_power_page(Battery *battery)
{
  if (ui_state == LOW_POWER_PAGE) return;
  ui_state = LOW_POWER_PAGE;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->fill_rect(0, 0, UiTheme::SCREEN_W, UiTheme::SCREEN_H, 0);
  renderer->set_margin_top(35);
  draw_status_bar(renderer, battery);
  const int img_width = 200, img_height = 200;
  int center_x = renderer->get_page_width() / 2;
  int center_y = 35 + (renderer->get_page_height() - 35) / 2;
  EpdiyFrameBufferRenderer* fb_renderer = static_cast<EpdiyFrameBufferRenderer*>(renderer);
  fb_renderer->show_img(center_x - img_width / 2, center_y - img_height / 2, img_width, img_height, low_power_map);
  request_flush();
}

void draw_charge_page(Battery *battery)
{
  if (ui_state == CHARGING_PAGE) return;
  ui_state = CHARGING_PAGE;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->fill_rect(0, 0, UiTheme::SCREEN_W, UiTheme::SCREEN_H, 0);
  renderer->set_margin_top(35);
  draw_status_bar(renderer, battery);
  const int img_width = 200, img_height = 200;
  int center_x = renderer->get_page_width() / 2;
  int center_y = 35 + (renderer->get_page_height() - 35) / 2;
  EpdiyFrameBufferRenderer* fb_renderer = static_cast<EpdiyFrameBufferRenderer*>(renderer);
  fb_renderer->show_img(center_x - img_width / 2, center_y - img_height / 2, img_width, img_height, chargeing_map);
  request_flush();
}

void draw_shutdown_page()
{
    renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->fill_rect(0, 0, UiTheme::SCREEN_W, UiTheme::SCREEN_H, 255);
    renderer->set_margin_top(35);
    draw_status_bar(renderer, battery);
    const int img_width = 200, img_height = 200;
    int center_x = renderer->get_page_width() / 2;
    int center_y = 35 + (renderer->get_page_height() - 35) / 2;
    int x_pos = center_x - img_width / 2;
    int y_pos = center_y - img_height / 2;
    EpdiyFrameBufferRenderer* fb_renderer = static_cast<EpdiyFrameBufferRenderer*>(renderer);
    fb_renderer->show_img(x_pos, y_pos, img_width, img_height, shutdown_map);
    const char *shutdown_text = "请长按 Key1 开机";
    int text_width = renderer->get_text_width(shutdown_text);
    int text_x = center_x - text_width / 2;
    int text_y = y_pos + img_height + 10;
    renderer->draw_text(text_x, text_y, shutdown_text, false, true);
    ui_refresh_flush_direct(renderer, UI_REFRESH_WHITE_FULL);
}

/* USB 状态诊断 */
static int usbstat(int argc, char **argv)
{
  (void)argc; (void)argv;
  rt_device_t d = rt_device_find("usbd");
  udevice_t ud = d ? rt_usbd_find_device((udcd_t)d) : RT_NULL;
  uint32_t power = 0, usbcfg = 0, faddr = 0;
  usbd_regs_read(&power, &usbcfg, &faddr);
  rt_kprintf("usb: udc=%p state=%d backend=%s vbus=%d devctl=0x%02x power=0x%02x cfg=0x%02x faddr=%u\n",
             (void *)d, ud ? (int)ud->state : -1,
             rt_device_find("sd0") ? "sd0" : "elmblk0",
             usbd_vbus_present(), (unsigned)usbd_devctl_read(),
             (unsigned)power, (unsigned)usbcfg, (unsigned)faddr);
  return 0;
}
MSH_CMD_EXPORT(usbstat, usb device state);

/* SD 卡裸读/挂载诊断：不依赖 USB，直接验证 spi_msd 读路径 */
static int sdtest(int argc, char **argv){
  (void)argc; (void)argv;
  rt_device_t d = rt_device_find("sd0");
  if (!d) { rt_kprintf("sdtest: no sd0\n"); return 0; }
  /* 不 open：sd0 是 STANDALONE，open 后不关闭会让后面的 dfs_mount 永远 EBUSY。
   * 裸读直接走驱动 read，不依赖 ref_count。 */
  /* 先卸载 /sdcard：如果文件系统还挂着，书架扫描/封面线程会在同一总线并发读，
   * 裸读结果会与 FatFs 的读交错，看起来像“扇区内容随机”。 */
  dfs_unmount("/sdcard");
  rt_kprintf("sdtest: ref=%d flag=%d\n", (int)d->ref_count, (int)d->open_flag);
  /* 运行期读失败疑似卡/SPI 进入休眠：先复用回 SPI1，再重新初始化 */
  SD_card_power_on();
  bc601_tf_power_cycle();
  rt_kprintf("sdtest: msd_reinit=%d\n", (int)msd_reinit());
  void *buf = rt_malloc_align(512, 32);
  if (!buf) { rt_kprintf("sdtest: no mem\n"); return 0; }
  rt_thread_mdelay(300);
  rt_kprintf("sdtest: dev name=%s read=%p write=%p\n", d->parent.name,
             (void *)d->read, (void *)d->write);
  rt_tick_t t0 = rt_tick_get_millisecond();
  rt_size_t n = 0;
  for (int i = 0; i < 3 && n == 0; i++)
  {
    /* 绕过 rt_device_read 的 ref_count 门控（sd0 是 STANDALONE，可能已 open_flag 但 ref=0，
     * 那样 rt_device_read 会静默返回 0 而根本不进驱动）。直接调驱动 read 验证真实卡状态。 */
    n = d->read ? d->read(d, 0, buf, 1) : 0;
    rt_kprintf("sdtest: try%d n=%d (direct) ref=%d flag=%d\n", i, (int)n,
               (int)d->ref_count, (int)(d->open_flag & RT_DEVICE_OFLAG_OPEN));
    if (n == 0) rt_thread_mdelay(300);
  }
  rt_uint32_t dt = rt_tick_get_millisecond() - t0;
  rt_kprintf("sdtest: read n=%d dt=%ums\n", (int)n, (unsigned)dt);
  /* 命令/块号对照：多块(CMD18) 与 不同块号(CMD17)，均直调驱动（不依赖 ref_count） */
  {
    void *b2 = rt_malloc_align(1024, 32);
    if (b2)
    {
      rt_tick_t t1 = rt_tick_get_millisecond();
      rt_size_t n2 = d->read ? d->read(d, 0, b2, 2) : 0;
      rt_kprintf("sdtest: read2(cmd18) n=%d dt=%ums\n", (int)n2,
                 (unsigned)(rt_tick_get_millisecond() - t1));
      rt_free_align(b2);
    }
    rt_tick_t t3 = rt_tick_get_millisecond();
    rt_size_t n3 = d->read ? d->read(d, 100, buf, 1) : 0;
    rt_kprintf("sdtest: read@100 n=%d dt=%ums\n", (int)n3,
               (unsigned)(rt_tick_get_millisecond() - t3));
    /* 同一块两次读到不同缓冲，若内容不一致说明是 DMA/cache 问题而非卡内容 */
    unsigned char *q = (unsigned char *)rt_malloc_align(512, 32);
    if (q)
    {
      rt_memset(q, 0xA5, 512);
      if (n3) d->read(d, 0, q, 1);
      rt_kprintf("sdtest: sec0 again %02x%02x %s\n", q[0], q[1],
                 (q[0] == ((unsigned char *)buf)[0]) ? "same-first-byte" : "DIFF");
      rt_free_align(q);
    }
  }
  if (n)
  {
    unsigned char *p = (unsigned char *)buf;
    rt_kprintf("sdtest: sig=%02x%02x bps=%u spc=%u\n", p[510], p[511],
               (unsigned)(p[11] | (p[12] << 8)), (unsigned)p[13]);
    for (int i = 0; i < 16; i++) rt_kprintf("%02x ", p[i]);
    rt_kprintf("\n");
  }
  rt_free_align(buf);
  mkdir("/sdcard", 0777);
  int r = dfs_mount("sd0", "/sdcard", "elm", 0, 0);
  rt_kprintf("sdtest: mount r=%d\n", r);
  return 0;
}
MSH_CMD_EXPORT(sdtest, test sd0 raw read and mount);

/* msh: tfmount — 卡在但 /sdcard 没挂上（复位后偶发）时手动重挂，不需要重刷固件。 */
static int tfmount_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  rt_kprintf("tfmount: sd0=%s\n", rt_device_find("sd0") ? "yes" : "no");
  int r = tf_remount();
  rt_kprintf("tfmount: r=%d\n", r);
  return 0;
}
MSH_CMD_EXPORT(tfmount_cmd, tfmount - power-cycle TF card and remount /sdcard);


/* 逐本/指定打开 EPUB：定位书架里打不开的书（zip 中央目录坏 / 解压失败）。
 * 注意：miniz/tinyxml2 的解包链需要 >8KB 栈，不能直接在 4KB 的 tshell 线程里跑。 */
static volatile int s_et_mode = 0;   /* 0 空闲 1 all 2 single */
static volatile int s_et_idx = -1;

static void epub_test_one(int idx, const char *path)
{
  /* 先自检文件尾部：EOCD（PK\x05\x06）是否存在、字段是否合理，
   * 用来区分“文件真坏”与“文件系统/读取路径出错”。 */
  {
    FILE *f = fopen(path, "rb");
    if (!f)
    {
      rt_kprintf("[epubtest] #%d fopen FAIL: %s\n", idx, path);
      return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    long off = sz > 4096 ? sz - 4096 : 0;
    fseek(f, off, SEEK_SET);
    uint8_t *buf = (uint8_t *)rt_malloc(4096);
    int n = 0, eocd = -1;
    unsigned entries = 0, cdsz = 0, cdoff = 0;
    if (buf)
    {
      n = (int)fread(buf, 1, (size_t)(sz - off), f);
      for (int i = n - 4; i >= 0; i--)
      {
        if (buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 0x05 && buf[i + 3] == 0x06)
        {
          eocd = (int)(off + i);
          if (i + 20 <= n)
          {
            entries = (unsigned)(buf[i + 10] | (buf[i + 11] << 8));
            cdsz = (unsigned)(buf[i + 12] | (buf[i + 13] << 8) |
                              (buf[i + 14] << 16) | ((unsigned)buf[i + 15] << 24));
            cdoff = (unsigned)(buf[i + 16] | (buf[i + 17] << 8) |
                               (buf[i + 18] << 16) | ((unsigned)buf[i + 19] << 24));
          }
          break;
        }
      }
      rt_free(buf);
    }
    rt_kprintf("[epubtest] #%d size=%ld tail=%d eocd=%d entries=%u cd=%u@%u path=%s\n",
               idx, sz, n, eocd, entries, cdsz, cdoff, path);
    fclose(f);
    if (eocd < 0) return;   /* 文件确实没有 ZIP 尾：截断/损坏，跳过解析 */
  }
  Epub epub(path);
  bool ok = epub.load();
  rt_kprintf("[epubtest] #%d load=%d path=%s\n", idx, ok ? 1 : 0, path);
  if (!ok) return;
  int spine = epub.get_spine_items_count();
  rt_kprintf("[epubtest]   title=%s spine=%d toc=%d\n",
             epub.get_title().c_str(), spine, epub.get_toc_items_count());
  if (spine > 0)
  {
    std::string &href = epub.get_spine_item(0);
    size_t sz = 0;
    uint8_t *d = epub.get_item_contents(href, &sz);
    rt_kprintf("[epubtest]   item0=%s size=%d %s\n", href.c_str(), (int)sz,
               d ? "OK" : "READ_FAIL");
    if (d) epub_mem_free(d);
  }
}

static void epub_test_worker(void *param)
{
  (void)param;
  if (s_et_mode == 1)
  {
    for (int i = 0; i < epub_list_state.num_epubs; i++)
      epub_test_one(i, epub_list_state.epub_list[i].path);
  }
  else if (s_et_mode == 2 && s_et_idx >= 0 && s_et_idx < epub_list_state.num_epubs)
  {
    epub_test_one(s_et_idx, epub_list_state.epub_list[s_et_idx].path);
  }
  rt_kprintf("[epubtest] done n=%d\n", epub_list_state.num_epubs);
  s_et_mode = 0;
}

static int epubtest(int argc, char **argv)
{
  if (s_et_mode != 0)
  {
    rt_kprintf("epubtest: busy\n");
    return 0;
  }
  if (argc >= 2 && !strcmp(argv[1], "all"))
  {
    s_et_mode = 1;
  }
  else
  {
    int idx = (argc >= 2) ? atoi(argv[1]) : -1;
    if (idx < 0 || idx >= epub_list_state.num_epubs)
    {
      rt_kprintf("usage: epubtest <index|all> (n=%d)\n", epub_list_state.num_epubs);
      return 0;
    }
    s_et_idx = idx;
    s_et_mode = 2;
  }
  rt_thread_t t = rt_thread_create("etest", epub_test_worker, RT_NULL, 32768, 25, 10);
  if (!t)
  {
    s_et_mode = 0;
    rt_kprintf("epubtest: no mem\n");
    return 0;
  }
  rt_thread_startup(t);
  return 0;
}
MSH_CMD_EXPORT(epubtest, test epub open (index|all));

/* 引脚复用现场诊断：打印 SPI1 相关 pad 当前功能 */
static int pindump(int argc, char **argv)
{
  (void)argc; (void)argv;
  const int pads[8] = {PAD_PA24, PAD_PA25, PAD_PA28, PAD_PA29,
                       PAD_PA38, PAD_PA39, PAD_PA42, PAD_PA43};
  for (int i = 0; i < 8; i++)
  {
    pin_function f = (pin_function)0;
    PIN_ModeTypeDef md = (PIN_ModeTypeDef)0;
    int r = HAL_PIN_Get(pads[i], &f, &md, 1);
    rt_kprintf("pindump %d: r=%d func=%d mode=%d\n", pads[i], r, (int)f, (int)md);
  }
  return 0;
}
MSH_CMD_EXPORT(pindump, dump pin mux of spi1 candidate pads);

/* USB MSC 读路径事后诊断：USB 模式下周期性快照到 RAM，换回串口后用 usbdiag 读 */
extern "C" {
extern volatile unsigned int g_msc_seq, g_msc_done, g_msc_stage, g_msc_pos, g_msc_cnt;
extern rt_err_t msd_reinit(void);
extern void page_album_photo_cal_enable(int on);
}
struct UsbDiagSnap
{
  rt_uint32_t tick, seq, done, stage, pos, cnt;
  rt_uint16_t sd0_ref;
  rt_uint8_t usbd_stat;
  rt_uint8_t pad;
};
static UsbDiagSnap s_diag[64];
static int s_diag_n;

static void usbdiag_sample(void)
{
  UsbDiagSnap *s = &s_diag[s_diag_n % 64];
  s_diag_n++;
  rt_device_t sd = rt_device_find("sd0");
  rt_thread_t t = rt_thread_find("usbd");
  s->tick = rt_tick_get_millisecond();
  s->seq = g_msc_seq; s->done = g_msc_done; s->stage = g_msc_stage;
  s->pos = g_msc_pos; s->cnt = g_msc_cnt;
  s->sd0_ref = sd ? sd->ref_count : 0;
  s->usbd_stat = t ? (rt_uint8_t)t->stat : 0xFF;
}

static int usbdiag(int argc, char **argv)
{
  (void)argc; (void)argv;
  rt_kprintf("usbdiag n=%d seq=%u done=%u stage=%u pos=%u cnt=%u\n",
             s_diag_n, g_msc_seq, g_msc_done, g_msc_stage, g_msc_pos, g_msc_cnt);
  int start = s_diag_n > 64 ? s_diag_n - 64 : 0;
  for (int i = start; i < s_diag_n; i++)
  {
    UsbDiagSnap *s = &s_diag[i % 64];
    rt_kprintf("t=%u seq=%u done=%u st=%u pos=%u cnt=%u sd0ref=%u usbd=%u\n",
               s->tick, s->seq, s->done, s->stage, s->pos, s->cnt,
               (unsigned)s->sd0_ref, (unsigned)s->usbd_stat);
  }
  return 0;
}
MSH_CMD_EXPORT(usbdiag, dump usb msc diag ring);

/* 新 UI：页面栈诊断 */
static int uistate(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  if (!g_ui)
  {
    rt_kprintf("ui: not created\n");
    return 0;
  }
  UiPage *top = g_ui->top();
  rt_kprintf("ui: depth=%d top=%s dirty=%d touchq=%d bton=%d\n",
             g_ui->depth(), top ? top->name() : "null",
             g_ui->isDirty() ? 1 : 0,
             ui_touch_queue ? 1 : 0,
             bluetooth_ui_enabled ? 1 : 0);
  return 0;
}
MSH_CMD_EXPORT(uistate, print UI page stack);

/* EPD 刷新会经 AW9523B/FP9931 电源时序把 LM3630A 复位回默认亮度，
 * 每次新 UI 刷屏完成后重申一次用户设置。休眠页除外。 */
extern "C" void ui_backlight_reassert(void)
{
  if (ui_state == WELCOME_PAGE)
  {
    return;
  }
  ui_board_frontlight_apply(ui_settings().light_on ? ui_settings().cold : 0, ui_settings().light_on ? ui_settings().warm : 0);
}

/* USB MSC 是否已被 PC 配置（枚举完成） */
static bool usb_msc_configured(void)
{
  rt_device_t d = rt_device_find("usbd");
  if (!d) return false;
  udevice_t ud = rt_usbd_find_device((udcd_t)d);
  return ud != RT_NULL && ud->state == USB_STATE_CONFIGURED;
}

static void draw_usb_storage_page(void)
{
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->clear_screen();
  const int W = Kk::W;
  const int M = Kk::MARGIN;
  const int CW = W - M * 2;
  ui_gray_begin();

  Kk::large_title(renderer, "USB 读卡");

  /* 连接状态：行高 80、左缘 40 / 右值右缘 718、区块顶 4px 主分隔 */
  Kk::group_header(renderer, 128, "连接状态");
  Kk::rule_main(renderer, M, 162, CW);
  Kk::text(renderer, M, 176, "电脑已连接", Kk::T_ROW, true, Kk::INK);
  Kk::text(renderer, M, 214, "正在从电脑访问存储卡", Kk::T_NOTE, false, Kk::INK);
  Kk::rule_row(renderer, M, 242, CW);
  Kk::text_mid(renderer, M, 282, "磁盘名称", Kk::T_ROW, false, Kk::INK);
  Kk::text_mid_r(renderer, M + CW, 282, "SD_CARD", Kk::T_VALUE, true, Kk::INK);
  Kk::rule_row(renderer, M, 322, CW);
  Kk::text_mid(renderer, M, 362, "TF 卡容量", Kk::T_ROW, false, Kk::INK);
  Kk::text_mid_r(renderer, M + CW, 362, "已挂载", Kk::T_VALUE, true, Kk::INK);

  /* 文件存放位置 */
  Kk::group_header(renderer, 426, "文件存放位置");
  Kk::rule_main(renderer, M, 460, CW);
  Kk::text(renderer, M, 474, "books", Kk::T_ROW, true, Kk::INK);
  Kk::text(renderer, M, 512, "EPUB、TXT 书籍", Kk::T_NOTE, false, Kk::INK);
  Kk::rule_row(renderer, M, 540, CW);
  Kk::text(renderer, M, 554, "fonts", Kk::T_ROW, true, Kk::INK);
  Kk::text(renderer, M, 592, "TTF、OTF 字体", Kk::T_NOTE, false, Kk::INK);

  /* 完成传输提示 */
  Kk::group_header(renderer, 644, "完成传输");
  Kk::rule_main(renderer, M, 678, CW);
  Kk::text_mid(renderer, M, 718, "1  在电脑上等待复制完成", Kk::T_ROW_DENSE, false, Kk::INK);
  Kk::rule_row(renderer, M, 758, CW);
  Kk::text_mid(renderer, M, 798, "2  安全弹出 SD_CARD 后再拔线", Kk::T_ROW_DENSE, false, Kk::INK);

  renderer->needs_gray(Kk::INK);
  Kk::fill(renderer, M, 852, CW, 80, 0, Kk::INK);
  Kk::text_mid_crisp_c(renderer, W / 2, 892, "点此退出 U 盘模式", Kk::T_ROW, true, Kk::PAPER);
  Kk::text_c(renderer, W / 2, 956, "拔线也会自动恢复阅读", Kk::T_NOTE, false, Kk::G_SUB);

  ui_gray_end();
  if (g_ui) g_ui->invalidateLowerCache();   /* 同 request_flush：直接画帧缓冲，浮层缓存要作废 */
  ui_refresh_flush_direct(renderer, UI_REFRESH_WHITE_FULL);
}

/* U 盘模式的强制退出标志：msh usbexit 或页面上的「退出 U 盘模式」按钮置位。 */
volatile int s_usb_force_exit = 0;
/* 当前是否处在 U 盘模式（触摸分发用：这一页不是 UiPage，触摸要自己吃掉）。 */
static volatile int g_in_usb_mode = 0;

/* USB 页不是 UiPage，触摸事件不经过界面栈：进 U 盘模式后自己吃掉队列，
 * 只有落在底部按钮区域的一次抬手才触发退出，其余触摸一律丢弃。 */
static void usb_page_handle_touch(void)
{
  UiTouchEvent evt;
  while (rt_mq_recv(ui_touch_queue, &evt, sizeof(evt), 0) == RT_EOK)
  {
    if (evt.evt == UI_TP_UP && evt.x >= 40 && evt.x <= 718 && evt.y >= 852 && evt.y <= 932)
    {
      rt_kprintf("[usbmode] exit requested by touch\n");
      s_usb_force_exit = 1;
    }
  }
}

static int usbexit_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  s_usb_force_exit = 1;
  rt_kprintf("[usbmode] exit requested by shell\n");
  return 0;
}
MSH_CMD_EXPORT(usbexit_cmd, force exit USB storage mode);

/* msh: putfile <path> <size> — 从串口控制台接收原始字节写入文件（调试传图用）。
 * 发出 PUTREADY 后开始按 size 接收，收满后回 PUTOK。 */
static int putfile_cmd(int argc, char **argv)
{
  if (argc < 3)
  {
    rt_kprintf("usage: putfile <path> <size>\n");
    return 0;
  }
  const char *path = argv[1];
  int size = atoi(argv[2]);
  if (size <= 0)
  {
    rt_kprintf("putfile: bad size\n");
    return 0;
  }
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0)
  {
    rt_kprintf("putfile: open %s failed\n", path);
    return 0;
  }
  rt_device_t dev = rt_console_get_device();
  if (!dev)
  {
    close(fd);
    rt_kprintf("putfile: no console\n");
    return 0;
  }
  rt_kprintf("PUTREADY %d\n", size);
  uint8_t buf[1024];
  int total = 0;
  while (total < size)
  {
    int want = size - total;
    if (want > 512) want = 512;
    int got = 0;
    while (got < want)
    {
      int n = rt_device_read(dev, -1, buf + got, want - got);
      if (n > 0) got += n;
      else rt_thread_yield();   /* 不能 sleep：1ms 内可到 125 字节，小接收环会溢出丢字节 */
    }
    write(fd, buf, want);
    total += want;
    rt_kprintf("PUTACK %d\n", total);
  }
  close(fd);
  rt_kprintf("PUTOK %d\n", total);
  return 0;
}
MSH_CMD_EXPORT(putfile_cmd, putfile <path> <size>: receive raw bytes from serial);

/* ---- 翻页预排队（J②） ----
 * 刷新/扫描忙时收到的阅读页翻页触摸先记方向，刷新一结束立即执行一页。
 * 分类校验比正常手势更严，挡扫描噪声：必须是忙时完整发生的 DOWN→UP
 * （触发当前刷新的那一下 DOWN 在忙之前，不会被误记成预排页）、时长
 * 40~800ms、位移符合点按/横滑；菜单区与非阅读页一律不入队。 */
static TurnQueue g_turn_queue;
static bool g_turn_press_active = false;
static int g_turn_press_x = 0, g_turn_press_y = 0;
static uint32_t g_turn_press_ms = 0;

static bool ui_top_is_reader()
{
  return g_ui && g_ui->top() && !strcmp(g_ui->top()->name(), "reader");
}

static void ui_turn_queue_feed(const UiTouchEvent &evt)
{
  const int kind = evt.evt & ~UI_TP_SCAN_BUSY;
  if (kind == UI_TP_DOWN)
  {
    g_turn_press_active = true;
    g_turn_press_x = evt.x;
    g_turn_press_y = evt.y;
    g_turn_press_ms = evt.ms;
    return;
  }
  if (kind != UI_TP_UP || !g_turn_press_active) return;
  g_turn_press_active = false;
  const uint32_t held = evt.ms - g_turn_press_ms;
  if (held < 40 || held > 800) return;   /* 噪声尖峰 / 长按菜单都不预排 */
  const int dx = (int)evt.x - g_turn_press_x;
  const int dy = (int)evt.y - g_turn_press_y;
  const int adx = dx < 0 ? -dx : dx;
  const int ady = dy < 0 ? -dy : dy;
  int direction = 0;
  if (adx > 72 && adx > ady)
  {
    direction = dx < 0 ? 1 : -1;   /* 左滑下一页 / 右滑上一页，与 onInput 一致 */
  }
  else if (adx <= 72 && ady <= 72)
  {
    const int id = g_ui_controls.hit(g_turn_press_x, g_turn_press_y, UI_CTL_TAP);
    if (id == UI_READER_ID_NEXT) direction = 1;
    else if (id == UI_READER_ID_PREV) direction = -1;
    /* 菜单区（UI_READER_ID_MENU）与其它控件不预排，忙时照常丢弃 */
  }
  if (direction != 0)
  {
    const int pending = g_turn_queue.push(direction, evt.ms);
    rt_kprintf("[turnq] queue dir=%d pending=%d\n", direction, pending);
  }
}

/* 电量变化重绘：状态栏电量在右上角（x≈623..718，含蓝牙图标），
 * root/quick 页只局部刷新该条带，不再整页重画驱动；时钟过期
 * （分钟已变）或已有整页脏标记时退回整页，避免时钟变化被条带漏掉。
 * 阅读页不显示电量，直接跳过（以前每次电量变化都整页重刷正文）。
 * 其余页面（设置子页电池行、电池页曲线等）维持整页。 */
static void ui_battery_redraw()
{
  if (!g_ui || ui_state != MAIN_PAGE || !g_ui->top()) return;
  const char *name = g_ui->top()->name();
  if (!strcmp(name, "reader")) return;
  if ((!strcmp(name, "root") || !strcmp(name, "quick")) &&
      !g_ui->isDirty() && !g_ui->statusClockStale())
  {
    g_ui->markDirtyRegion(600, 0, 118, 64);
  }
  else
  {
    g_ui->markDirty();
  }
  g_ui->tick();
}

static void ui_drain_touch_queue(bool dispatch)
{
  if (!g_ui)
  {
    return;
  }
  UiTouchEvent evt;
  UiInput input;
  bool dragging = false;
  const bool allow = dispatch &&
                     !(battery && battery->get_low_power_state() == 1) &&
                     ui_state != LOW_POWER_PAGE && ui_state != CHARGING_PAGE;
  while (rt_mq_recv(ui_touch_queue, &evt, sizeof(evt), 0) == RT_EOK)
  {
    /* 刷新/扫描忙 + 阅读页：只做翻页预排队分类，不分发给页面。
     * 扫描忙标记的事件即使排空时扫描已结束也走分类（它发生时是忙的，
     * 可能是噪声）；无标记但当前有推迟帧未提交的同样预排，避免连点
     * 每次都整页重绘。非阅读页忙时触摸维持旧行为（丢弃）。 */
    const bool busy = ui_board_epd_scan_busy() ||
                      (renderer && renderer->flush_pending());
    if (allow && ui_top_is_reader() &&
        (busy || (evt.evt & UI_TP_SCAN_BUSY) || g_turn_press_active))
    {
      g_ui_gesture.reset();
      ui_turn_queue_feed(evt);
      continue;
    }
    if (evt.evt & UI_TP_SCAN_BUSY) continue;   /* 非阅读页的扫描期采样：丢弃 */
    if (evt.evt == UI_TP_DOWN)
    {
      if (allow && g_ui->beginDrag(evt.x, evt.y))
      {
        dragging = true;
      }
      g_ui_gesture.feed(evt, input);   // 记录手势起点
      continue;
    }
    if (evt.evt == UI_TP_MOVE)
    {
      if (dragging)
      {
        g_ui->dragMove(evt.x, evt.y);
      }
      else
      {
        g_ui_gesture.feed(evt, input);
      }
      continue;
    }
    // UP
    bool produced = g_ui_gesture.feed(evt, input);
    if (dragging)
    {
      g_ui->endDrag(evt.x, evt.y);
      dragging = false;
      continue;   // 拖拽结束不再触发点击/滑动
    }
    if (produced && allow)
    {
      rt_kprintf("[input] up->dispatch %u ms\n",
                 (unsigned)(rt_tick_get_millisecond() - evt.ms));
      g_ui->handleInput(input);
    }
  }
}

/* ------------------------------------------------------------------
 * 防死机：主循环心跳 + 高优先级监控线程。
 * TF 读卡/排版线程若把系统拖死，20 秒无心跳自动硬复位。
 * ------------------------------------------------------------------ */
static volatile rt_tick_t g_ui_heartbeat = 0;
static volatile int g_monitor_stop = 0;

/* 供长任务（TXT 建索引、照片解码）在 UI 线程内周期性喂心跳。 */
extern "C" void ui_heartbeat_feed(void)
{
  g_ui_heartbeat = rt_tick_get_millisecond();
}

/* 残影压力测试：高对比棋盘 → 纯白 → 纯黑，循环若干次。
 * 残影会在纯白/纯黑页上暴露成 faint 残像，供真机拍照分级，对照 fastpulse 设置。
 * 全程走当前快翻波形（fast_bw），并在每步喂心跳避免看门狗复位。 */
static void ghost_wait_scan(void)
{
  for (int i = 0; i < 400; i++)
  {
    if (renderer) renderer->poll_rescan();
    if (!ui_board_epd_scan_busy() && !(renderer && renderer->flush_pending())) break;
    ui_heartbeat_feed();
    rt_thread_mdelay(20);
  }
}

static void run_ghost_test(int cycles)
{
  if (!renderer) return;
  const int W = renderer->get_page_width();
  const int H = renderer->get_page_height();
  rt_kprintf("[ghosttest] start cycles=%d W=%d H=%d\n", cycles, W, H);
  for (int c = 0; c < cycles; c++)
  {
    ui_heartbeat_feed();
    /* 1) 棋盘应力页：大量黑白边缘，残影源 */
    renderer->clear_screen();
    const int bs = 64;
    for (int y = 0; y < H; y += bs)
      for (int x = 0; x < W; x += bs)
        if (((x / bs) + (y / bs)) & 1) renderer->fill_rect(x, y, bs, bs, 0);
    ui_board_epd_request_fast_bw();
    renderer->flush_display();
    ghost_wait_scan();
    rt_thread_mdelay(800);

    /* 2) 纯白：棋盘残影在此显形 */
    ui_heartbeat_feed();
    renderer->clear_screen();
    ui_board_epd_request_fast_bw();
    renderer->flush_display();
    ghost_wait_scan();
    rt_kprintf("[ghosttest] cycle %d WHITE - photograph residual\n", c + 1);
    rt_thread_mdelay(2500);

    /* 3) 纯黑：残影显形为浅斑 */
    ui_heartbeat_feed();
    renderer->fill_rect(0, 0, W, H, 0);
    ui_board_epd_request_fast_bw();
    renderer->flush_display();
    ghost_wait_scan();
    rt_kprintf("[ghosttest] cycle %d BLACK - photograph residual\n", c + 1);
    rt_thread_mdelay(2500);
  }
  /* 收尾做一次官方全刷清屏 */
  ui_heartbeat_feed();
  renderer->clear_screen();
  ui_board_epd_request_full();
  renderer->flush_display();
  ghost_wait_scan();
  rt_kprintf("[ghosttest] done\n");
}

static int ghosttest_cmd(int argc, char **argv)
{
  int n = (argc >= 2) ? atoi(argv[1]) : 3;
  if (n < 1) n = 1;
  if (n > 20) n = 20;
  ui_ghost_test_cycles = n;
  rt_kprintf("[ghosttest] requested %d cycles\n", n);
  return 0;
}
MSH_CMD_EXPORT(ghosttest_cmd, ghosttest [cycles] - ghosting stress pattern for panel A/B test);


static void ui_monitor_thread(void *param)
{
  (void)param;
  while (!g_monitor_stop)
  {
    rt_thread_mdelay(1000);
    rt_tick_t last = g_ui_heartbeat;
    if (last != 0 && (rt_tick_get_millisecond() - last) > 20000)
    {
      rt_kprintf("[monitor] UI heartbeat lost >20s, force reset\n");
      rt_hw_cpu_reset();
    }
  }
}

void main_task(void *param)
{
#ifndef INK601_DEBUG_LOG
  /* 发布版：ulog 全局只输出 WARNING 及以上（INFO/DBG 静默）。
   * 注意 rt_kprintf 不走 ulog 过滤，msh 命令的回复不受影响。 */
  ulog_global_filter_lvl_set(LOG_LVL_WARNING);
#endif
  ulog_i("main", "Powering up the board");
  Board *board = Board::factory();
  board->power_up();
  /* USB MSC 不再开机常开：只有文件页点「U 盘模式」才打开 usb_reg。
   * 常开时 PC 会持续枚举并抢读 sd0，与本地 FAT 挂载竞争，实测导致
   * TF 读扇区随机变化、f_mount 返回 13（2026-12-12）。 */

#if !KIIKO_FONT_EXTERNAL
  rt_kprintf("TTF data at %p, size=%d\n", epub_ttf_data, epub_ttf_data_size);
#else
  rt_kprintf("TTF external mode (sans from NAND assets)\n");
#endif
  rt_kprintf("PSRAM free before font init: %d\n", heap_free_size());

  ulog_i("main", "Creating renderer");
  rt_tick_t _bt = rt_tick_get_millisecond();
  rt_kprintf("[boot] t0=%u renderer start\n", (unsigned)_bt);
  ::renderer = board->get_renderer();
  rt_kprintf("[boot] renderer(LCD open) +%ums\n", (unsigned)(rt_tick_get_millisecond() - _bt));
  _bt = rt_tick_get_millisecond();
  ulog_i("main", "Starting file system");
  /* TF 卡：先上电/复用 SPI1 再初始化（顺序在 start_filesystem 内保证）。
   * 这里不再单独 msd_reinit——引脚未复用前初始化会偶发“能过但块读全错”。
   * 注意：这里不能 open sd0 —— sd0 是 STANDALONE 设备，dfs_mount 内部要 open 它，
   * 被别人占着会返回 EBUSY，/sdcard 就永远挂不上。 */
  board->start_filesystem();
  rt_kprintf("[boot] filesystem +%ums\n", (unsigned)(rt_tick_get_millisecond() - _bt));
  _bt = rt_tick_get_millisecond();

  // FreeType 字体管理器初始化
  int font_count = font_manager_init("/fonts");
  for (int i = 0; i < font_count; i++) {
    rt_kprintf("Font [%d]: %s\n", i, font_manager_get_name(i));
  }
  reading_settings_load(renderer);
  reading_settings_use_reader_face(0);   /* UI 统一用内置字体（快） */
  ui_settings_load();
  time_sync_init();   /* NTP 校时线程：联网后自动同步，也可在设置里手动触发 */
  web_upload_init();  /* 无线传书 HTTP 服务线程：默认空闲，设置里手动开启 */
  Kk::setTheme(ui_settings().theme);   /* 恢复界面主题：灰阶 / 纯黑白 */
  ui_gpu_init();
  ui_power_init();
  /* 处理器频率档位（电池页里设置，省电与频率的唯一状态）：0 全速 / 1 均衡 / 2 省电 / 3 自动（空闲降速） */
  ui_power_set_freq(ui_settings().cpu_freq);
  ui_battery_log_init();   /* 每小时电量记录：开机先读回历史点 */
  /* 刷屏电源常驻开关已删：底层注释确认电源轨常驻会让静态画面漂灰、已降级为无效项，
   * 只保留连续翻页窗口内的保持（驱动内部处理），msh epdhold 仍可现场试。 */
  ui_board_epd_set_ripple_wipe(ui_settings().exp_ripple_wipe);   /* 实验项：水波纹错相清屏 */
  ui_board_epd_set_ripple_steps(ui_settings().ripple_steps);   /* 水波纹拆步数：固定内部值 8 */
  ui_board_epd_set_white_boost(ui_settings().exp_white_boost ? 4 : 0);   /* 实验项：灰阶推白增强 */
  /* GPU 加速还在适配中（调用厂商接口会让设备死机），暂时一律不启用 */
  ui_gpu_set_enabled(0);
  /* 照片灰阶标定已转正（实测 16 级亮度曲线）：常开，不再提供开关 */
  page_album_photo_cal_enable(1);

  rt_kprintf("PSRAM free after font init: %d\n", heap_free_size());
  rt_kprintf("[boot] font+settings +%ums\n", (unsigned)(rt_tick_get_millisecond() - _bt));
  _bt = rt_tick_get_millisecond();

  ui_queue = rt_mq_create("ui_act", sizeof(UIAction), 32, 0);
  ui_touch_queue = rt_mq_create("ui_tch", sizeof(UiTouchEvent), 64, 0);
  ulog_i("main", "Starting battery monitor");
  battery = board->get_battery(ui_queue);
  if (battery)
  {
    battery->setup();
  }
  renderer->set_margin_top(35);
  renderer->set_margin_left(10);
  renderer->set_margin_right(10);

  ulog_i("main", "Setting up controls");
  ButtonControls *button_controls = board->get_button_controls(ui_queue);
  ::touch_controls = board->get_touch_controls(renderer, ui_queue);

  ulog_i("main", "Controls configured");

  /* 新系统 UI：页面栈 + 三栏主页。触摸驱动只入队原始坐标。 */
  UiServices::setRenderer(renderer);
  UiServices::setBattery(battery);
  g_ui = new UiApp(renderer);
  /* PSRAM 池吃满时 operator new 返回 NULL（不抛异常），继续解引用会 HardFault 复位。
   * 这里先等一等（其它初始化释放的内存可能刚好够），仍失败就停在启动阶段而不是崩。 */
  for (int i = 0; !g_ui && i < 20; i++)
  {
    rt_kprintf("[boot] UiApp alloc failed (free=%d), retry %d\n", (int)heap_free_size(), i + 1);
    rt_thread_mdelay(200);
    g_ui = new UiApp(renderer);
  }
  if (!g_ui)
  {
    rt_kprintf("[boot] UiApp alloc failed: 内存不足，放弃进入 UI（不复位）\n");
    return;
  }
  g_ui->setTouchControls(touch_controls);
  RootPage *root_page = new RootPage();
  if (!root_page)
  {
    rt_kprintf("[boot] RootPage alloc failed: 内存不足，放弃进入 UI（不复位）\n");
    return;
  }
  g_ui->push(root_page);
  ui_new_input_enabled = 1;
  {
    rt_thread_t mt = rt_thread_create("ui_mon", ui_monitor_thread, RT_NULL, 2048, 1, 20);
    if (mt) rt_thread_startup(mt);
  }

  bluetooth_ui_enabled = ui_settings().bt_enabled ? true : false;
  /* 按存盘的开关自动起蓝牙。以前“上次崩过就不自动起”会把 bt_enabled 清 0，
   * 一次崩溃（甚至与蓝牙无关的崩溃）就让蓝牙永久默认关闭；现在始终按用户设置启动，
   * 崩溃记录只写日志，不再改设置。 */
  if (bluetooth_ui_enabled)
  {
    if (blackbox_had_crash())
      ulog_w("main", "last boot crashed; BT auto-start still enabled");
    rt_err_t bt_start = pan_init_start("EPD_Reader");
    ulog_i("main", "BT auto-start: %d", (int)bt_start);
  }
  ui_board_frontlight_apply(ui_settings().light_on ? ui_settings().cold : 0, ui_settings().light_on ? ui_settings().warm : 0);

  if (button_controls->did_wake_from_deep_sleep())
  {
    renderer->hydrate();
  }
  else
  {
    renderer->reset();
  }
  ui_state = MAIN_PAGE;
  g_ui->markDirty();
  g_ui->requestWhiteFullRefresh();
  g_ui->tick();
  rt_kprintf("[boot] first draw+refresh +%ums\n", (unsigned)(rt_tick_get_millisecond() - _bt));

  if(!touch_controls->isTouchEnabled())
  {
    touch_controls->powerOffTouch();
  }
  /* 不要在 UI 启动时停 SD：sleep_filesystem() 会把 SPI1 引脚复用成 GPIO 下拉，
   * PA25(MISO) 被拉低后所有 SD 读都返回 0x00（USB/书架读卡全挂）。 */
  // board->sleep_filesystem();
  rt_tick_t last_user_interaction = rt_tick_get_millisecond();
  ui_power_activity();
  int last_battery_percent = battery ? battery->get_percentage() : -1;
  bool last_battery_charging = battery ? battery->is_charging() : false;
  g_bluetooth_connected = pan_service_is_bt_connected() ? 1 : 0;
  int last_bluetooth_connected = g_bluetooth_connected;
  int last_pan_stack_ready = pan_service_is_ready() ? 1 : 0;
  static int s_charge_flap = 0;

  screen_init(ui_settings().timeout_min);   /* 单位是分钟；从 /ui.cfg 恢复，默认 30 */
  screen_load_full_refresh_period();          /* 读取旧刷新模式（迁移输入） */
  refresh_preset_boot();                      /* 刷新三档预设：迁移或按预设派生底层参数 */
  ui_board_epd_set_official_only(ui_settings().official_refresh);

  while (!ui_request_shutdown &&
         (rt_tick_get_millisecond() - last_user_interaction < 60 * 1000 * 60 * TIMEOUT_SHUTDOWN_TIME))
  {
    g_ui_heartbeat = rt_tick_get_millisecond();
    /* USB 存储模式：PC 枚举成 MSC 后卸载本地 FAT，避免两端并发写坏文件系统；
     * 安全弹出/拔线（state 离开 CONFIGURED）后自动重挂载并恢复 UI。 */
    {
      static bool s_usb_mode = false;
      static bool s_usb_reg_open = false;
      static int s_usb_lost = 0;
      static bool s_usb_vbus_seen = false;
      static rt_tick_t s_usb_enter_tick = 0;
      /* 强制退出：msh usbexit 或 USB 页上的「退出」按钮置位。
       * 拔线并不是唯一出口——主机只认到设备、没认到磁盘卷时（PC 侧“无介质”），
       * 页面既传不了文件也没有按钮，用户会被永远困在这一页。 */
      extern volatile int s_usb_force_exit;
      if (ui_usb_mode_request && !s_usb_reg_open)
      {
        rt_device_t ureg = rt_device_find("usb_reg");
        if (ureg)
        {
          rt_err_t r = rt_device_open(ureg, RT_DEVICE_OFLAG_RDWR);
          /* rt_device_open 不会触发 rt_usb_control：必须显式发 OPEN 才会打开
           * USB PHY/软连接，PC 此时才开始枚举（开机不再连 USB，避免抢读 sd0）。 */
          rt_device_control(ureg, RT_DEVICE_OFLAG_OPEN, RT_NULL);
          s_usb_reg_open = (r == RT_EOK);
          s_usb_lost = 0;
          s_usb_vbus_seen = false;
          rt_kprintf("[usbmode] usb device enable r=%d\n", (int)r);
        }
      }
      const bool cfg = usb_msc_configured();
      if (cfg && usbd_vbus_present())
        s_usb_vbus_seen = true;
      const bool vbus_lost = s_usb_vbus_seen && !usbd_vbus_present();
      /* 手动模式：只有用户在文件页点「U 盘模式」后才卸载本地文件系统。 */
      const bool want_usb = cfg && ui_usb_mode_request != 0;
      if (want_usb && !s_usb_mode)
      {
        g_ui->cancelPageWipe();
        /* SD 引脚可能被 UI 空闲/休眠逻辑复用成 GPIO → 进入 USB 存储模式前先还原为 SPI1，
         * 否则 PC 侧读 sd0 全部拿到 0x00（U 盘挂不上/超时）。 */
        SD_card_power_on();
        /* 暂停封面/书架扫描/相册缩略图线程以及无线传书、蓝牙传文件两个写卡入口，
         * 并确认全部停在任务边界，再卸载。
         * 否则卸载瞬间线程可能仍在读写 sdcard → elm UAF / 写坏 FAT。 */
        ui_storage_pause_set(1);
        bool workers_parked = false;
        /* 暂停广播已唤醒空闲 worker 立刻停靠；这里 5ms 步进确认，
         * 总时限仍 10s（2000×5ms），只是停靠完成后的尾巴从
         * 最长 50ms 缩到 5ms。 */
        for (int i = 0; i < 2000; i++)
        {
          if (ui_covers_worker_parked() && shelf_scan_worker_parked() && page_album_worker_parked() && fs_job_worker_parked() &&
              web_upload_parked() && bt_file_parked())
          { workers_parked = true; break; }
          ui_heartbeat_feed();   /* 慢 SD 下合法等待也喂心跳，避免看门狗误复位 */
          rt_thread_mdelay(5);
        }
        if (!workers_parked)
        {
          /* 后台任务迟迟不退出（如正在解超大图片）：放弃本次进入，绝不带并发卸载。 */
          ui_storage_pause_set(0);
          ui_usb_mode_request = 0;
          if (s_usb_reg_open)
          {
            rt_device_t ureg = rt_device_find("usb_reg");
            if (ureg)
            {
              rt_device_control(ureg, RT_DEVICE_OFLAG_CLOSE, RT_NULL);
              rt_device_close(ureg);
            }
            s_usb_reg_open = false;
          }
          rt_kprintf("[usbmode] enter aborted: background workers busy\n");
        }
        else
        {
        /* P0-4：强制停排版/预热线程并【阻塞确认退出】后再卸载文件系统。
         * 替代旧的 40×50ms=2s 盲等：超时卸载时排版线程仍可能经
         * ImageBlock/ZipFile 访问 dfs → elm/dhara UAF / 坏盘。 */
        ui_flush_deferred_saves();
        ui_reader_quiesce();
        ui_heartbeat_feed();
        epd_font_ft_preheat_stop();
        ui_heartbeat_feed();
        ui_reader_persist();
        /* New-1：文件字体的 FT face 持有 dfs fd，卸载后悬垂 → 先切内置内存字体 */
        {
          /* 用户字体的 FT face 可能仍常驻（即使当前显示的是内置字体） */
          int sz = epd_font_ft_get_size();
          epd_font_ft_deinit();
          epd_font_ft_init_builtin(sz > 0 ? sz : 32);
          reading_settings_use_reader_face(0);   /* 同步“当前为 UI 字体”状态 */
        }
        ui_heartbeat_feed();
        /* New-2：MSC 后端可能是 TF（sd0 优先），双卷同卸，避免陈旧 FAT 回写 */
        rt_kprintf("[usbmode] enter: unmount sdcard+root\n");
        g_usb_storage_ready = 0;
        dfs_unmount("/sdcard");
        dfs_unmount("/");
        ui_heartbeat_feed();
        s_usb_lost = 0;
        s_usb_vbus_seen = false;
        s_usb_enter_tick = rt_tick_get_millisecond();
        s_usb_force_exit = 0;
        s_usb_mode = true;
        g_in_usb_mode = 1;
        g_usb_storage_ready = 1;   /* 卸载完成，usb_disk 可以开始读 sd0 */
        draw_usb_storage_page();
        rt_kprintf("[usbmode] enter done\n");
        }
      }
      else if (s_usb_mode)
      {
        /* 退出条件：主机断开（拔线/挂起 → HAL 报 suspend/disconnect，core state 离开
         * CONFIGURED）或 VBUS 持续掉电。用 5×200ms 去抖，避免主机 USB reset 时误退。 */
        /* 另加两条出口：
         * 1) 强制退出（按钮 / msh usbexit）；
         * 2) 主机从头到尾没读过盘（g_msc_seq 一直是 0）超过 15 秒：PC 只认到设备
         *    没认到磁盘卷时用户什么都做不了，自动退回阅读界面。 */
        const bool never_read = (g_msc_seq == 0) &&
                                (rt_tick_get_millisecond() - s_usb_enter_tick > 15000);
        if (!cfg || vbus_lost || s_usb_force_exit || never_read)
          ++s_usb_lost;
        else
          s_usb_lost = 0;
      }
      if (s_usb_mode && s_usb_lost >= 5)
      {
        s_usb_mode = false;
        g_in_usb_mode = 0;
        s_usb_force_exit = 0;
        g_usb_storage_ready = 0;
        ui_usb_mode_request = 0;
        rt_kprintf("[usbmode] exit cfg=%d vbus_lost=%d\n", cfg ? 1 : 0, vbus_lost ? 1 : 0);
        if (s_usb_reg_open)
        {
          rt_device_t ureg = rt_device_find("usb_reg");
          if (ureg)
          {
            rt_device_control(ureg, RT_DEVICE_OFLAG_CLOSE, RT_NULL);
            rt_device_close(ureg);
          }
          s_usb_reg_open = false;
        }
        /* PHY 断开后给在途 MSC 请求一点收尾时间，避免其抢在 close 之后重开 sd0。 */
        rt_thread_mdelay(50);
        /* 重挂载总时限 + 心跳：死卡时不无限重试拖垮 UI。单次 mount 阻塞仍靠看门狗兜底。 */
        const rt_tick_t remount_start = rt_tick_get_millisecond();
        const rt_tick_t remount_cap = 8000;
        for (int i = 0; i < 3; i++)
        {
          if (rt_tick_get_millisecond() - remount_start > remount_cap) break;
          ui_heartbeat_feed();
          if (dfs_mount("flash0", "/", "elm", 0, 0) == 0) break;
          rt_kprintf("[usbmode] remount root retry %d\n", i + 1);
          rt_thread_mdelay(50);
        }
        {
          /* USB 后端访问时会 open sd0；sd0 是 STANDALONE，不先关闭则 dfs_mount 的 open 返回 EBUSY */
          rt_device_t sd = rt_device_find("sd0");
          if (sd && (sd->open_flag & RT_DEVICE_OFLAG_OPEN))
            rt_device_close(sd);
        }
        if (rt_device_find("sd0"))
        {
          mkdir("/sdcard", 0777);
          int mr = -1;
          for (int i = 0; i < 3; i++)
          {
            if (rt_tick_get_millisecond() - remount_start > remount_cap) break;
            ui_heartbeat_feed();
            mr = dfs_mount("sd0", "/sdcard", "elm", 0, 0);
            if (mr == 0) break;
            /* EBUSY：在途 MSC 读又打开了 sd0，再关一次重试。 */
            rt_device_t sd = rt_device_find("sd0");
            if (sd && (sd->open_flag & RT_DEVICE_OFLAG_OPEN)) rt_device_close(sd);
            rt_thread_mdelay(30);
          }
          rt_kprintf("[usbmode] remount sdcard r=%d\n", mr);
        }
        /* New-1：恢复用户字体（文件 face 重建）与排版设置 */
        reading_settings_load(renderer);
        /* P1-3：PC 可能增删书，复位加载标志让书架强制重扫 */
        epub_list_state.is_loaded = false;
        for (int i = 0; i < g_ui->depth(); i++)
        {
          if (g_ui->at(i)) g_ui->at(i)->onStorageExit();
        }
        /* New-4：PC 删了正在读的书 → 回书架，避免坏书路径 */
        if (g_ui->top() && strcmp(g_ui->top()->name(), "reader") == 0 && !ui_reader_active())
        {
          g_ui->popToRoot();
        }
        /* 存储已恢复：放行后台工作线程。 */
        ui_storage_pause_set(0);
        /* U 盘模式期间积压的按键/充电消息与触摸全部丢弃，避免退出后补放旧事件。 */
        {
          UIAction stale;
          while (rt_mq_recv(ui_queue, &stale, sizeof(UIAction), 0) == RT_EOK) {}
          ui_drain_touch_queue(false);
        }
        last_user_interaction = rt_tick_get_millisecond();
        ui_power_activity();
        g_ui->markDirty();
        g_ui->requestWhiteFullRefresh();
        g_ui->tick();
      }
      if (s_usb_mode)
      {
        usbdiag_sample();
        /* 设备侧手动退出：U 盘模式下按任意实体键即断开返回 UI。
         * 同时把积压消息收掉，避免队列堆满。 */
        UIAction umsg = NONE;
        if (rt_mq_recv(ui_queue, &umsg, sizeof(UIAction), rt_tick_from_millisecond(200)) == RT_EOK)
        {
          if (umsg == UP || umsg == DOWN || umsg == SELECT)
          {
            rt_kprintf("[usbmode] manual exit by key\n");
            s_usb_lost = 5;
          }
        }
        continue;
      }
    }
    if (ui_ghost_test_cycles > 0)
    {
      int n = ui_ghost_test_cycles;
      ui_ghost_test_cycles = 0;
      run_ghost_test(n);
      g_ui->markDirty();
      g_ui->requestFullRefresh();
      continue;
    }
    if (rt_tick_get_millisecond() - last_user_interaction >= 60 * 1000 * screen_get_timeout_shutdown_minutes() &&
      battery && battery->get_low_power_state() != 1 &&
      ui_state != WELCOME_PAGE &&
      ui_state != CHARGING_PAGE &&
      ui_state != LOW_POWER_PAGE &&
      screen_get_timeout_shutdown_minutes())
    {
      if (!have_idle_state)
      {
        g_ui->cancelPageWipe();
        have_idle_state = true;
        board->wakeup_filesystem();
        ui_flush_deferred_saves();
        ui_reader_persist();   /* 休眠前落盘 */
        /* 官方运行期从不把 SPI1 引脚复用走：屏保页仍会预取封面，一旦此刻
         * 引脚是 GPIO 下拉，封面线程会读到随机扇区。SD 只在真正深睡时停。 */
      }
      ui_board_frontlight_sleep();   /* 空闲休眠：先关前光，降低功耗/发热 */
      renderer->set_margin_bottom(0);
      draw_welcome_page(battery);
      ui_board_epd_power_down();   /* 空闲下电，唤醒刷新重新上电 */
    }
    /* SDK 用 -fshort-enums：UIAction 只有 1 字节，队列消息也是 1 字节。
     * 必须按 sizeof(UIAction) 接收；用 uint32_t 收会留下 3 字节栈垃圾，
     * UI_TOUCH_EVENT 变成 0xFFFFFFxx 负值，触摸队列永远得不到分发。 */
    UIAction msg_data = NONE;
    /* 有被推迟的 EPD 快照时用短超时轮询，扫描一结束就立刻补交新帧；
     * 否则保持 100ms 空闲轮询，兼顾误丢唤醒时的触摸补排空延迟。 */
    const int wait_ms = (renderer && renderer->flush_pending()) ? 5
                      : (ui_reader_prefetch_active() ? 2
                      : (ui_board_epd_scan_busy() ? 12 : 100));
    /* 输入事件已在队列里时不要睡：got_msg 后最后一轮 50 ms 的等待会把点击→刷屏
     * 推迟约 60 ms（日志 [scan] queue 63 ms），改成只在真正空闲时睡。 */
    const bool pending_touch = ui_touch_queue && ui_touch_queue->entry > 0;
    const bool got_msg =
        (rt_mq_recv(ui_queue, &msg_data, sizeof(UIAction), rt_tick_from_millisecond(wait_ms)) == RT_EOK);
    if (got_msg)
    {
      UIAction ui_action = (UIAction)msg_data;

      if (ui_action == MSG_UPDATE_CHARGE_STATUS)
      {
        /* 充电芯片的状态回调会频繁触发且标志来回翻转：只有电量百分比或
         * （稳定后的）充电状态与屏上已显示的不同时才重画，否则不做整屏刷新。 */
        int pct_now = battery ? battery->get_percentage() : -1;
        if (battery && pct_now != last_battery_percent)
        {
          last_battery_percent = pct_now;
          /* System screens are drawn outside UiApp. Background status updates must not
           * repaint the hidden home page over the visible lock screen. */
          if (ui_state == MAIN_PAGE) ui_battery_redraw();
        }
        continue;
      }
      if (ui_action == MSG_BATTERY_CHECK)
      {
        /* 刷屏时电流大、电压会被瞬时拉低：这一轮直接跳过，等 10 秒后的下一次再采。
         * 电量是纯电压查表（无库仑计），采到压低后的值会直接把百分比算低。 */
        if (ui_board_epd_scan_busy())
        {
          /* 跳过本轮 */
        }
        else if (battery)
        {
          float voltage = battery->get_voltage();
          uint8_t percentage = battery->get_percentage();
          bool is_charging = battery->is_charging();
          rt_kprintf("[ADCBattery] Battery Level %f, percent %d, charging %d\n",
                     voltage, (int)percentage, is_charging);
          /* 每小时记一个点：设置里的电池页用它画曲线 */
          ui_battery_log_poll((uint32_t)(voltage + 0.5f), (int)percentage, is_charging);

#ifndef SF32LB57X
          ADCBattery* adc_battery = static_cast<ADCBattery*>(battery);
          if (percentage < 2 && !is_charging && adc_battery->get_low_power_state() != 1) {
            adc_battery->set_low_power_state(1);
            UIAction msg = MSG_DRAW_LOW_POWER_PAGE;
            rt_mq_send(ui_queue, &msg, sizeof(UIAction));
          } else if (is_charging && adc_battery->get_low_power_state() == 1) {
            UIAction msg = MSG_DRAW_CHARGE_PAGE;
            rt_mq_send(ui_queue, &msg, sizeof(UIAction));
          } else if (percentage >= 2 && adc_battery->get_low_power_state() == 1) {
            adc_battery->set_low_power_state(0);
            UIAction msg = MSG_DRAW_WELCOME_PAGE;
            rt_mq_send(ui_queue, &msg, sizeof(UIAction));
          }
#endif
        }
        continue;
      }
      if (ui_action == MSG_DRAW_LOW_POWER_PAGE || ui_action == MSG_DRAW_CHARGE_PAGE || ui_action == MSG_DRAW_WELCOME_PAGE)
      {
        g_ui->cancelPageWipe();
        rt_kprintf("battery msg: %d\n", ui_action);
        switch (ui_action)
        {
            case MSG_DRAW_LOW_POWER_PAGE:
                rt_kprintf("low_power\n");
                renderer->set_margin_bottom(0);
                draw_low_power_page(battery);
                break;
            case MSG_DRAW_CHARGE_PAGE:
                rt_kprintf("charge_power\n");
                draw_charge_page(battery);
                break;
            case MSG_DRAW_WELCOME_PAGE:
                rt_kprintf("power ok , welcome\n");
                draw_welcome_page(battery);
                break;
            default:
                break;
        }
        continue;   /* 系统页已自行刷屏，不要再用底栏/状态栏覆盖 */
      }

      rt_kprintf("no battery msg: %d\n", msg_data);
      board->wakeup_filesystem();
      if (ui_state == WELCOME_PAGE && ui_action != MSG_POWER_WAKE)
      {
        /* 睡眠态只认电源键：触摸、翻页键等一律丢弃，不唤醒。 */
        ui_drain_touch_queue(false);
        continue;
      }
      if (ui_action != NONE)
      {
        if(ui_state == WELCOME_PAGE)
        {
          /* 唤醒必须能重绘：界面冻结（诊断图）在这里强制解除。 */
          ui_freeze_release();
          ui_touch_sleeping = 0;
          if (touch_controls) touch_controls->powerOnTouch();
          ui_board_frontlight_resume();   /* 唤醒：恢复休眠前的前光 */
          ui_drain_touch_queue(false);   /* 丢弃唤醒用的按下/抬起，避免下一轮重复命中 */
          ui_state = MAIN_PAGE;
          g_ui->markDirty();
          /* The lock page is a gray system frame. Land the home page from a white field
           * instead of driving gray cover pixels directly into gray home artwork. */
          g_ui->requestWhiteFullRefresh();
          g_ui->tick();
          have_idle_state = false;
          last_user_interaction = rt_tick_get_millisecond();
          ui_power_activity();
          epd_font_ft_preheat_stop();
          /* 不要在唤醒后停 SD：引脚被切成 GPIO 下拉后，后台书架扫描/封面线程
           * 读到的是随机数据（线上表现为 TF 内容时好时坏）。SD 只在真正
           * 深度休眠（prepare_to_sleep）时停。 */
          continue;
        }
        last_user_interaction = rt_tick_get_millisecond();
        ui_power_activity();

        if (ui_action == UI_TOUCH_EVENT)
        {
          /* U 盘模式那一页不是 UiPage：触摸自己吃掉，只有底部按钮能触发退出。 */
          if (g_in_usb_mode) usb_page_handle_touch();
          /* 刷屏期间的触摸不再整批丢弃：ui_drain_touch_queue 内部分流——
           * 阅读页翻页意图预排队（带噪声校验），其余仍丢弃，避免一次
           * 点击变两次翻页。 */
          else ui_drain_touch_queue(true);
        }
        else if (ui_action == UP || ui_action == DOWN || ui_action == SELECT)
        {
          g_ui->handleKey(ui_action);   /* 实体翻页键/确认键 */
        }
        epd_font_ft_preheat_stop();
        /* SD 卡休眠推迟到 tick 之后：阅读页重绘/排版需要文件系统 */
      }

      // 注意：蓝牙 toggle 处理放在 flush 之前，确保一次刷屏就显示最新状态
      if (bluetooth_pending_toggle)
      {
        rt_err_t toggle_result = RT_EOK;

        renderer->show_busy();
        bool new_bluetooth_state = !bluetooth_ui_enabled;
        if (new_bluetooth_state)
        {
          if (g_pan_init_state == 0)
          {
            toggle_result = pan_init_start("EPD_Reader");
            if (toggle_result == RT_EOK)
              rt_thread_mdelay(5);  /* Avoid competing with the current UI refresh. */
          }
          else
          {
            toggle_result = pan_service_set_enabled(RT_TRUE);
          }
        }
        else
        {
          if (g_pan_init_state == 2)
            toggle_result = pan_service_set_enabled(RT_FALSE);
          g_bluetooth_connected = 0;
          last_bluetooth_connected = 0;
        }

        if (toggle_result != RT_EOK)
        {
          ulog_w("main", "PAN async init start failed: %d", toggle_result);
        }
        else
        {
          bluetooth_ui_enabled = new_bluetooth_state;
          /* 开关落盘：以前只改内存，重启就回到关 */
          ui_settings().bt_enabled = new_bluetooth_state ? 1 : 0;
          ui_settings_save_deferred();
          if (!new_bluetooth_state)
          {
            g_bluetooth_connected = 0;
            last_bluetooth_connected = 0;
          }
        }

        bluetooth_pending_toggle = false;
        if (ui_state == MAIN_PAGE) g_ui->markDirty();
      }

      if (ui_state == MAIN_PAGE) g_ui->tick();
      if (ui_request_sleep)
      {
        g_ui->cancelPageWipe();
        ui_request_sleep = 0;
        have_idle_state = false;
        ui_board_frontlight_sleep();
        renderer->set_margin_bottom(0);
        draw_welcome_page(battery);
      }
      /* 不再在空闲时停 SD：sleep_filesystem() 会把 SPI1 引脚复用成 GPIO 下拉，
       * 之后书架/文件/USB 任何读卡都会拿到 0x00。内置卡常开即可。 */
      if (battery) {
        last_battery_percent = battery->get_percentage();
        last_battery_charging = battery->is_charging();
      }

    } else {
      // ============================================================
      // rt_mq_recv 超时 — 内置 SD 常开，不再停车。
      // 若触摸唤醒消息恰好因 ui_queue 满而被丢弃，这里补一次队列排空，
      // 避免已入队的点击一直等到下一条按键消息才处理（最长 500ms 卡顿）。
      // ============================================================
      ui_drain_touch_queue(ui_state != WELCOME_PAGE);   /* 睡眠态只排空，不分发 */
      /* 阅读页空闲：分段预绘下一页（每次约 35ms，用户有操作时下一轮立即响应）。
       * 扫描进行中不预绘：CPU 争用会把屏幕刷新本身拖慢 200~400ms。 */
      if (ui_state == MAIN_PAGE && g_ui && !g_ui->isDirty() && g_ui->top() &&
          !strcmp(g_ui->top()->name(), "reader") && !ui_board_epd_scan_busy())
        ui_reader_prefetch_idle(35);
      /* 省电模式：界面没有待画的内容、不在刷屏、不在预绘时，允许处理器降速 */
      if (ui_state == MAIN_PAGE && g_ui && !g_ui->isDirty() && !ui_reader_prefetch_active() &&
          !ui_board_epd_scan_busy() && !(renderer && renderer->flush_pending()))
          ui_power_idle();
    }

    /* 电源键长按：3 秒弹电源菜单，继续按到 10 秒强制重启 */
    if (g_pwr_down && ui_state == MAIN_PAGE)
    {
      rt_tick_t now = rt_tick_get_millisecond();
      rt_tick_t held = (now >= g_pwr_down_ms) ? (now - g_pwr_down_ms) : 0;
      if (held >= 10000)
      {
        rt_kprintf("[power] long-hold 10s, force reboot\n");
        rt_hw_cpu_reset();
      }
      if (held >= 3000 && !g_pwr_dialog_done && !g_pwr_dialog_open)
      {
        g_pwr_dialog_done = 1;
        PowerMenuPage *menu = new PowerMenuPage();
        if (menu)
        {
          g_ui->push(menu);
          g_ui->tick();
        }
        else
        {
          /* 内存不足：这次不弹菜单（标记仍置 1，避免主循环每轮重试刷日志），
           * 松开再长按即可重试；不要把 NULL 压进页面栈。 */
          rt_kprintf("[power] PowerMenuPage alloc failed, menu skipped\n");
        }
      }
    }

    /* 自动翻页：仅阅读页顶层、且开关打开时按设定间隔翻页 */
    {
      static rt_tick_t s_auto_next = 0;
      UiPage *top = g_ui->top();
      bool in_reader = top && !strcmp(top->name(), "reader");
      if (ui_settings().auto_turn && ui_state == MAIN_PAGE && in_reader)
      {
        rt_tick_t now = rt_tick_get_millisecond();
        int sec = ui_settings().turn_sec;
        if (sec < 3) sec = 3;
        if (!s_auto_next) s_auto_next = now + (rt_tick_t)sec * 1000;
        else if (now >= s_auto_next)
        {
          s_auto_next = now + (rt_tick_t)sec * 1000;
          g_ui->handleKey(DOWN);
          g_ui->tick();
          last_user_interaction = rt_tick_get_millisecond();
          ui_power_activity();
        }
      }
      else
      {
        s_auto_next = 0;
      }
    }

    int current_bluetooth_connected = pan_service_is_bt_connected() ? 1 : 0;
    int current_pan_stack_ready = pan_service_is_ready() ? 1 : 0;
    if (current_bluetooth_connected != last_bluetooth_connected)
    {
      g_bluetooth_connected = current_bluetooth_connected;
      if (ui_state == MAIN_PAGE)
      {
        g_ui->markDirty();
        g_ui->tick();
      }
      last_bluetooth_connected = current_bluetooth_connected;
    }
    if (current_pan_stack_ready != last_pan_stack_ready)
    {
      if (ui_state == MAIN_PAGE)
      {
        g_ui->markDirty();
        g_ui->tick();
      }
      last_pan_stack_ready = current_pan_stack_ready;
    }

    // 电池状态 + 刷屏：百分比变化立即刷新；充电标志在设备上会来回跳
    // （实测 0→1→0 连续翻转），每次翻转都重画整页会带来一次多余的全屏刷新，
    // 因此充电标志要连续 3 次采样一致才认为真的变了。
    if (battery) {
      int cur_percent = battery->get_percentage();
      bool cur_charging = battery->is_charging();
      bool changed = (cur_percent != last_battery_percent);
      if (cur_charging != last_battery_charging)
      {
        if (++s_charge_flap >= 3) { s_charge_flap = 0; changed = true; }
      }
      else
      {
        s_charge_flap = 0;
      }
      if (changed) {
        ulog_i("main", "Battery changed: %d%%->%d%%, charging=%d->%d",
               last_battery_percent, cur_percent,
               last_battery_charging, cur_charging);
        if (ui_state == MAIN_PAGE) ui_battery_redraw();
        last_battery_percent = cur_percent;
        last_battery_charging = cur_charging;
      }
    }
    if (ui_request_redraw)
    {
      int why = ui_request_redraw;
      ui_request_redraw = 0;
      /* 整幅照片刚解码完：这一帧先刷白再全刷，灰阶才准、占位不留残影。
       * 只在照片页还在栈顶时生效，用户已经退出去就不打扰别的页面。 */
      if (ui_request_white_first)
      {
        ui_request_white_first = 0;
        if (g_ui->top() && !strcmp(g_ui->top()->name(), "photo")) g_ui->requestWhiteFirst();
      }
      /* 封面就绪(2)只影响书架/首页：阅读页或弹层打开时忽略；
       * 且多个封面连续就绪时合并成一次重绘（至少间隔 1.5 秒），
       * 否则每张封面都触发一次整页重画+刷屏，回到书架会连续闪好几下。 */
      static rt_tick_t s_last_cover_redraw = 0;
      bool cover_ok = (why != 2);
      /* A lock-screen cover may finish decoding after the screen is already asleep.
       * Redraw just that screen once so users do not remain on the generated placeholder. */
      if (why == 3 && ui_state == WELCOME_PAGE && ui_settings().lock_style == 1 &&
          g_last_read_index >= 0 && g_last_read_index < epub_list_state.num_epubs &&
          ui_cover_lock_ready(g_last_read_index) &&
          s_lock_cover_drawn_index != g_last_read_index)
      {
        if (renderer && (renderer->flush_pending() || ui_board_epd_scan_busy()))
          ui_request_redraw = 3; /* Keep the full-refresh request attached to the frame that will be sent. */
        else
          draw_welcome_page(battery, true);
        cover_ok = false;
      }
      else if (why == 3)
      {
        cover_ok = false;
      }
      if ((why == 2 || why == 3) && ui_state == MAIN_PAGE && g_ui->depth() == 1 && g_ui->top() &&
          !strcmp(g_ui->top()->name(), "root") &&
          static_cast<RootPage *>(g_ui->top())->showingLibrary())
      {
        if (renderer && (renderer->flush_pending() || ui_board_epd_scan_busy()))
        {
          ui_request_redraw = why;
          cover_ok = false;
        }
        else
        {
          /* Cover-cache completion only needs a differential page update. Do not force
           * another full refresh after the page was already cleared. */
          rt_tick_t now = rt_tick_get_millisecond();
          if (why == 3 || now - s_last_cover_redraw >= 1500)
          {
            s_last_cover_redraw = now;
            cover_ok = true;
          }
          else ui_request_redraw = 2;   /* 稍后再画 */
        }
      }
      if (ui_state == MAIN_PAGE && cover_ok && (why == 1 || g_ui->depth() == 1))
      {
        g_ui->markDirty();
        g_ui->tick();
      }
    }
    /* 扫描忙时被推迟的刷屏在这里补交，主循环全程不被 EPD 扫描阻塞 */
    if (renderer)
    {
      renderer->poll_rescan();
    }
    /* 界面停顿后自动清一次残影 */
    if (g_ui && ui_state == MAIN_PAGE)
    {
      g_ui->idleClean();
      /* 页面可以在这一轮接着做费时的工作（如切换字体后的重新排版），做完由下一行刷出去 */
      if (g_ui->top()) g_ui->top()->onPoll(*g_ui);
      if (g_ui->isDirty()) g_ui->tick();
    }
    /* 翻页预排队执行（1 深度）：刷新空闲且仍在阅读页时立即翻一页，
     * 剩余排队等这一页刷完再执行；已离开阅读页/休眠则整队作废。 */
    if (!g_turn_queue.empty((uint32_t)rt_tick_get_millisecond()))
    {
      if (ui_state != MAIN_PAGE || !ui_top_is_reader())
      {
        g_turn_queue.clear();
        g_turn_press_active = false;
      }
      else if (!ui_board_epd_scan_busy() &&
               !(renderer && renderer->flush_pending()) && !g_ui->isDirty())
      {
        const int dir = g_turn_queue.pop((uint32_t)rt_tick_get_millisecond());
        if (dir != 0)
        {
          rt_kprintf("[turnq] execute dir=%d pending=%d\n", dir, g_turn_queue.pending);
          g_ui->handleKey(dir > 0 ? DOWN : UP);
          g_ui->tick();
          last_user_interaction = rt_tick_get_millisecond();
          ui_power_activity();
        }
      }
    }
    ui_flush_deferred_saves();
    // 空闲时才长延时；有消息时仅短让出，避免积压唤醒每条空转 50ms 造成滚雪球延迟
    rt_thread_mdelay((got_msg || pending_touch || ui_reader_prefetch_active()) ? 2 : 50);
  }

  if (g_ui) g_ui->cancelPageWipe();
  g_monitor_stop = 1;   /* 进入关机/深睡，停止心跳监控避免误复位 */
  ulog_i("main", "Saving state");
  /* 深度休眠会下电 TF 卡：先让阅读会话落盘并释放 ZIP、字体与章节句柄。 */
  ui_flush_deferred_saves();
  ui_reader_quiesce();
  ui_reader_persist();
  /* 下电前同样停住后台存储线程（尽力等待 5 秒），避免 stop_filesystem 时并发读卡。 */
  ui_storage_pause_set(1);
  /* 同上：5ms 步进、总时限仍 5s，休眠前等待尾巴缩短。 */
  for (int i = 0; i < 1000; i++)
  {
    if (ui_covers_worker_parked() && shelf_scan_worker_parked() && page_album_worker_parked() && fs_job_worker_parked() &&
        web_upload_parked() && bt_file_parked()) break;
    ui_heartbeat_feed();
    rt_thread_mdelay(5);
  }
  renderer->dehydrate();
  board->stop_filesystem();
  renderer->set_margin_bottom(0);
  draw_shutdown_page();
  board->prepare_to_sleep();
  ulog_i("main", "Entering deep sleep");
  rt_thread_delay(rt_tick_from_millisecond(500));
}

extern "C"
{
  int main()
  {
    rt_pm_request(PM_SLEEP_MODE_IDLE);
    ulog_i("main", "epub list state num_epubs=%d", epub_list_state.num_epubs);
    ulog_i("main", "epub list state is_loaded=%d", epub_list_state.is_loaded);
    ulog_i("main", "epub list state selected_item=%d", epub_list_state.selected_item);
    ulog_i("main", "Memory before main task start %d", heap_free_size());
    main_task(NULL);
    while(1)
    {
      rt_thread_delay(1000);
      ulog_i("main","__main_lopp__");
    }
    return 0;
  }
}
