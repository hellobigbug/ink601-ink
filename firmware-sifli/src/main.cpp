#include <rtthread.h>
#include <rtdevice.h>
#include <string.h>
#include <board.h>
#include <bf0_hal.h>
#include <dfs_posix.h>
#include "drivers/usb_device.h"
#include "drivers/usb_common.h"
#include "book_progress.h"
#include "EpubList/EpubList.h"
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
#include "ui/ui_settings.h"
#include "ui/ui_board.h"
#ifndef SF32LB57X
#include "boards/battery/ADCBattery.h"
#endif

#undef LOG_TAG
#undef DBG_LEVEL
#define  DBG_LEVEL            DBG_LOG //DBG_INFO  //
#define LOG_TAG                "EPUB.main"
#define TIMEOUT_SHUTDOWN_TIME 5 // 默认关机超时（小时）；0 表示不关机
#include <rtdbg.h>



extern "C"
{
  #include "pan.h"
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
  extern const unsigned char epub_ttf_data[];
  extern const int epub_ttf_data_size;
  void SD_card_power_on(void);
  rt_err_t msd_reinit(void);
  void bc601_tf_power_cycle(void);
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

void save_reading_progress(void)
{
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
    }
    const char *last = NULL;
    if (g_last_read_index >= 0 && g_last_read_index < n)
        last = epub_list_state.epub_list[g_last_read_index].path;
    book_progress_save(ents, n, last);
}

static volatile int g_pan_init_state = 0;

static void pan_init_thread_entry(void *parameter)
{
  const char *local_name = (const char *)parameter;
  rt_err_t result = pan_service_init(local_name, RT_FALSE);
  if (result != RT_EOK)
  {
    g_pan_init_state = 0;
    bluetooth_ui_enabled = false;
    ui_request_redraw = 1;
    ulog_w("main", "PAN service init failed: %d", result);
    return;
  }

  g_pan_init_state = 2;
  if (!bluetooth_ui_enabled)
    pan_service_set_enabled(RT_FALSE);
}

Battery *battery = nullptr;
// 给open_tp_lcd和close_tp_lcd用的
Renderer *renderer = nullptr;
TouchControls *touch_controls = nullptr;
rt_mq_t ui_queue = RT_NULL;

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

// 统一刷屏入口：按历史行为直接同步 flush 当前帧缓冲
static void request_flush(void)
{
  if (renderer)
    renderer->flush_display();
}

void draw_welcome_page(Battery *battery)
{
  if (ui_state == WELCOME_PAGE) return;
  ui_state = WELCOME_PAGE;
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  renderer->fill_rect(0, 0, UiTheme::SCREEN_W, UiTheme::SCREEN_H, 0);
  renderer->set_margin_top(35);
  draw_status_bar(renderer, battery);
  const int img_width = 649, img_height = 150;
  int center_x = renderer->get_page_width() / 2;
  int center_y = 35 + (renderer->get_page_height() - 35) / 2;
  EpdiyFrameBufferRenderer* fb_renderer = static_cast<EpdiyFrameBufferRenderer*>(renderer);
  fb_renderer->show_img(center_x - img_width / 2, center_y - img_height / 2, img_width, img_height, welcome_map);
  request_flush();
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
    renderer->flush_display();
}

/* USB 状态诊断 */
static int usbstat(int argc, char **argv)
{
  (void)argc; (void)argv;
  rt_device_t d = rt_device_find("usbd");
  udevice_t ud = d ? rt_usbd_find_device((udcd_t)d) : RT_NULL;
  rt_kprintf("usb: udc=%p state=%d backend=%s\n", (void *)d,
             ud ? (int)ud->state : -1,
             rt_device_find("sd0") ? "sd0" : "elmblk0");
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
  ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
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
  const int W = UiTheme::SCREEN_W;
  const int H = UiTheme::SCREEN_H;
  const int lh = renderer->get_line_height();
  /* USB 插头图标 */
  ui_round_stroke(renderer, W / 2 - 50, H / 2 - 170, 100, 70, 10, 3);
  renderer->fill_rect(W / 2 - 18, H / 2 - 190, 36, 22, 0);
  renderer->fill_rect(W / 2 - 8, H / 2 - 186, 5, 12, 255);
  renderer->fill_rect(W / 2 + 3, H / 2 - 186, 5, 12, 255);
  const char *t1 = "USB 存储模式";
  int tw = renderer->get_text_width(t1);
  ui_text(renderer, W / 2 - tw / 2, H / 2 - 60, t1, true);
  const bool has_tf = rt_device_find("sd0") != NULL;
  const char *t2 = "电脑正在读写本书库";
  tw = renderer->get_text_width(t2);
  ui_text_gray(renderer, W / 2 - tw / 2, H / 2 + 10, t2, false, UiTheme::GRAY_TEXT);
  const char *t3 = "安全弹出或拔线后自动恢复";
  tw = renderer->get_text_width(t3);
  ui_text_gray(renderer, W / 2 - tw / 2, H / 2 + 10 + lh + 8, t3, false, UiTheme::GRAY_TEXT_LIGHT);
  ui_board_epd_request_full();
  renderer->flush_display();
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
      g_ui->handleInput(input);
    }
  }
}

void main_task(void *param)
{
  rt_kprintf("[BOOT] main_task start\n");
  ulog_i("main", "Powering up the board");
  Board *board = Board::factory();
  board->power_up();
  /* USB MSC：SiFli PHY 需 open usb_reg 才启用协议栈（官方由 app_usb_init 负责，
   * 移植时遗漏导致 USB 从不枚举）。开机常开；插拔由协议栈 connect/disconnect 处理。 */
  {
    rt_device_t ureg = rt_device_find("usb_reg");
    if (ureg) rt_device_open(ureg, RT_DEVICE_OFLAG_RDWR);
  }

  rt_kprintf("TTF data at %p, size=%d\n", epub_ttf_data, epub_ttf_data_size);
  rt_kprintf("PSRAM free before font init: %d\n", heap_free_size());

  rt_kprintf("[BOOT] board ok, creating renderer\n");
  ulog_i("main", "Creating renderer");
  ::renderer = board->get_renderer();
  rt_kprintf("[BOOT] renderer ok, fs start\n");
  ulog_i("main", "Starting file system");
  /* TF 卡：LDO3.3V 已由 INIT_BOARD 上电；再强制重识别一次，
   * 避免 INIT_PREV 阶段供电未稳导致卡初始化后半死不活（读超时）。
   * 注意：这里不能 open sd0 —— sd0 是 STANDALONE 设备，dfs_mount 内部要 open 它，
   * 被别人占着会返回 EBUSY，/sdcard 就永远挂不上。 */
  rt_kprintf("[tf] msd_reinit=%d\n", (int)msd_reinit());
  board->start_filesystem();

  // FreeType 字体管理器初始化
  rt_kprintf("[BOOT] fs ok, font init\n");
  int font_count = font_manager_init("/fonts");
  for (int i = 0; i < font_count; i++) {
    rt_kprintf("Font [%d]: %s\n", i, font_manager_get_name(i));
  }
  reading_settings_load(renderer);
  ui_settings_load();

  rt_kprintf("PSRAM free after font init: %d\n", heap_free_size());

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

  rt_kprintf("[BOOT] controls ok, ui start\n");
  ulog_i("main", "Controls configured");

  /* 新系统 UI：页面栈 + 三栏主页。触摸驱动只入队原始坐标。 */
  UiServices::setRenderer(renderer);
  UiServices::setBattery(battery);
  g_ui = new UiApp(renderer);
  g_ui->setTouchControls(touch_controls);
  g_ui->push(new RootPage());
  ui_new_input_enabled = 1;

  bluetooth_ui_enabled = ui_settings().bt_enabled ? true : false;
  ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);

  if (button_controls->did_wake_from_deep_sleep())
  {
    renderer->hydrate();
  }
  else
  {
    renderer->reset();
  }
  rt_kprintf("[BOOT] ui built, first flush\n");
  ui_state = MAIN_PAGE;
  g_ui->markDirty();
  g_ui->requestFullRefresh();
  g_ui->tick();

  if(!touch_controls->isTouchEnabled())
  {
    touch_controls->powerOffTouch();
  }
  /* 不要在 UI 启动时停 SD：sleep_filesystem() 会把 SPI1 引脚复用成 GPIO 下拉，
   * PA25(MISO) 被拉低后所有 SD 读都返回 0x00（USB/书架读卡全挂）。 */
  // board->sleep_filesystem();
  rt_tick_t last_user_interaction = rt_tick_get_millisecond();
  int last_battery_percent = battery ? battery->get_percentage() : -1;
  bool last_battery_charging = battery ? battery->is_charging() : false;
  g_bluetooth_connected = pan_service_is_bt_connected() ? 1 : 0;
  int last_bluetooth_connected = g_bluetooth_connected;

  screen_init(ui_settings().timeout_min);   /* 单位是分钟；从 /ui.cfg 恢复，默认 30 */
  screen_load_full_refresh_period();          /* 读取上次选择的刷新模式 */
  ui_board_epd_set_full_refresh_period(screen_get_full_refresh_period());

  while (!ui_request_shutdown &&
         (rt_tick_get_millisecond() - last_user_interaction < 60 * 1000 * 60 * TIMEOUT_SHUTDOWN_TIME))
  {
    /* USB 存储模式：PC 枚举成 MSC 后卸载本地 FAT，避免两端并发写坏文件系统；
     * 安全弹出/拔线（state 离开 CONFIGURED）后自动重挂载并恢复 UI。 */
    {
      static bool s_usb_mode = false;
      const bool cfg = usb_msc_configured();
      if (cfg && !s_usb_mode)
      {
        /* SD 引脚可能被 UI 空闲/休眠逻辑复用成 GPIO → 进入 USB 存储模式前先还原为 SPI1，
         * 否则 PC 侧读 sd0 全部拿到 0x00（U 盘挂不上/超时）。 */
        SD_card_power_on();
        /* P0-4：强制停排版/预热线程并【阻塞确认退出】后再卸载文件系统。
         * 替代旧的 40×50ms=2s 盲等：超时卸载时排版线程仍可能经
         * ImageBlock/ZipFile 访问 dfs → elm/dhara UAF / 坏盘。 */
        ui_reader_quiesce();
        epd_font_ft_preheat_stop();
        ui_reader_persist();
        /* New-1：文件字体的 FT face 持有 dfs fd，卸载后悬垂 → 先切内置内存字体 */
        if (font_manager_get_current() > 0)
        {
          int sz = epd_font_ft_get_size();
          epd_font_ft_deinit();
          epd_font_ft_init_builtin(sz > 0 ? sz : 32);
        }
        /* New-2：MSC 后端可能是 TF（sd0 优先），双卷同卸，避免陈旧 FAT 回写 */
        rt_kprintf("[usbmode] enter: unmount sdcard+root\n");
        dfs_unmount("/sdcard");
        dfs_unmount("/");
        s_usb_mode = true;
        draw_usb_storage_page();
        rt_kprintf("[usbmode] enter done\n");
      }
      else if (!cfg && s_usb_mode)
      {
        s_usb_mode = false;
        dfs_mount("flash0", "/", "elm", 0, 0);
        {
          /* USB 后端访问时会 open sd0；sd0 是 STANDALONE，不先关闭则 dfs_mount 的 open 返回 EBUSY */
          rt_device_t sd = rt_device_find("sd0");
          if (sd && (sd->open_flag & RT_DEVICE_OFLAG_OPEN))
            rt_device_close(sd);
        }
        if (rt_device_find("sd0"))
        {
          mkdir("/sdcard", 0777);
          rt_kprintf("[usbmode] remount sdcard r=%d\n", dfs_mount("sd0", "/sdcard", "elm", 0, 0));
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
        last_user_interaction = rt_tick_get_millisecond();
        g_ui->markDirty();
        g_ui->requestFullRefresh();
        g_ui->tick();
      }
      if (s_usb_mode)
      {
        usbdiag_sample();
        rt_thread_mdelay(200);
        continue;
      }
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
        have_idle_state = true;
        board->wakeup_filesystem();
        ui_reader_persist();   /* 休眠前落盘 */
        board->sleep_filesystem();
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
    const bool got_msg =
        (rt_mq_recv(ui_queue, &msg_data, sizeof(UIAction), rt_tick_from_millisecond(500)) == RT_EOK);
    if (got_msg)
    {
      UIAction ui_action = (UIAction)msg_data;

      if (ui_action == MSG_UPDATE_CHARGE_STATUS)
      {
        g_ui->markDirty();
        g_ui->tick();
        continue;
      }
      if (ui_action == MSG_BATTERY_CHECK)
      {
        // Periodic battery check: do the heavy work (ADC, calculator) here
        // in main loop context instead of timer callback
        if (battery)
        {
          float voltage = battery->get_voltage();
          uint8_t percentage = battery->get_percentage();
          bool is_charging = battery->is_charging();
          rt_kprintf("[ADCBattery] Battery Level %f, percent %d, charging %d\n",
                     voltage, (int)percentage, is_charging);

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
      if (ui_action != NONE)
      {
        if(ui_state == WELCOME_PAGE)
        {
          ui_board_frontlight_resume();   /* 唤醒：恢复休眠前的前光 */
          ui_drain_touch_queue(false);   /* 丢弃唤醒用的按下/抬起，避免下一轮重复命中 */
          ui_state = MAIN_PAGE;
          g_ui->markDirty();
          g_ui->requestFullRefresh();
          g_ui->tick();
          have_idle_state = false;
          last_user_interaction = rt_tick_get_millisecond();
          epd_font_ft_preheat_stop();
          board->sleep_filesystem();
          continue;
        }
        last_user_interaction = rt_tick_get_millisecond();

        if (ui_action == UI_TOUCH_EVENT)
        {
          ui_drain_touch_queue(true);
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
             rt_thread_t pan_init_thread = rt_thread_create("pan_init",
                                                           pan_init_thread_entry,
                                                           (void *)"EPD_Reader",
                                                           8192,
                                                           18,
                                                           20);

              if (pan_init_thread == RT_NULL)
              {
                toggle_result = -RT_ENOMEM;
              }
              else
              {
                g_pan_init_state = 1;
                rt_thread_startup(pan_init_thread);
                // 给 PAN 初始化线程一些缓冲时间，避免立即与其他线程发生长时间竞争
                rt_thread_mdelay(5);
              }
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
          if (!new_bluetooth_state)
          {
            g_bluetooth_connected = 0;
            last_bluetooth_connected = 0;
          }
        }

        bluetooth_pending_toggle = false;
        g_ui->markDirty();
      }

      g_ui->tick();
      if (ui_request_sleep)
      {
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
      // rt_mq_recv 超时（500ms 无按键）— 内置 SD 常开，不再停车
      // ============================================================
    }

    int current_bluetooth_connected = pan_service_is_bt_connected() ? 1 : 0;
    if (current_bluetooth_connected != last_bluetooth_connected)
    {
      g_bluetooth_connected = current_bluetooth_connected;
      g_ui->markDirty();
      g_ui->tick();
      last_bluetooth_connected = current_bluetooth_connected;
    }

    // 电池状态 + 刷屏（仅在电量百分比或充电状态变化时才刷新）
    if (battery) {
      int cur_percent = battery->get_percentage();
      bool cur_charging = battery->is_charging();
      if (cur_percent != last_battery_percent || cur_charging != last_battery_charging) {
        ulog_i("main", "Battery changed: %d%%->%d%%, charging=%d->%d",
               last_battery_percent, cur_percent,
               last_battery_charging, cur_charging);
        g_ui->markDirty();
        g_ui->tick();
        last_battery_percent = cur_percent;
        last_battery_charging = cur_charging;
      }
    }
    if (ui_request_redraw)
    {
      ui_request_redraw = 0;
      g_ui->markDirty();
      g_ui->tick();
    }
    /* 扫描忙时被推迟的刷屏在这里补交，主循环全程不被 EPD 扫描阻塞 */
    if (renderer)
    {
      renderer->poll_rescan();
    }
    // 空闲时才长延时；有消息时仅短让出，避免积压唤醒每条空转 50ms 造成滚雪球延迟
    rt_thread_mdelay(got_msg ? 2 : 50);
  }

  ulog_i("main", "Saving state");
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