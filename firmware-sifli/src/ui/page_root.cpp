#include "page_root.h"

#include "ui_covers.h"
#include "bookmarks.h"
#include "reading_stats.h"
#include "page_nand_cache.h"
#include "image_nand_cache.h"
#include "kk_ui.h"
#include "ui_choice_page.h"

#include <rtthread.h>
#include <rtdevice.h>
#include <time.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>
#include <dfs_posix.h>

#include "EpubList/EpubList.h"
#include "boards/battery/Battery.h"
#include "epub_screen.h"
#include "page_reader.h"
#include "reader_session.h"
#include "page_reading_settings.h"
#include "page_album.h"
#include "overlay_quick.h"
#include "ui_settings.h"
#include "ui_battery_log.h"
#include "ble_notify.h"
#include "ui_gpu.h"
#include "ui_power.h"
#include "ui_board.h"
#include "mem_section.h"
#include "book_progress.h"
#include "fs_guard.h"

extern "C" {
#include "pan.h"
#include "time_sync.h"
#include "bt_file.h"
#include "bt_history.h"
#include "web_upload.h"
#include "fs_job.h"
}
extern "C" void page_album_photo_cal_enable(int on);

extern EpubListState epub_list_state;
extern int g_last_read_index;
extern void apply_saved_progress(void);
extern void save_reading_progress(void);

extern bool bluetooth_ui_enabled;
extern volatile int g_bluetooth_connected;
extern "C" int book_epub_metadata_cached(const char *path, char *title, size_t title_cap,
                                         char *author, size_t author_cap);
extern "C" int book_epub_metadata(const char *path, char *title, size_t title_cap,
                                  char *author, size_t author_cap);
extern "C" int book_epub_metadata_cache_clear(const char *path);

namespace
{
const char *bluetooth_status_label()
{
  if (bluetooth_start_failed) return "启动失败";
  if (!bluetooth_ui_enabled) return "已关闭";
  if (!pan_service_is_ready()) return "正在启动";
  if (pan_service_is_pan_connected()) return "已联网";
  if (pan_service_is_bt_connected()) return "已连接手机";
  return "等待配对";
}

/* 右对齐数值，超宽时按 UTF-8 字符截断并补 …，避免长设备名压到左边标题。 */
void text_mid_right_fit(Renderer *r, int right_x, int cy, int max_w, const char *s,
                        int px, bool bold, uint8_t color)
{
  if (!s || !s[0]) return;
  if (Kk::text_width(r, s, px, bold) <= max_w)
  {
    Kk::text_mid_r(r, right_x, cy, s, px, bold, color);
    return;
  }
  char buf[160];
  int len = (int)strlen(s);
  if (len > (int)sizeof(buf) - 8) len = (int)sizeof(buf) - 8;
  while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;
  while (len > 0)
  {
    len--;
    while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;
    memcpy(buf, s, (size_t)len);
    buf[len] = 0;
    strncat(buf, "…", sizeof(buf) - (size_t)len - 1);
    if (Kk::text_width(r, buf, px, bold) <= max_w)
    {
      Kk::text_mid_r(r, right_x, cy, buf, px, bold, color);
      return;
    }
  }
  Kk::text_mid_r(r, right_x, cy, "…", px, bold, color);
}

/* 打开书籍前先立即刷一页“正在打开”提示：EPD 扫描在后台进行，用户点下去
 * 几十毫秒内就能看到反馈，不再对着旧页面干等几秒。 */
void show_opening_hint(UiApp &app, const char *title)
{
  Renderer *r = app.renderer();
  if (!r) return;
  for (int i = 0; i < 200 && r->flush_pending(); ++i)
  {
    r->poll_rescan();
    if (r->flush_pending()) rt_thread_mdelay(5);
  }
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::set_bw(true);
  r->clear_screen();
  Kk::text_c(r, Kk::W / 2, 418, "正在打开", 38, true, Kk::INK);
  if (title && title[0])
  {
    char shown[48];
    size_t n = strlen(title);
    if (n >= sizeof(shown)) n = sizeof(shown) - 1;
    while (n > 0 && ((unsigned char)title[n] & 0xC0) == 0x80) --n;
    memcpy(shown, title, n);
    shown[n] = 0;
    Kk::text_c(r, Kk::W / 2, 496, shown, 30, true, Kk::INK);
  }
  /* 小字用纯黑粗体，不用灰色细体：灰色小字刷到墨水屏上会发糊 */
  Kk::text_c(r, Kk::W / 2, 566, "请稍候…", 30, true, Kk::INK);
  /* Direct hint page: use the same white-field transition as other system pages. */
  app.invalidateLowerCache();
  ui_refresh_flush_direct(r, UI_REFRESH_WHITE_FULL);
}

  // 底栏 / 书库
  const int ID_NAV_BASE = 1;        // 1..3
  const int ID_LIB_VIEW = 10;
  const int ID_LIB_RESCAN = 11;
  const int ID_HOME_CONTINUE = 13;
  const int ID_LIB_FILTER = 14;   /* 14 全部 15 在读 16 未读 */
  const int ID_LIB_MANAGE = 17;
  const int ID_HOME_NOTIFY = 18;   /* 首页手机通知横幅 */
  const int ID_LIB_ROW_BASE = 20;
  const int ID_LIB_ROWS = 12;
  const int ID_LIB_PREV = 6000;
  const int ID_LIB_NEXT = 6001;
  const int ID_FILES_PREV = 6002;
  const int ID_FILES_NEXT = 6003;

  // 文件
  const int ID_FILES_BACK = 30;
  const int ID_FILES_BROWSE = 31;
  const int ID_FILES_ALBUM = 32;
  const int ID_FILES_USB = 33;
  const int ID_FILES_PAN = 34;
  const int ID_FILES_ROW_BASE = 40;
  const int ID_FILES_CAT_BASE = 60;   // 60..63

  // 设置
  const int ID_SET_ROW_BASE = 70;     // 设置首页的行
  const int ID_SET_BACK = 90;
  const int ID_SET_BT = 100;
  const int ID_SET_REFRESH = 120;
  const int ID_SET_LOCK_STYLE = 121;
  const int ID_SET_SLEEP = 122;
  const int ID_SET_PAN = 124;
  const int ID_SET_OFFICIAL = 125;
  const int ID_SET_LIGHT = 126;
  const int ID_SET_THEME = 127;
  const int ID_SET_EXP_GPU = 128;
  const int ID_SET_EXP_POWER = 129;
  const int ID_SET_EXP_HOLD = 132;
  const int ID_SET_EXP_RIPPLE = 133;
  const int ID_SET_EXP_WHITE = 134;
  const int ID_SET_EXP_PHOTOCAL = 136;
  const int ID_SET_COLD_MINUS = 140, ID_SET_COLD_PLUS = 141, ID_SET_COLD_BAR = 142;
  const int ID_SET_WARM_MINUS = 143, ID_SET_WARM_PLUS = 144, ID_SET_WARM_BAR = 145;
  const int ID_SET_BTFILE = 131;    // 蓝牙传文件
  const int ID_SET_WEBUP = 135;     // 无线传书
  const int ID_SET_BTDEV = 137;     // 蓝牙设备详情
  const int ID_SET_BTHIST = 138;    // 连接与传输记录
  const int ID_SET_BTFHIST = 139;   // 传输记录（文件传输页入口）
  const int ID_SET_OPEN_READING = 146;  // 显示与刷新 -> 阅读设置
  const int ID_SET_OPEN_SHELF = 147;    // 显示与刷新 -> 书架管理
  const int ID_SET_OPEN_XFER = 148;     // 蓝牙与联网 -> 文件传输
  const int ID_SET_OPEN_BATT = 149;     // 锁屏与电源 -> 电池
  const int ID_CHOICE_BG = 2600;
  const int ID_CHOICE_OPT_BASE = 2601;
  const int ID_CHOICE_CANCEL = 2604;   /* 选项最多 3 个（2601..2603），取消让到 2604 */

  // 日期与时间页
  const int ID_TIME_BACK = 2700;
  const int ID_TIME_AUTO = 2701;
  const int ID_TIME_TZ = 2702;
  const int ID_TIME_SYNC = 2703;
  const int ID_TIME_DATE = 2704;   // 打开日历选日期
  const int ID_TIME_TIME = 2705;   // 打开键盘选时间
  // 日期选择页（日历）
  const int ID_DP_BACK = 2800;
  const int ID_DP_PREV = 2801, ID_DP_NEXT = 2802;
  const int ID_DP_TITLE = 2803, ID_DP_TODAY = 2804;
  const int ID_DP_DAY_BASE = 2810;    // 0..41
  const int ID_DP_MONTH_BASE = 2860;  // 0..11
  const int ID_DP_YEAR_BASE = 2880;   // 0..15
  // 时间选择页（数字键盘）
  const int ID_TP_BACK = 2900;
  const int ID_TP_KEY_BASE = 2901;    // 0..9
  const int ID_TP_DEL = 2911, ID_TP_CLEAR = 2912, ID_TP_OK = 2913;
  // 时区选择页
  const int ID_TZ_BACK = 2750;
  const int ID_TZ_ROW_BASE = 2751;
  // 蓝牙传文件页
  const int ID_BTF_BACK = 2780;
  const int ID_BTF_TOGGLE = 2781;
  // 无线传书页
  const int ID_WEB_BACK = 2790;
  const int ID_WEB_TOGGLE = 2791;
  // 蓝牙设备详情页
  const int ID_BTDEV_BACK = 5000;
  const int ID_BTDEV_DISCONNECT = 5001;
  const int ID_BTDEV_SCAN = 5002;
  const int ID_BTDEV_TAB_BASE = 5003;        // 5003..5004：已配对 / 附近设备
  const int ID_BTDEV_SCAN_PREV = 5005;
  const int ID_BTDEV_SCAN_NEXT = 5006;
  const int ID_BTDEV_SCAN_ROW_BASE = 5010;   // 0..4
  const int ID_BTDEV_BOND_ROW_BASE = 5020;   // 0..3
  // 蓝牙记录页
  const int ID_BTHIST_BACK = 5030;
  const int ID_BTHIST_TAB_BASE = 5031;       // 5031..5032：连接记录 / 传输记录
  const int ID_BTHIST_PREV = 5033;
  const int ID_BTHIST_NEXT = 5034;
  const int ID_BTHIST_ROW_BASE = 5040;       // 0..6
  /* 设置页前光滑条：给右侧百分比留出位置（与 670 宽的设置行对齐） */
  const int LIGHT_BAR_X = 180, LIGHT_BAR_W = 420;   /* 与 draw() 中的 SU_BAR_X/W 一致 */
  /* 列表 / 设置行统一几何：宽度 670，左右留白 44，行高 92，箭头 28。 */
  const int LX = Kk::LIST_MARGIN;          // 44
  const int LW = Kk::LIST_W;               // 670
  const int LR = Kk::LIST_RIGHT;           // 714
  const int LROW = Kk::LIST_ROW_H;         // 92
  const int LCH = Kk::CHEVRON_SIZE;        // 28
  const int LTX = LX + 40;                 // 84：行内文字左边
  const int LRV = LR - 40;                 // 674：右侧数值右边
  const int LRC = LR - 38;                 // 676：行尾箭头中心
  const int LRV_CH = LR - 68;              // 646：有箭头时的数值右边

  // 书库管理
  const int ID_MG_BACK = 200;
  const int ID_MG_SELECT_ALL = 201;
  const int ID_MG_ROW_BASE = 210;
  const int ID_MG_ROWS = 7;
  const int ID_MG_CLEAR = 220;
  const int ID_MG_RESCAN = 221;
  const int ID_MG_PATH = 222;
  const int ID_MG_DELETE = 223;
  const int ID_MG_PREV = 224;
  const int ID_MG_NEXT = 225;

  /* 刷新模式三态：设置行显示的文案和弹窗里的选项共用这一张表，
   * 行上看到的状态一定能在弹窗里选到。官方只切官方波形开关，全刷周期保持原值。 */
  struct RefreshModeItem { const char *name; int period; bool official; };
  const RefreshModeItem kRefreshModes[] = {
      {"极速黑白", -1, false},
      {"灰阶", 40, false},
      {"官方", 0, true}};
  const int kRefreshModeCount = (int)(sizeof(kRefreshModes) / sizeof(kRefreshModes[0]));

  const UiChoiceOption kRefreshChoiceOptions[] = {
      {"极速黑白", "最快。先刷成纯黑白，文字边缘更硬"},
      {"灰阶", "推荐。一次刷出完整灰阶，文字边缘细致"},
      {"官方", "最稳。所有刷新都用原厂波形，显示异常时选用"}};

  const UiChoiceOption kLockChoiceOptions[] = {
      {"阅读票根", nullptr},
      {"书封", nullptr},
      {"书架拼贴", nullptr},
      {"纯色", nullptr}};

  const int kSleepChoiceValues[] = {1, 2, 5, 15, 0};
  const UiChoiceOption kSleepChoiceOptions[] = {
      {"1 分钟", nullptr},
      {"2 分钟", nullptr},
      {"5 分钟", nullptr},
      {"15 分钟", nullptr},
      {"永不息屏", nullptr}};

  void apply_refresh_choice(int pick)
  {
    if (pick < 0 || pick >= kRefreshModeCount) return;
    const RefreshModeItem &mode = kRefreshModes[pick];
    ui_settings().official_refresh = mode.official ? 1 : 0;
    ui_board_epd_set_official_only(ui_settings().official_refresh);
    if (!mode.official && screen_get_full_refresh_period() != mode.period)
    {
      screen_set_full_refresh_period(mode.period);
      ui_board_epd_set_full_refresh_period(mode.period);
    }
    ui_settings_save_deferred();
  }

  void apply_lock_choice(int pick)
  {
    if (pick < 0 || pick > 3) return;
    ui_settings().lock_style = pick;
    ui_settings_save_deferred();
  }

  const UiChoiceOption kCpuChoiceOptions[] = {
      {"全速 240 MHz", "最快，最耗电"},
      {"均衡 144 MHz", "日常够用，省一些电"},
      {"省电 48 MHz", "明显省电，界面和翻页会变慢"},
      {"自动", "有操作时全速，空闲时降到 48 MHz"}};

  void apply_cpu_choice(int pick)
  {
    if (pick < 0 || pick > 3) return;
    ui_settings().cpu_freq = pick;
    ui_power_set_freq(pick);
    ui_settings().exp_power = (pick == 3) ? 1 : 0;   /* 自动档就是原来的省电模式 */
    ui_settings_save_deferred();
  }

  int sleep_choice_index(void)
  {
    const int current = screen_get_timeout_shutdown_minutes();
    for (int i = 0; i < (int)(sizeof(kSleepChoiceValues) / sizeof(kSleepChoiceValues[0])); ++i)
      if (kSleepChoiceValues[i] == current) return i;
    return 0;
  }

  void apply_sleep_choice(int pick)
  {
    const int count = (int)(sizeof(kSleepChoiceValues) / sizeof(kSleepChoiceValues[0]));
    if (pick < 0 || pick >= count) return;
    ui_settings().timeout_min = kSleepChoiceValues[pick];
    screen_init(kSleepChoiceValues[pick]);
    ui_settings_save_deferred();
  }

  int refresh_mode_index(void)
  {
    if (ui_settings().official_refresh) return 2;
    return screen_get_full_refresh_period() < 0 ? 0 : 1;
  }

  const char *refresh_mode_text(void)
  {
    return kRefreshModes[refresh_mode_index()].name;
  }

  const char *sleep_text(int minutes)
  {
    static char buf[32];
    if (minutes <= 0) rt_snprintf(buf, sizeof(buf), "永不息屏");
    else if (minutes < 60) rt_snprintf(buf, sizeof(buf), "%d 分钟", minutes);
    else rt_snprintf(buf, sizeof(buf), "%d 小时", minutes / 60);
    return buf;
  }

  void shelf_cycle_path();
  void draw_cover_initial(Renderer *r, int cx, int cy, int cover_w, int cover_h, int lh,
                          const char *title);

  /* 全书进度千分比：由阅读会话按内容位置算出，大章节分段后页码不再代表进度。 */
  int book_pct(const EpubListItem &it)
  {
    return it.progress_permille > 1000 ? 1000 : (int)it.progress_permille;
  }

  /* 进度文本：不足 10% 保留一位小数（0.8%），其余取整。 */
  const char *book_pct_text(const EpubListItem &it, char *buf, int size)
  {
    book_progress_format(buf, size, book_pct(it));
    return buf;
  }

  /* 位置标签：只有一章的书不写「第 1 章」，直接写「全书」。 */
  const char *book_place_text(const EpubListItem &it, char *buf, int size)
  {
    if (it.total_sections == 1) rt_snprintf(buf, (size_t)size, "全书");
    else rt_snprintf(buf, (size_t)size, "第 %d 章", it.current_section + 1);
    return buf;
  }

  const char *book_title(const EpubListItem &it)
  {
    if (it.title[0]) return it.title;
    const char *slash = strrchr(it.path, '/');
    return slash ? slash + 1 : it.path;
  }

  /* “全部书籍”标签与书架面板连成一体：逐行扫描填充合并后的轮廓，
   * 圆角统一 8px（与书架面板一致）、左右斜边 80°、左侧内凹 R8 切入面板顶边、右侧经 R160 大圆弧顺滑收进面板，
   * 底部与面板同色无缝衔接，无凸角、无缝隙。 */
  void draw_all_tag_merged(Renderer *r)
  {
    /* 纯黑白主题：无底色，老式文件夹标签形状——左边 80° 斜边、顶部圆角、
     * 底部与书架面板连通并做内凹圆角，右下直角融入面板右边框。 */
    if (Kk::themeBw())
    {
      const float s = 0.176327f;                    /* tan(10°) = 80° 斜边 */
      const float c10 = 0.984808f, s10 = 0.173648f;
      const int top = 76, bottom = 144, xBottom = 530, xRightEdge = 726, rad = 16;
      const float cyArc = (float)(top + rad);        /* 92 */
      const float xTopLine = (float)xBottom + (float)(bottom - top) * s;   /* ~542 */
      const float cxTL = xTopLine + (float)rad * (1.0f / c10 - s);         /* ~555.4 */
      const float cxTR = (float)(xRightEdge - rad);                        /* 710 */
      const float tangTx = cxTL - (float)rad * c10;
      const float tangTy = cyArc - (float)rad * s10;
      const float fr = 12.0f;
      const float cxF = (float)xBottom + fr * (s - 1.0f / c10);            /* ~519.9 */
      const float cyF = (float)bottom - fr;                                /* 132 */
      const float tangBx = cxF + fr * c10;
      const float tangBy = cyF + fr * s10;

      /* 1) 白色填充标签内部（带顶部圆角）+ 擦掉标签范围内的书架顶边 */
      for (int y = top; y < bottom; y++)
      {
        float l;
        if ((float)y < tangTy)
          l = cxTL - sqrtf((float)rad * rad - ((float)y - cyArc) * ((float)y - cyArc));
        else
          l = (float)xBottom + s * (float)(bottom - y);
        float rr;
        if ((float)y < cyArc)
          rr = cxTR + sqrtf((float)rad * rad - ((float)y - cyArc) * ((float)y - cyArc));
        else
          rr = (float)xRightEdge;
        int ix0 = (int)floorf(l + 0.5f);
        int ix1 = (int)floorf(rr + 0.5f);
        if (ix1 >= ix0) r->fill_rect(ix0, y, ix1 - ix0 + 1, 1, Kk::PAPER);
      }
      const int erase_x = (int)floorf(cxF) - 1;
      r->fill_rect(erase_x, bottom, xRightEdge - erase_x, rad + 4, Kk::PAPER);

      /* 2) 顶部横边 */
      const int top_x0 = (int)floorf(cxTL + 0.5f);
      const int top_x1 = (int)floorf(cxTR + 0.5f);
      r->fill_rect(top_x0, top, top_x1 - top_x0 + 1, 2, Kk::INK);

      /* 3) 顶部左圆角（内侧 2px 环带） */
      for (int py = top - 1; py <= (int)cyArc; py++)
      {
        for (int px = (int)floorf(tangTx) - 2; px <= (int)floorf(cxTL) + 1; px++)
        {
          const float dx = (float)(px + 0.5f) - cxTL;
          const float dy = (float)(py + 0.5f) - cyArc;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= (float)(rad - 2) && d <= (float)rad && ang >= -175.0f && ang <= -85.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      /* 4) 顶部右圆角 */
      for (int py = top - 1; py <= (int)cyArc + 1; py++)
      {
        for (int px = (int)cxTR - 1; px <= xRightEdge + 1; px++)
        {
          const float dx = (float)(px + 0.5f) - cxTR;
          const float dy = (float)(py + 0.5f) - cyArc;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= (float)(rad - 2) && d <= (float)rad && ang >= -90.0f && ang <= 5.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      /* 5) 左侧 80° 斜边（2px，朝标签内部） */
      for (int y = (int)ceilf(tangTy); y <= (int)floorf(tangBy); y++)
      {
        const float xOuter = (float)xBottom + s * (float)(bottom - y);
        r->fill_rect((int)floorf(xOuter + 0.5f), y, 2, 1, Kk::INK);
      }
      /* 6) 左上内凹圆角（R12，朝里收进，环带半径 12..14） */
      for (int py = (int)floorf(cyF); py <= bottom + 2; py++)
      {
        for (int px = (int)floorf(cxF) - 3; px <= (int)floorf(tangBx) + 2; px++)
        {
          const float dx = (float)(px + 0.5f) - cxF;
          const float dy = (float)(py + 0.5f) - cyF;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= fr && d <= fr + 2.0f && ang >= 5.0f && ang <= 100.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      /* 7) 右侧竖边接回书架面板右边框 */
      r->fill_rect(xRightEdge - 2, (int)cyArc, 2, (bottom - (int)cyArc) + rad + 4, Kk::INK);

      /* 8) 内套层：内缩 7px 的闭合圆角描边，底边紧贴书架外框顶边 */
      const float igap = 7.0f;
      const float ir = (float)rad - igap;             /* 9 */
      const float itop = (float)top + igap;           /* 83 */
      const float iright = (float)xRightEdge - igap;  /* 719 */
      const float icy = (float)cyArc;                 /* 92 */
      const float ibcy = (float)bottom - ir;          /* 135 */
      const float innerDot = c10 * (float)xBottom + s10 * (float)bottom + igap;
      const float icxTR = iright - ir;                /* 710 */
      const float icxBL = (innerDot + ir - s10 * ibcy) / c10;
      const float itangLx = cxTL - ir * c10;
      const float itangLy = icy - ir * s10;
      const float itangBx = icxBL - ir * c10;
      const float itangBy = ibcy + ir * s10;
      /* 顶部横边 */
      const int itx0 = (int)floorf(cxTL + 0.5f);
      const int itx1 = (int)floorf(icxTR + 0.5f);
      r->fill_rect(itx0, (int)floorf(itop + 0.5f), itx1 - itx0 + 1, 2, Kk::INK);
      /* 左上圆角 */
      for (int py = (int)floorf(itop) - 1; py <= (int)icy; py++)
      {
        for (int px = (int)floorf(itangLx) - 2; px <= (int)floorf(cxTL) + 1; px++)
        {
          const float dx = (float)(px + 0.5f) - cxTL;
          const float dy = (float)(py + 0.5f) - icy;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= ir - 2.0f && d <= ir && ang >= -175.0f && ang <= -85.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      /* 右上圆角 */
      for (int py = (int)floorf(itop) - 1; py <= (int)icy + 1; py++)
      {
        for (int px = (int)icxTR - 1; px <= (int)floorf(iright) + 1; px++)
        {
          const float dx = (float)(px + 0.5f) - icxTR;
          const float dy = (float)(py + 0.5f) - icy;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= ir - 2.0f && d <= ir && ang >= -90.0f && ang <= 5.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      /* 左侧 80° 斜边内套层 */
      for (int y = (int)ceilf(itangLy); y <= (int)floorf(itangBy); y++)
      {
        const float xInner = (innerDot - s10 * (float)y) / c10;
        r->fill_rect((int)floorf(xInner + 0.5f), y, 2, 1, Kk::INK);
      }
      /* 右侧竖边内套层 */
      r->fill_rect((int)floorf(iright + 0.5f) - 2, (int)floorf(icy + 0.5f),
                   2, (int)floorf(ibcy + 0.5f) - (int)floorf(icy + 0.5f) + 1, Kk::INK);
      /* 右下圆角 */
      for (int py = (int)floorf(ibcy) - 1; py <= (int)floorf(ibcy + ir) + 2; py++)
      {
        for (int px = (int)icxTR - 1; px <= (int)floorf(iright) + 1; px++)
        {
          const float dx = (float)(px + 0.5f) - icxTR;
          const float dy = (float)(py + 0.5f) - ibcy;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= ir - 2.0f && d <= ir && ang >= -5.0f && ang <= 95.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      /* 底部横边：紧贴书架外框顶边 */
      const int ibx0 = (int)floorf(icxBL + 0.5f);
      r->fill_rect(ibx0, (int)floorf(ibcy + ir - 2.0f + 0.5f), itx1 - ibx0 + 1, 2, Kk::INK);
      /* 左下圆角 */
      for (int py = (int)floorf(ibcy) - 1; py <= (int)floorf(ibcy + ir) + 2; py++)
      {
        for (int px = (int)floorf(itangBx) - 2; px <= (int)floorf(icxBL) + 1; px++)
        {
          const float dx = (float)(px + 0.5f) - icxBL;
          const float dy = (float)(py + 0.5f) - ibcy;
          const float d = sqrtf(dx * dx + dy * dy);
          const float ang = atan2f(dy, dx) * 57.29578f;
          if (d >= ir - 2.0f && d <= ir && ang >= 85.0f && ang <= 195.0f)
            r->fill_rect(px, py, 1, 1, Kk::INK);
        }
      }
      return;
    }
    const uint8_t tag_bg = Kk::G_CARD;
    const int cx = 628, top = 84, jt = 144, bh = 98;
    const float slope = 0.176327f;
    const float th = bh - (jt - top) * slope;            /* 87.42 */
    const float topLx = cx - th, topRx = cx + th;        /* 540.58 / 715.42 */
    const float cLx = topLx + 8.0f * 0.8391f;            /* 左侧顶部圆角圆心 R8 */
    const float cRx = topRx - 8.0f * 0.8391f;            /* 右侧顶部圆角圆心 R8 */
    const float fLx = (cx - bh) - 8.0f * 0.8391f;        /* 左侧衔接内凹 R8 */
    for (int y = top; y <= 152; y++)
    {
      float l, rr;
      if (y < jt)
      {
        if (y <= 90) l = cLx - sqrtf(64.0f - (float)(y - 92) * (y - 92));
        else if (y <= 136) l = topLx - (float)(y - top) * slope;
        else l = fLx + sqrtf(64.0f - (float)(y - 136) * (y - 136));
        if (y <= 91) rr = cRx + sqrtf(64.0f - (float)(y - 92) * (y - 92));
        else if (y <= 130) rr = topRx + (float)(y - top) * slope;
        else rr = 566.0f + sqrtf(25600.0f - (float)(y - 158) * (y - 158));
      }
      else
      {
        l = 530.0f;
        rr = 566.0f + sqrtf(25600.0f - (float)(y - 158) * (y - 158));
      }
      int x0 = (int)floorf(l + 0.5f);
      int x1 = (int)floorf(rr + 0.5f);
      if (x0 < 32) x0 = 32;
      if (x1 > 725) x1 = 725;
      if (x1 >= x0) r->fill_rect(x0, y, x1 - x0 + 1, 1, tag_bg);
    }
  }

  void draw_cover(Renderer *r, int index, const EpubListItem &it, int x, int y, int w, int h)
  {
    ui_cover_prefetch(index);
    if (!ui_cover_blit_cover_cached(r, index, x, y, w, h))
      ui_cover_draw_generated(r, x, y, w, h, book_title(it), it.path);
    ui_cover_round_corners(r, x, y, w, h, 5, Kk::G_CARD);
  }

  void draw_title_fit_c(Renderer *r, int cx, int y, int max_w, const char *title, int px,
                        bool bold, uint8_t color)
  {
    if (Kk::text_width(r, title, px, bold) <= max_w)
    {
      Kk::text_c(r, cx, y, title, px, bold, color);
      return;
    }
    char buf[96];
    int n = 0;
    while (title[n] && n < (int)sizeof(buf) - 4)
    {
      unsigned char c = (unsigned char)title[n];
      int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
      memcpy(buf + n, title + n, len);
      n += len;
      buf[n] = 0;
      if (Kk::text_width(r, buf, px, bold) + Kk::text_width(r, "…", px, bold) > max_w) { n -= len; break; }
    }
    buf[n] = 0;
    strncat(buf, "…", sizeof(buf) - strlen(buf) - 1);
    Kk::text_c(r, cx, y, buf, px, bold, color);
  }

  void draw_cover_tag(Renderer *r, int x, int y, int w, int h, int pct)
  {
    char buf[12];
    rt_snprintf(buf, sizeof(buf), "%d%%", pct);
    const int tw = Kk::text_width(r, buf, 20, true) + 12;
    const int th = 30;
    const int tx = x + w - 6 - tw, ty = y + h - 6 - th;
    Kk::fill(r, tx, ty, tw, th, 8, Kk::PAPER);
    ui_round_stroke(r, tx, ty, tw, th, 8, 1, Kk::themeBw() ? Kk::INK : Kk::G_TAB_RULE);
    Kk::text_c(r, tx + tw / 2, ty - 1, buf, 20, true, Kk::INK);
  }

  // ---------------------------------------------------------------------------
  // 分组列表：顶/底发丝线 + 行间发丝线，无卡片外框。
  // 墨水屏上粗描边会在局刷后留一圈残影，层次交给留白与字重。
  // ---------------------------------------------------------------------------
  struct Row
  {
    Kk::Icon ic;
    const char *label;
    const char *value;   // 右侧数值（可为空）
    bool toggle;         // 右侧是开关
    bool on;
    bool chevron;        // 右侧是箭头
    int id;              // 0 = 不可点
  };

  /* 无框分组列表（Apple inset grouped 的墨水屏版）：
   * 不再画整圈黑描边，行首用无底板细线图标，靠留白 + 发丝分隔线分组。 */
  void draw_group(Renderer *r, int y, const Row *rows, int n, bool icons = true)
  {
    (void)icons;
    const int M = Kk::MARGIN, CW = Kk::CONTENT_W;
    const int rh = 84;
    Kk::panel(r, M, y, CW, rh * n, 30, Kk::G_CARD);
    for (int i = 0; i < n; i++)
    {
      const Row &row = rows[i];
      const int ry = y + i * rh;
      const int cy = ry + rh / 2;
      const int lx = M + 40;
      int right = M + CW - 40;
      if (row.toggle)
      {
        Kk::toggle(r, right, cy, row.on);
        right -= 84;
      }
      else
      {
        if (row.chevron)
        {
          Kk::icon(r, Kk::IC_CHEVRON_R, LX + LW - 38, cy, LCH, Kk::INK);
          right -= 30;
        }
        if (row.value && row.value[0])
        {
          Kk::text_mid_r(r, right, cy, row.value, 22, false, Kk::G_MUTE);
          right -= Kk::text_width(r, row.value, 22, false) + 16;
        }
      }
      Kk::text_mid_fit(r, lx, cy, right - lx > 80 ? right - lx : 80, row.label, 22, true, Kk::INK);
      if (i < n - 1) Kk::rule_full(r, M, ry + rh - 1, CW, Kk::G_RULE);
      if (row.id) g_ui_controls.add(M, ry, CW, rh, row.id, UI_CTL_TAP);
    }
  }

  // 分组之间的固定节奏
  const int GROUP_HEAD_GAP = 32;
  const int GROUP_TAIL_GAP = 32;

  // Root tabs use the paper concept's inset rules and unboxed navigation.
  const int ROOT_M = 40;
  const int M = Kk::MARGIN;      /* 页面左右边距 32 */
  const int CW = Kk::CONTENT_W;  /* 内容宽度 694 */
  /* 文件页与设置页共用卡片边界。卡片到导航栏的间距等于导航栏到屏幕底边的间距。 */
  const int PAGE_CARD_Y = 170;
  const int PAGE_CARD_BOTTOM = Kk::TAB_Y - (Kk::H - (Kk::TAB_Y + Kk::TAB_H));
  const int ROOT_W = Kk::W - ROOT_M * 2;

  void root_rule(Renderer *r, int y, int inset = 0)
  {
    Kk::rule_full(r, ROOT_M + inset, y, ROOT_W - inset, Kk::G_RULE);
  }

  /* ---- 设计稿组件：卡片内的行、胶囊标签、细进度条、封面 ---- */
  void hair_rule(Renderer *r, int x, int y, int w)
  {
    r->fill_rect(x, y, w, 2, Kk::themeBw() ? Kk::INK : Kk::G_TRACK_LT);
  }

  /* 白色圆角卡片，里面是 n 行等高的设置行 */
  void rows_card(Renderer *r, int y, int n, int rh = 92, int height = 0)
  {
    Kk::panel(r, LX, y, LW, height > 0 ? height : rh * n, 30, Kk::G_CARD);
    for (int i = 1; i < n; i++) hair_rule(r, LX + 28, y + i * rh, LW - 56);
  }

  /* 设置行：左侧（可带图标）24 号粗体标题，右侧 18 号数值和进入箭头 */
  void value_row(Renderer *r, int y, int rh, const char *label, const char *value, Kk::Icon ic, int id)
  {
    const int cy = y + rh / 2;
    int tx = LX + 28;
    if (ic != Kk::IC_HOME)
    {
      Kk::icon(r, ic, LX + 44, cy, 28, Kk::INK);
      tx = LX + 72;
    }
    /* 数值右边界让开右侧箭头；标题按数值实际宽度收窄，长数值不会压到标题上。
     * 标题、数值、图标、箭头全部落在同一条中心线上。 */
    const int value_right = LX + LW - 58;
    int label_max = 420;
    if (value && value[0])
    {
      Kk::text_mid_r(r, value_right, cy, value, 18, false, Kk::INK);
      label_max = value_right - Kk::text_width(r, value, 18, false) - 16 - tx;
    }
    if (label_max < 120) label_max = 120;
    Kk::text_mid_fit(r, tx, cy, label_max, label, 24, true, Kk::INK);
    Kk::icon(r, Kk::IC_CHEVRON_R, LX + LW - 38, cy, LCH, Kk::INK);
    g_ui_controls.add(LX, y, LW, rh, id, UI_CTL_TAP);
  }

  /* 胶囊标签：选中黑底白字，未选中白底黑字 */
  void chip(Renderer *r, int x, int y, int w, int h, const char *text, bool on, int id)
  {
    Kk::fill(r, x, y, w, h, h / 2, on ? Kk::INK : Kk::PAPER);
    if (on) Kk::text_mid_crisp_c(r, x + w / 2, y + h / 2, text, 19, true, Kk::PAPER);
    else Kk::text_mid_c(r, x + w / 2, y + h / 2, text, 19, true, Kk::INK);
    if (id) g_ui_controls.add(x, y, w, h, id, UI_CTL_TAP);
  }

  /* 10 像素高的进度条：浅灰凹槽 + 黑色填充 */
  void thin_bar(Renderer *r, int x, int y, int w, int pct, int h = 10)
  {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    ui_round_fill(r, x, y, w, h, h / 2, Kk::themeBw() ? Kk::PAPER : Kk::G_TRACK_LT);
    if (Kk::themeBw()) ui_round_stroke_ring(r, x, y, w, h, h / 2, 1, Kk::INK);
    int fw = w * pct / 100;
    if (fw > 0) ui_round_fill(r, x, y, fw < h ? h : fw, h, h / 2, Kk::INK);
  }

  /* 封面：8 像素圆角 + 1 像素黑描边 */
  void draw_cover_new(Renderer *r, int index, const EpubListItem &it, int x, int y, int w, int h)
  {
    ui_cover_prefetch(index);
    if (!ui_cover_blit_cover_cached(r, index, x, y, w, h))
      ui_cover_draw_generated(r, x, y, w, h, book_title(it), it.path);
    ui_cover_round_corners(r, x, y, w, h, 8, Kk::pageBg());
  }

  bool book_started(const EpubListItem &b);

  /* 书架进度标签：左边圆角、右边直边的小型白底黑字标签。
   * 尺寸固定 44×20（宽度统一），上沿在封面里 8 像素（上面露出一条封面），
   * 右边超出封面 6 像素；数字用真实 14 号（界面文字有 22 号下限，走 text_raw_mid_c 才真的小）。 */
  void draw_progress_bookmark(Renderer *r, const EpubListItem &it, int cover_x, int cover_y,
                              int cover_w)
  {
    if (!book_started(it)) return;
    char pct[16];
    book_pct_text(it, pct, sizeof(pct));
    const int bw = 44, bh = 20, radius = bh / 2;
    const int bx = cover_x + cover_w + 6 - bw, by = cover_y + 8;
    r->fill_circle(bx + radius, by + radius, radius, 0);
    r->fill_rect(bx + radius, by, bw - radius, bh, 0);
    r->fill_circle(bx + radius, by + radius, radius - 1, 255);
    r->fill_rect(bx + radius, by + 1, bw - radius - 1, bh - 2, 255);
    Kk::text_raw_mid_c(r, bx + bw / 2, by + bh / 2, pct, 14, true, Kk::INK);
  }

  bool book_started(const EpubListItem &b)
  {
    return b.current_section > 0 || b.current_page > 0 || b.progress_permille > 0;
  }

  void root_title(Renderer *r, const char *title)
  {
    Kk::text(r, ROOT_M, 56, title, 40, true, Kk::INK);   /* same title size and line as the other top pages */
  }

  void root_progress(Renderer *r, int x, int y, int w, int pct)
  {
    Kk::progress_bar(r, x, y, w, pct, 16);
  }
}
// ===========================================================================
// 书库管理：选择书籍 / 清理进度 / 重新扫描 / 切换扫描目录
// ===========================================================================
static bool s_shelf_ignore_clear_pending = false;
static void shelf_ignore_clear(void) { s_shelf_ignore_clear_pending = true; }

class ShelfManagePage : public UiPage
{
public:
  const char *name() const override { return "shelf-manage"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }
  /* Returning to the home page used to start with a full GC16 refresh, which left the text
   * smeared until the next polish. A single differential refresh shows it crisp at once. */
  void enter(UiApp &app) override { app.requestGl16(); }
  void draw(UiApp &app, Renderer *renderer) override;
  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override;
  UiEventResult onInput(UiApp &app, const UiInput &input) override;

private:
  bool m_sel[64] = {0};
  int m_count = 0;
  int m_page = 0;
  /* 危险操作的两步确认：第一次点只改按钮文案，4 秒内再点一次才真的执行 */
  int m_confirm_id = 0;
  rt_tick_t m_confirm_at = 0;
};

void ShelfManagePage::draw(UiApp &app, Renderer *renderer)
{
  (void)app;
  Renderer *r = renderer;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::page_background(r);
  ui_gray_begin();
  m_count = epub_list_state.num_epubs;
  if (m_count > 64) m_count = 64;

  Kk::nav_bar(r, "管理书库", ID_MG_BACK);
  const int pages = (m_count + ID_MG_ROWS - 1) / ID_MG_ROWS;
  if (m_page >= pages) m_page = pages - 1;
  if (m_page < 0) m_page = 0;
  bool all = m_count > 0;
  for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
  Kk::text_mid_r(r, LR, 90, all ? "取消全选" : "全选", 20, true, Kk::INK);
  g_ui_controls.add(LR - 160, 40, 160, 56, ID_MG_SELECT_ALL, UI_CTL_TAP);

  /* 扫描目录 */
  Kk::panel(r, LX, 168, LW, LROW, 30, Kk::G_CARD);
  Kk::text_mid(r, LTX, 168 + 35, "扫描目录", 22, true, Kk::INK);
  text_mid_right_fit(r, LRV_CH, 168 + 35, 380, ui_settings().shelf_path, 22, false, Kk::G_MUTE);
  Kk::icon(r, Kk::IC_CHEVRON_R, LRC, 168 + 35, LCH, Kk::INK);
  g_ui_controls.add(LX, 168, LW, LROW, ID_MG_PATH, UI_CTL_TAP);

  if (m_count == 0)
  {
    Kk::text_c(r, Kk::W / 2, 390, "书库是空的", 28, true, Kk::INK);
    Kk::text_c(r, Kk::W / 2, 440, "把 EPUB 放到存储卡后重新扫描", 20, false, Kk::G_MUTE);
  }

  const int LY = 256, rh = Kk::LIST_ROW_H;
  const int shown = m_count - m_page * ID_MG_ROWS;
  const int n = shown < 0 ? 0 : (shown < ID_MG_ROWS ? shown : ID_MG_ROWS);
  if (n > 0)
  {
    Kk::panel(r, LX, LY, LW, rh * n, 30, Kk::G_CARD);
    for (int i = 0; i < n; i++)
    {
      const int idx = m_page * ID_MG_ROWS + i;
      if (idx >= m_count) break;
      const EpubListItem &it = epub_list_state.epub_list[idx];
      const int ry = LY + i * rh, cy = ry + rh / 2;
      if (m_sel[idx])
      {
        Kk::fill(r, LX + 20, cy - 15, 30, 30, 8, Kk::G_ACCENT);
        Kk::icon(r, Kk::IC_CHECK, LX + 35, cy, 18, Kk::PAPER);
      }
      else
      {
        Kk::fill(r, LX + 20, cy - 15, 30, 30, 8, Kk::PAPER);
        ui_round_stroke(r, LX + 20, cy - 15, 30, 30, 8, 2, Kk::INK);
      }
      Kk::text_mid_fit(r, LX + 64, cy - 13, 560, it.title, 22, true, Kk::INK);
      char sub[48];
      char place[24], pct[24];
      rt_snprintf(sub, sizeof(sub), "%s · 已读 %s", book_place_text(it, place, sizeof(place)),
                  book_pct_text(it, pct, sizeof(pct)));
      Kk::text_mid(r, LX + 64, cy + 15, sub, 20, false, Kk::G_SUB);
      if (i < n - 1) Kk::rule_full(r, LX, ry + rh - 1, LW, Kk::G_RULE);
      g_ui_controls.add(LX, ry, LW, rh, ID_MG_ROW_BASE + i, UI_CTL_TAP);
    }
  }
  /* 上下翻页：按钮点击翻页，同时保留上下滑动。 */
  if (pages > 1)
  {
    const int PY = 766, PH = 56;
    Kk::button(r, LX, PY, 220, PH, "上一页", false);
    Kk::button(r, LR - 220, PY, 220, PH, "下一页", false);
    char pg[24];
    rt_snprintf(pg, sizeof(pg), "第 %d / %d 页", m_page + 1, pages);
    Kk::text_mid_c(r, Kk::W / 2, PY + PH / 2, pg, 22, false, Kk::G_MUTE);
    if (m_page > 0) g_ui_controls.add(LX, PY, 220, PH, ID_MG_PREV, UI_CTL_TAP);
    if (m_page + 1 < pages) g_ui_controls.add(LR - 220, PY, 220, PH, ID_MG_NEXT, UI_CTL_TAP);
  }

  /* 底部操作：清理进度 / 删除所选 / 重新扫描 */
  const int BH = 64, BY = 892;
  const bool confirm_clear = m_confirm_id == ID_MG_CLEAR &&
                             rt_tick_get_millisecond() - m_confirm_at < 4000;
  const bool confirm_del = m_confirm_id == ID_MG_DELETE &&
                           rt_tick_get_millisecond() - m_confirm_at < 4000;
  Kk::button(r, LX, BY, 210, BH, confirm_clear ? "再点一次确认" : "清理进度", confirm_clear);
  Kk::button(r, LX + 230, BY, 210, BH, confirm_del ? "再点一次确认" : "删除所选", true);
  Kk::button(r, LX + 460, BY, 210, BH, "重新扫描", false);
  g_ui_controls.add(LX, BY, 210, BH, ID_MG_CLEAR, UI_CTL_TAP);
  g_ui_controls.add(LX + 230, BY, 210, BH, ID_MG_DELETE, UI_CTL_TAP);
  g_ui_controls.add(LX + 460, BY, 210, BH, ID_MG_RESCAN, UI_CTL_TAP);
  ui_gray_end();
}

UiEventResult ShelfManagePage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)x; (void)y;
  if (id == ID_MG_BACK)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_SELECT_ALL)
  {
    bool all = m_count > 0;
    for (int i = 0; i < m_count; i++) if (!m_sel[i]) all = false;
    for (int i = 0; i < m_count; i++) m_sel[i] = !all;
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id >= ID_MG_ROW_BASE && id < ID_MG_ROW_BASE + ID_MG_ROWS)
  {
    int i = m_page * ID_MG_ROWS + (id - ID_MG_ROW_BASE);
    if (i < m_count) m_sel[i] = !m_sel[i];
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_CLEAR)
  {
    /* 清理进度不可撤销：第一次点只提示，4 秒内再点一次才执行 */
    if (!(m_confirm_id == ID_MG_CLEAR && rt_tick_get_millisecond() - m_confirm_at < 4000))
    {
      m_confirm_id = ID_MG_CLEAR;
      m_confirm_at = rt_tick_get_millisecond();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    m_confirm_id = 0;
    for (int i = 0; i < m_count; i++)
    {
      if (!m_sel[i]) continue;
      EpubListItem &it = epub_list_state.epub_list[i];
      it.current_section = 0;
      it.current_page = 0;
      it.pages_in_current_section = 0;
      it.current_offset = 0;
      it.progress_permille = 0;
      it.total_sections = 0;
      m_sel[i] = false;
    }
    save_reading_progress();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_DELETE)
  {
    /* 删除书籍不可恢复：第一次点只提示，4 秒内再点一次才执行 */
    if (!(m_confirm_id == ID_MG_DELETE && rt_tick_get_millisecond() - m_confirm_at < 4000))
    {
      m_confirm_id = ID_MG_DELETE;
      m_confirm_at = rt_tick_get_millisecond();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    m_confirm_id = 0;
    bool any = false;
    for (int i = m_count - 1; i >= 0; i--)
    {
      if (!m_sel[i]) continue;
      EpubListItem &it = epub_list_state.epub_list[i];
      if (it.path[0]) unlink(it.path);
      m_sel[i] = false;
      any = true;
    }
    if (any)
    {
      ui_covers_invalidate();
      shelf_scan_start();
      app.requestReinforce();
      app.markDirty();
    }
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_PREV)
  {
    if (m_page > 0) { m_page--; app.markDirty(); }
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_NEXT)
  {
    const int pages = (m_count + ID_MG_ROWS - 1) / ID_MG_ROWS;
    if (m_page + 1 < pages) { m_page++; app.markDirty(); }
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_PATH)
  {
    shelf_cycle_path();
    ui_covers_invalidate();
    shelf_scan_start();
    memset(m_sel, 0, sizeof(m_sel));
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  if (id == ID_MG_RESCAN)
  {
    shelf_ignore_clear();   /* 手动重扫同时恢复此前移出书架的书籍 */
    ui_covers_invalidate();
    shelf_scan_start();
    memset(m_sel, 0, sizeof(m_sel));
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}

UiEventResult ShelfManagePage::onInput(UiApp &app, const UiInput &input)
{
  (void)app;
  int pages = (m_count + ID_MG_ROWS - 1) / ID_MG_ROWS;
  if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages) { m_page++; return UiEventResult::HANDLED; }
  if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0) { m_page--; return UiEventResult::HANDLED; }
  return UiEventResult::IGNORED;
}

// ===========================================================================
// 后台书架扫描 + 索引缓存
// ===========================================================================
namespace
{
class NullRenderer : public Renderer
{
public:
  void draw_pixel(int, int, uint8_t) override {}
  int get_text_width(const char *, bool, bool) override { return 0; }
  int get_fixed_width_words(const char *, const char **, int, bool, bool) override { return 0; }
  void draw_text(int, int, const char *, bool, bool) override {}
  int draw_text2(int, int, const char *, bool, bool) override { return 0; }
  void draw_rect(int, int, int, int, uint8_t) override {}
  void draw_triangle(int, int, int, int, int, int, uint8_t) override {}
  void draw_circle(int, int, int, uint8_t) override {}
  void fill_triangle(int, int, int, int, int, int, uint8_t) override {}
  void fill_rect(int, int, int, int, uint8_t) override {}
  void fill_circle(int, int, int, uint8_t) override {}
  void needs_gray(uint8_t) override {}
  bool has_gray() override { return false; }
  void show_busy() override {}
  void show_img(int, int, int, int, const uint8_t *) override {}
  void clear_screen() override {}
  int get_page_width() override { return Kk::W; }
  int get_page_height() override { return Kk::H; }
  int get_space_width() override { return 0; }
  int get_line_height() override { return 0; }
};

EpubListState s_scan_state;
volatile int s_scan_phase = 0;   /* 0 空闲 1 扫描中 2 完成 */
volatile int s_covers_dirty = 0;
rt_thread_t s_scan_thread = RT_NULL;
/* 书架扫描线程栈放 PSRAM：SRAM 堆紧张时 4KB 动态栈创建失败会让书架静默不扫描
 * （与封面/缩略图提取同一问题）。静态线程对象 + PSRAM 栈不占 SRAM 堆。 */
static struct rt_thread s_scan_thread_obj;
L2_NON_RET_BSS_SECT_BEGIN(shelf_scan_stack)
L2_NON_RET_BSS_SECT(shelf_scan_stack, ALIGN(8) static uint8_t s_scan_stack[8192]);
L2_NON_RET_BSS_SECT_END
volatile int s_scan_parked = 0;

const char *const kShelfPaths[] = {"/sdcard/Documents", "/sdcard/Books", "/sdcard/books",
                                   "/sdcard", "/"};
const int kShelfPathCount = sizeof(kShelfPaths) / sizeof(kShelfPaths[0]);

void shelf_cycle_path()
{
  const char *cur = ui_settings().shelf_path;
  int idx = 0;
  for (int i = 0; i < kShelfPathCount; i++)
    if (!strcmp(kShelfPaths[i], cur)) { idx = i; break; }
  idx = (idx + 1) % kShelfPathCount;
  strncpy(ui_settings().shelf_path, kShelfPaths[idx], sizeof(ui_settings().shelf_path) - 1);
  ui_settings().shelf_path[sizeof(ui_settings().shelf_path) - 1] = 0;
  ui_settings_save_deferred();
}

#define SHELF_INDEX_PATH "/shelf.idx"
#define SHELF_IGNORE_PATH "/shelf.ignore"

static char s_shelf_ignored[16][MAX_PATH_SIZE];
static int s_shelf_ignored_count = 0;
static bool s_shelf_ignored_loaded = false;

static void shelf_ignore_load(void)
{
  if (s_shelf_ignore_clear_pending)
  {
    s_shelf_ignore_clear_pending = false;
    s_shelf_ignored_count = 0;
    s_shelf_ignored_loaded = true;
    unlink(SHELF_IGNORE_PATH);
  }
  if (s_shelf_ignored_loaded) return;
  s_shelf_ignored_loaded = true;
  s_shelf_ignored_count = 0;
  int fd = open(SHELF_IGNORE_PATH, O_RDONLY);
  if (fd < 0) return;
  const int cap = 16 * (MAX_PATH_SIZE + 1);
  char *buf = (char *)rt_malloc(cap);
  if (!buf)
  {
    close(fd);
    return;
  }
  int n = read(fd, buf, cap - 1);
  close(fd);
  if (n <= 0)
  {
    rt_free(buf);
    return;
  }
  buf[n] = 0;
  char *p = buf;
  while (*p && s_shelf_ignored_count < 16)
  {
    char *nl = strchr(p, '\n');
    if (nl) *nl = 0;
    if (*p)
    {
      strncpy(s_shelf_ignored[s_shelf_ignored_count], p, MAX_PATH_SIZE - 1);
      s_shelf_ignored[s_shelf_ignored_count][MAX_PATH_SIZE - 1] = 0;
      s_shelf_ignored_count++;
    }
    if (!nl) break;
    p = nl + 1;
  }
  rt_free(buf);
}

static bool shelf_ignore_contains(const char *path)
{
  shelf_ignore_load();
  for (int i = 0; i < s_shelf_ignored_count; ++i)
    if (!strcmp(s_shelf_ignored[i], path)) return true;
  return false;
}

static void shelf_ignore_write(void)
{
  int fd = open(SHELF_IGNORE_PATH, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return;
  for (int i = 0; i < s_shelf_ignored_count; ++i)
  {
    write(fd, s_shelf_ignored[i], strlen(s_shelf_ignored[i]));
    write(fd, "\n", 1);
  }
  close(fd);
}

static void shelf_ignore_add(const char *path)
{
  if (!path || !path[0] || shelf_ignore_contains(path)) return;
  if (s_shelf_ignored_count >= 16) return;
  strncpy(s_shelf_ignored[s_shelf_ignored_count], path, MAX_PATH_SIZE - 1);
  s_shelf_ignored[s_shelf_ignored_count][MAX_PATH_SIZE - 1] = 0;
  s_shelf_ignored_count++;
  shelf_ignore_write();
}

static void shelf_ignore_remove(const char *path)
{
  shelf_ignore_load();
  for (int i = 0; i < s_shelf_ignored_count; ++i)
  {
    if (strcmp(s_shelf_ignored[i], path)) continue;
    for (int k = i; k + 1 < s_shelf_ignored_count; ++k)
      memcpy(s_shelf_ignored[k], s_shelf_ignored[k + 1], MAX_PATH_SIZE);
    s_shelf_ignored_count--;
    shelf_ignore_write();
    return;
  }
}

static void shelf_ignore_filter(EpubListState &state)
{
  shelf_ignore_load();
  for (int i = state.num_epubs - 1; i >= 0; --i)
  {
    if (!shelf_ignore_contains(state.epub_list[i].path)) continue;
    for (int k = i; k + 1 < state.num_epubs; ++k)
      state.epub_list[k] = state.epub_list[k + 1];
    state.num_epubs--;
  }
  if (state.selected_item >= state.num_epubs) state.selected_item = state.num_epubs > 0 ? 0 : -1;
}

void shelf_index_save(bool allow_empty = false)
{
  /* 根分区写满后 FAT 写入会断言崩机：空间不够就保留原来的索引。 */
  if (!fs_guard_room(16u * 1024u, 128u * 1024u)) { rt_kprintf("[shelf] index save skipped: no space\n"); return; }
  int fd = open(SHELF_INDEX_PATH, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) { rt_kprintf("[shelf] index save open fail\n"); return; }
  /* 扫描结果为空多半是目录配置出了问题：不要用空结果覆盖原来的索引 */
  if (epub_list_state.num_epubs <= 0 && !allow_empty)
  {
    rt_kprintf("[shelf] scan found no books: keep the previous index\n");
    close(fd);
    return;
  }
  const char *hdr = "SHELF1\n";
  write(fd, hdr, 7);
  for (int i = 0; i < epub_list_state.num_epubs; i++)
  {
    const EpubListItem &it = epub_list_state.epub_list[i];
    char line[400];
    int l = rt_snprintf(line, sizeof(line), "%s\t%s\n", it.path, it.title);
    if (l > 0) write(fd, line, l);
  }
  close(fd);
  rt_kprintf("[shelf] index saved n=%d\n", epub_list_state.num_epubs);
}

bool shelf_index_load()
{
  int fd = open(SHELF_INDEX_PATH, O_RDONLY);
  if (fd < 0) return false;
  char *buf = (char *)rt_malloc(24576);
  if (!buf) { close(fd); return false; }
  int n = read(fd, buf, 24575);
  close(fd);
  if (n <= 0) { rt_free(buf); return false; }
  buf[n] = 0;
  if (strncmp(buf, "SHELF1", 6) != 0) { rt_free(buf); return false; }

  int count = 0;
  shelf_ignore_load();
  char *p = strchr(buf, '\n');
  if (!p) { rt_free(buf); return false; }
  p++;
  while (*p && count < MAX_EPUB_LIST_SIZE)
  {
    char *nl = strchr(p, '\n');
    if (nl) *nl = 0;
    char *tab = strchr(p, '\t');
    if (tab && tab[1])
    {
      *tab = 0;
      if (!shelf_ignore_contains(p))
      {
        EpubListItem &it = epub_list_state.epub_list[count];
        strncpy(it.path, p, MAX_PATH_SIZE - 1);
        it.path[MAX_PATH_SIZE - 1] = 0;
        strncpy(it.title, tab + 1, MAX_TITLE_SIZE - 1);
        it.title[MAX_TITLE_SIZE - 1] = 0;
        /* 有 EPUB 元数据缓存时用书内书名覆盖索引里的文件名标题。 */
        {
          const char *ext = strrchr(it.path, '.');
          if (ext && !strcasecmp(ext, ".epub"))
          {
            char meta_title[MAX_TITLE_SIZE] = {0};
            char author[64];
            if (book_epub_metadata_cached(it.path, meta_title, sizeof(meta_title),
                                          author, sizeof(author)) == 0 && meta_title[0])
            {
              strncpy(it.title, meta_title, MAX_TITLE_SIZE - 1);
              it.title[MAX_TITLE_SIZE - 1] = 0;
            }
          }
        }
        it.current_section = 0;
        it.current_page = 0;
        it.pages_in_current_section = 0;
        it.current_offset = 0;
        it.progress_permille = 0;
        it.total_sections = 0;
        count++;
      }
    }
    if (!nl) break;
    p = nl + 1;
  }
  rt_free(buf);
  epub_list_state.num_epubs = count;
  epub_list_state.is_loaded = true;
  apply_saved_progress();
  rt_kprintf("[shelf] index loaded n=%d\n", count);
  return true;
}

void shelf_cache_ensure()
{
  if (epub_list_state.is_loaded) return;
  bool loaded = shelf_index_load();
  if (loaded && epub_list_state.num_epubs > 0) return;
  if (!loaded)
  {
    epub_list_state.num_epubs = 0;
    epub_list_state.is_loaded = true;
  }
  /* 索引不存在或为空：自动在书架目录里扫描一次（只扫该目录，不是全盘扫描） */
  rt_kprintf("[shelf] index empty: scanning %s\n", ui_settings().shelf_path);
  shelf_scan_start();
}

void shelf_scan_worker(void *param)
{
  (void)param;
  static NullRenderer nr;
  for (;;)
  {
    if (ui_storage_pause_req)
    {
      s_scan_parked = 1;
      while (ui_storage_pause_req) rt_thread_mdelay(50);
      s_scan_parked = 0;
    }
    if (s_scan_phase != 1) { rt_thread_mdelay(100); continue; }
    EpubList *list = new EpubList(&nr, s_scan_state);
    if (list)
    {
      const char *root = ui_settings().shelf_path;
      if (!root[0]) root = "/sdcard/Documents";
      list->load(root);
      delete list;
    }
    shelf_ignore_filter(s_scan_state);
    /* 扫描期间被删掉的书：文件已经不在了，不能再写回书架（否则删完又出现）。 */
    for (int i = s_scan_state.num_epubs - 1; i >= 0; i--)
    {
      struct stat st;
      if (s_scan_state.epub_list[i].path[0] && stat(s_scan_state.epub_list[i].path, &st) == 0) continue;
      for (int k = i; k + 1 < s_scan_state.num_epubs; k++)
        s_scan_state.epub_list[k] = s_scan_state.epub_list[k + 1];
      s_scan_state.num_epubs--;
    }
    rt_enter_critical();
    memcpy(&epub_list_state, &s_scan_state, sizeof(EpubListState));
    rt_exit_critical();
    apply_saved_progress();
    shelf_index_save();
    s_covers_dirty = 1;
    s_scan_phase = 2;
    ui_request_redraw = 1;
    rt_kprintf("[shelf] scan done n=%d\n", epub_list_state.num_epubs);
  }
}

}

/* 移到匿名命名空间外：蓝牙传文件模块（bt_file.cpp）也要触发书架重扫。 */
void shelf_scan_start()
{
  if (s_scan_phase == 1) return;
  memset(&s_scan_state, 0, sizeof(s_scan_state));
  s_scan_phase = 1;
  if (!s_scan_thread)
  {
    /* 静态线程 + PSRAM 栈，不占 SRAM 堆，保证书架扫描能跑。 */
    if (rt_thread_init(&s_scan_thread_obj, "shscan", shelf_scan_worker, RT_NULL,
                       s_scan_stack, sizeof(s_scan_stack), 25, 20) == RT_EOK)
    {
      s_scan_thread = &s_scan_thread_obj;
      rt_thread_startup(&s_scan_thread_obj);
    }
    else s_scan_phase = 0;
  }
  rt_kprintf("[shelf] scan start\n");
}

void bt_file_received_refresh(const char *path)
{
  if (!path) return;
  const char *ext = strrchr(path, '.');
  if (!ext) return;
  if (!strcasecmp(ext, ".epub") || !strcasecmp(ext, ".txt"))
  {
    epub_list_state.is_loaded = false;
    ui_covers_invalidate();
    shelf_scan_start();
    ui_request_redraw = 1;
  }
}

int shelf_scan_worker_parked(void)
{
  if (!s_scan_thread) return 1;
  return s_scan_parked ? 1 : 0;
}

// ===========================================================================
// 书库：继续阅读 + 全部图书（封面网格 / 列表）
// ===========================================================================
UiPage *make_book_ops_page(int index);

class LibraryTab
{
public:
  void invalidate() { m_loaded = false; }
  void goHome() { m_page = 0; }
  void enter(UiApp &app)
  {
    (void)app;
    ensureLoaded();
    /* 第一页始终展示继续阅读；书籍入口仍位于全部图书里。 */
    m_page = 0;
  }

  /* 首页带“继续阅读”卡片：网格放 4×2 = 8 本；后续“全部图书”整页放 4×3 = 12 本。
   * 列表模式每行信息多，仍保持首页 4 行、后续页 8 行。 */
  bool hasLast() const { int last = g_last_read_index; return last >= 0 && last < bookCount(); }
  /* 书架标签：整页 4×3 = 12 本（列表模式 7 行）；首页标签不翻页。 */
  void setShelf(bool shelf) { if (m_shelf != shelf) { m_shelf = shelf; m_page = 0; } }
  int firstPer() const
  {
    const bool list_view = ui_settings().shelf_list != 0;
    if (list_view) return 7;
    return m_shelf ? 12 : 8;
  }
  int pageStep() const { return ui_settings().shelf_list != 0 ? 7 : 12; }
  int perOnPage(int p) const { return p <= 0 ? firstPer() : pageStep(); }
  int pageStart(int p) const
  {
    const int first = firstPer(), step = pageStep();
    return p <= 0 ? 0 : first + (p - 1) * step;
  }
  int pageCount() const
  {
    const int count = bookCount();
    const int first = firstPer(), step = pageStep();
    if (count <= first) return 1;
    return 1 + (count - first + step - 1) / step;
  }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    ensureLoaded();
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    Renderer *r = renderer;
    const int count = bookCount();

    if (!m_shelf)
    {
      /* ---------- 首页 v2（数字先行）：标题 + 日期 → 三格数字块 → 继续阅读卡 → 最近在读无框列表 ---------- */
      root_title(r, "首页");
      {
        int mon = 0, day = 0, wday = 0;
        ui_get_date(&mon, &day, &wday);
        if (mon > 0)
        {
          static const char *kWeek[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
          char dt[32];
          rt_snprintf(dt, sizeof(dt), "%d月%d日 %s", mon, day, kWeek[wday % 7]);
          Kk::text_mid_r(r, LR, 88, dt, 22, false, Kk::INK);
        }
      }

      /* 手机通知横幅：有未读通知时显示在标题和数字块之间，点一下清掉 */
      const bool has_banner = ble_notify_count() > 0;
      if (has_banner)
      {
        const char *nt = ble_notify_title(0);
        const char *nm = ble_notify_message(0);
        char line[176];
        rt_snprintf(line, sizeof(line), "%s%s%s", nt ? nt : "",
                    (nt && nt[0] && nm && nm[0]) ? " · " : "", nm ? nm : "");
        Kk::fill(r, LX, 104, LW, 40, 20, Kk::PAPER);
        ui_round_stroke(r, LX, 104, LW, 40, 20, 2, Kk::INK);
        Kk::text_mid_fit(r, LX + 20, 124, LW - 40, line, 22, true, Kk::INK);
        g_ui_controls.add(LX, 104, LW, 40, ID_HOME_NOTIFY, UI_CTL_TAP);
      }
      const int dy = has_banner ? 28 : 0;

      /* 三格数字块：累计阅读 / 书架 / 书签（每格 214×148，圆角 30，2px 黑描边） */
      {
        const int tile_y = 136 + dy, tile_w = 214, tile_h = 148, gap = 14;
        char v0[32], v1[32], v2[32];
        rt_snprintf(v0, sizeof(v0), "%d 分钟", reading_stats_minutes());
        rt_snprintf(v1, sizeof(v1), "%d 本", count);
        rt_snprintf(v2, sizeof(v2), "%d 个", bookmarks_count());
        static const char *kTiles[3] = {"累计阅读", "书架", "书签"};
        const char *vals[3] = {v0, v1, v2};
        for (int i = 0; i < 3; ++i)
        {
          const int x = LX + i * (tile_w + gap);
          Kk::fill(r, x, tile_y, tile_w, tile_h, 30, Kk::PAPER);
          ui_round_stroke_ring(r, x, tile_y, tile_w, tile_h, 30, 2, Kk::INK);
          Kk::text_mid_c(r, x + tile_w / 2, tile_y + 58, vals[i], 38, true, Kk::INK);
          Kk::text_mid_c(r, x + tile_w / 2, tile_y + 112, kTiles[i], 22, false, Kk::INK);
        }
      }

      /* 继续阅读卡：封面 + 书名/章节/进度条 + 继续阅读 CTA */
      const int card_y = 304 + dy, card_h = 284;
      int last = g_last_read_index;
      if (last < 0 || last >= count) last = -1;
      if (last >= 0)
      {
        const EpubListItem &it = epub_list_state.epub_list[last];
        Kk::fill(r, LX, card_y, LW, card_h, 30, Kk::PAPER);
        ui_round_stroke_ring(r, LX, card_y, LW, card_h, 30, 2, Kk::INK);
        /* 封面 >= 170×210 才能命中锁屏级原图缓存（ui_cover_blit_cover_cached），否则退回生成封面 */
        draw_cover_new(r, last, it, LX + 24, card_y + 24, 174, 224);
        const int TX = LX + 24 + 174 + 24;
        const int TW = LR - 24 - TX;
        Kk::text_fit(r, TX, card_y + 34, TW, book_title(it), 36, true, Kk::INK);
        char place[24], pct[24], sub[64];
        rt_snprintf(sub, sizeof(sub), "%s · 已读 %s", book_place_text(it, place, sizeof(place)),
                    book_pct_text(it, pct, sizeof(pct)));
        Kk::text_fit(r, TX, card_y + 86, TW, sub, 22, false, Kk::INK);
        thin_bar(r, TX, card_y + 132, TW, book_pct(it) / 10, 14);
        Kk::text_mid_r(r, LR - 24, card_y + 236, "继续阅读 ›", 24, true, Kk::INK);
        g_ui_controls.add(LX, card_y, LW, card_h, ID_HOME_CONTINUE, UI_CTL_TAP);
      }
      else
      {
        Kk::fill(r, LX, card_y, LW, card_h, 30, Kk::PAPER);
        ui_round_stroke_ring(r, LX, card_y, LW, card_h, 30, 2, Kk::INK);
        Kk::text_mid(r, LX + 28, card_y + 120, "还没有在读的书", 30, true, Kk::INK);
        Kk::text_mid(r, LX + 28, card_y + 164, "到书架里选一本开始读吧", 22, false, Kk::INK);
      }

      /* 最近在读：最多 3 本，无框列表（书名 + 右对齐 章节 · 百分比），保留呼吸感 */
      int picks[3];
      int np = 0;
      for (int pass = 0; pass < 2 && np < 3; pass++)
        for (int k = 0; k < count && np < 3; k++)
        {
          if (k == last) continue;
          if ((pass == 0) == book_started(epub_list_state.epub_list[k])) picks[np++] = k;
        }
      m_home_n = np;
      for (int k = 0; k < np; k++) m_home_map[k] = picks[k];
      const int head_cy = 632 + dy;
      Kk::text_mid(r, LX, head_cy, "最近在读", 24, true, Kk::INK);
      char more[32];
      rt_snprintf(more, sizeof(more), "全部 %d 本 ›", count);
      Kk::text_mid_r(r, LR, head_cy, more, 22, false, Kk::INK);
      g_ui_controls.add(LR - 180, head_cy - 28, 180, 56, ID_LIB_VIEW, UI_CTL_TAP);
      for (int k = 0; k < np; k++)
      {
        const EpubListItem &b = epub_list_state.epub_list[picks[k]];
        const int cy = 682 + dy + k * 60;
        Kk::text_mid_fit(r, LX, cy, 430, book_title(b), 24, false, Kk::INK);
        char ch[32], pb[16], val[48];
        book_place_text(b, ch, sizeof(ch));
        book_pct_text(b, pb, sizeof(pb));
        rt_snprintf(val, sizeof(val), "%s · %s", ch, pb);
        Kk::text_mid_r(r, LR, cy, val, 22, false, Kk::INK);
        g_ui_controls.add(LX, cy - 28, LW, 56, ID_LIB_ROW_BASE + k, UI_CTL_TAP | UI_CTL_LONG);
      }
      for (int k = 0; k < count; k++) ui_cover_prefetch(k);
      ui_gray_end();
      return;
    }

    /* ---------- 书架：标题 + 管理 + 三个筛选标签 + 4×3 封面 ---------- */
    Kk::text(r, 40, 56, "书架", 40, true, Kk::INK);
    Kk::text_mid_r(r, LR, 92, "管理", 22, false, Kk::INK);
    g_ui_controls.add(LR - 120, 60, 120, 60, ID_LIB_MANAGE, UI_CTL_TAP);

    int n_read = 0;
    for (int k = 0; k < count; k++) if (book_started(epub_list_state.epub_list[k])) n_read++;
    char c0[32], c1[32], c2[32];
    rt_snprintf(c0, sizeof(c0), "全部 %d", count);
    rt_snprintf(c1, sizeof(c1), "在读 %d", n_read);
    rt_snprintf(c2, sizeof(c2), "未读 %d", count - n_read);
    /* 筛选标签收窄到 132（原来是 150），间距保持 14。 */
    const int chip_w = 132, chip_gap = 14;
    chip(r, LX, 132, chip_w, 52, c0, m_filter == 0, ID_LIB_FILTER);
    chip(r, LX + chip_w + chip_gap, 132, chip_w, 52, c1, m_filter == 1, ID_LIB_FILTER + 1);
    chip(r, LX + (chip_w + chip_gap) * 2, 132, chip_w, 52, c2, m_filter == 2, ID_LIB_FILTER + 2);

    /* 当前筛选下的书 */
    int list[64];
    int n = 0;
    for (int k = 0; k < count && n < 64; k++)
    {
      const bool started = book_started(epub_list_state.epub_list[k]);
      if (m_filter == 1 && !started) continue;
      if (m_filter == 2 && started) continue;
      list[n++] = k;
    }
    const int pages = (n + 11) / 12;
    if (m_page >= pages) m_page = pages > 0 ? pages - 1 : 0;
    if (m_page < 0) m_page = 0;
    /* 行高 216：封面 170 + 书名 24 + 间距 22，给底部翻页按钮腾出一行。 */
    for (int i = 0; i < 12; i++)
    {
      const int k = m_page * pageStep() + i;
      if (k >= n) break;
      const int index = list[k];
      const EpubListItem &it = epub_list_state.epub_list[index];
      const int x = LX + (i % 4) * 179, y = 196 + (i / 4) * 216;
      /* 4 列：3×187 + 133 = 694，恰好铺满内容宽，左右边距对称 */
      draw_cover_new(r, index, it, x, y, 133, 170);
      draw_progress_bookmark(r, it, x, y, 133);
      /* 进度已经在封面标签上，书名在封面下方居中，不再重复显示在读/未读。 */
      draw_title_fit_c(r, x + 133 / 2, y + 170, 133, book_title(it), 21, true, Kk::INK);
      g_ui_controls.add(x - 6, y - 6, 145, 212, ID_LIB_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
    }
    {
      /* 分页行（方案 10）：左对齐「共 N 本」+ 小页码；右侧两枚 160×52 描边胶囊（上一页 / 下一页）。
       * 只有 1 页时左右按钮灰显禁用，不注册点击热区。 */
      const int pager_y = 844, pager_h = 52, btn_w = 160;
      const int cy = pager_y + pager_h / 2;
      const uint8_t dis = 120;   /* 禁用灰：纯黑白主题下的中灰 */
      char cnt[32], pg[24];
      rt_snprintf(cnt, sizeof(cnt), "共 %d 本", n);
      rt_snprintf(pg, sizeof(pg), "第 %d / %d 页", m_page + 1, pages > 0 ? pages : 1);
      Kk::text_mid(r, LX, cy, cnt, 24, true, Kk::INK);
      Kk::text_mid(r, LX + Kk::text_width(r, cnt, 24, true) + 24, cy, pg, 20, false, dis);
      const bool on[2] = {m_page > 0, m_page + 1 < pages};
      static const char *kPagerLabel[2] = {"上一页", "下一页"};
      for (int i = 0; i < 2; i++)
      {
        const int x = LR - (2 - i) * btn_w - (i == 0 ? 12 : 0);
        ui_round_fill(r, x, pager_y, btn_w, pager_h, pager_h / 2, Kk::PAPER);
        ui_round_stroke_ring(r, x, pager_y, btn_w, pager_h, pager_h / 2, 2, on[i] ? Kk::INK : dis);
        const int tw = Kk::text_width(r, kPagerLabel[i], 21, true);
        const int text_cx = x + btn_w / 2 + (i == 0 ? 8 : -8);
        const int chev_cx = i == 0 ? (x + btn_w / 2 - tw / 2 - 10) : (x + btn_w / 2 + tw / 2 + 10);
        Kk::icon(r, i == 0 ? Kk::IC_CHEVRON_L : Kk::IC_CHEVRON_R, chev_cx, cy, 18,
                 on[i] ? Kk::INK : dis);
        Kk::text_mid_c(r, text_cx, cy, kPagerLabel[i], 21, true, on[i] ? Kk::INK : dis);
        if (on[i])
          g_ui_controls.add(x, pager_y, btn_w, pager_h, i == 0 ? ID_LIB_PREV : ID_LIB_NEXT, UI_CTL_TAP);
      }
    }
    for (int k = 0; k < count; k++) ui_cover_prefetch(k);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)x; (void)y;
    int count = bookCount();
    if (id == ID_HOME_NOTIFY)
    {
      ble_notify_clear();   /* 点过就算看过了 */
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_LIB_RESCAN)
    {
      if (s_scan_phase != 1)
      {
        ui_covers_invalidate();
        shelf_scan_start();
        m_page = 0;
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_LIB_VIEW)
    {
      m_shelf = true;   /* 首页的“全部 N 本”跳到书架 */
      m_filter = 0;
      m_page = 0;
      if (UiPage *root = app.top()) root->onControl(app, ID_NAV_BASE + 1, gesture, x, y);
      return UiEventResult::HANDLED;
    }
    if (id == ID_LIB_MANAGE)
    {
      app.push(new ShelfManagePage());
      return UiEventResult::HANDLED;
    }
    if (id >= ID_LIB_FILTER && id <= ID_LIB_FILTER + 2)
    {
      m_filter = id - ID_LIB_FILTER;
      m_page = 0;
      app.requestPageSwitch();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (m_shelf && (id == ID_LIB_PREV || id == ID_LIB_NEXT))
    {
      int kept = 0;
      for (int k = 0; k < count; k++)
      {
        const bool started = book_started(epub_list_state.epub_list[k]);
        if (m_filter == 1 && !started) continue;
        if (m_filter == 2 && started) continue;
        kept++;
      }
      const int pages = (kept + 11) / 12;
      if (id == ID_LIB_PREV && m_page > 0) m_page--;
      else if (id == ID_LIB_NEXT && m_page + 1 < pages) m_page++;
      app.requestReinforce();
      return UiEventResult::HANDLED;
    }
    if (id == ID_HOME_CONTINUE)
    {
      int last = g_last_read_index;
      if (last >= 0 && last < count)
      {
        epub_list_state.selected_item = last;
        show_opening_hint(app, book_title(epub_list_state.epub_list[last]));
        app.push(new PageReader(last));
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_LIB_ROW_BASE && id < ID_LIB_ROW_BASE + ID_LIB_ROWS)
    {
      int index = -1;
      if (m_shelf)
      {
        int list[64];
        int n = 0;
        for (int k = 0; k < count && n < 64; k++)
        {
          const bool started = book_started(epub_list_state.epub_list[k]);
          if (m_filter == 1 && !started) continue;
          if (m_filter == 2 && started) continue;
          list[n++] = k;
        }
        const int k = m_page * pageStep() + (id - ID_LIB_ROW_BASE);
        if (k >= 0 && k < n) index = list[k];
      }
      else
      {
        const int row = id - ID_LIB_ROW_BASE;
        if (row >= 0 && row < m_home_n) index = m_home_map[row];
      }
      if (index < 0) return UiEventResult::HANDLED;
      if (gesture == UiGesture::LONG)
      {
        app.push(make_book_ops_page(index));
        return UiEventResult::HANDLED;
      }
      epub_list_state.selected_item = index;
      show_opening_hint(app, book_title(epub_list_state.epub_list[index]));
      app.push(new PageReader(index));
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    if (!m_shelf) return UiEventResult::IGNORED;
    int kept = 0;
    for (int k = 0; k < bookCount(); k++)
    {
      const bool started = book_started(epub_list_state.epub_list[k]);
      if (m_filter == 1 && !started) continue;
      if (m_filter == 2 && started) continue;
      kept++;
    }
    int pages = (kept + 11) / 12;
    if (pages < 1) pages = 1;
    if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages)
    {
      m_page++;
      app.requestReinforce();
      return UiEventResult::HANDLED;
    }
    if ((input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT) && m_page > 0)
    {
      m_page--;
      app.requestReinforce();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  int bookCount() const
  {
    int n = epub_list_state.num_epubs;
    if (n < 0) n = 0;
    if (n > MAX_EPUB_LIST_SIZE) n = MAX_EPUB_LIST_SIZE;
    return n;
  }
  void ensureLoaded()
  {
    if (m_loaded) return;
    shelf_cache_ensure();   // 开机只读索引缓存；扫描只由用户手动触发
    m_loaded = true;
  }

  int m_page = 0;
  bool m_loaded = false;
  bool m_shelf = false;            /* false = 首页标签，true = 书架标签 */
  int m_filter = 0;                /* 书架筛选：0 全部 1 在读 2 未读 */
  int m_home_map[4] = {0, 0, 0, 0};
  int m_home_n = 0;
};

// ===========================================================================
// 无封面时：白底圆角框 + 书名折行
// ===========================================================================
namespace
{
void draw_cover_initial(Renderer *r, int cx, int cy, int cover_w, int cover_h,
                        int lh, const char *title)
{
  Kk::outline(r, cx, cy, cover_w, cover_h, Kk::R_SMALL, Kk::HAIR);
  if (!title || !title[0]) title = "?";
  const int saved_px = epd_font_ft_get_size();
  const int saved_b = epd_font_ft_get_bold();
  const int px = cover_w >= 220 ? 24 : cover_w >= 110 ? 18 : 14;
  epd_font_ft_set_size(px);
  epd_font_ft_set_bold(0);
  lh = r->get_line_height();
  if (lh < 8) lh = 8;
  const int pad = cover_w >= 100 ? 10 : 6;
  const int inner_w = cover_w - pad * 2;
  int max_lines = (cover_h - pad * 2) / lh;
  if (max_lines > 10) max_lines = 10;
  if (inner_w > 8 && max_lines > 0)
  {
    int starts[10], lens[10];
    int li = Kk::wrap_lines(r, title, inner_w, px, false, starts, max_lines, lens);
    char buf[128];
    const int total_h = li * lh;
    int y0 = cy + (cover_h - total_h) / 2;
    for (int i = 0; i < li; i++)
    {
      int len = lens[i];
      if (len >= (int)sizeof(buf)) len = sizeof(buf) - 1;
      memcpy(buf, title + starts[i], len);
      buf[len] = '\0';
      bool truncated = (i == li - 1) && (starts[i] + len < (int)strlen(title));
      Kk::text_fit(r, cx + pad, y0 + i * lh, inner_w, buf, px, false, Kk::INK);
      (void)truncated;
    }
  }
  epd_font_ft_set_bold(saved_b);
  epd_font_ft_set_size(saved_px);
}
}

// ===========================================================================
// 文件：存储信息 + 工具；可进入目录浏览
// ===========================================================================
static const char kFilesRoot[] = "/sdcard";


static bool s_file_ops_changed = false;

// ===========================================================================
// 文件/文件夹长按操作：查看信息 / 复制 / 移动 / 改名 / 删除
// ===========================================================================
namespace
{
const int ID_FO_BG = 1000;
const int ID_FO_VIEW = 1001;
const int ID_FO_MOVE = 1002;
const int ID_FO_COPY = 1003;
const int ID_FO_RENAME = 1004;
const int ID_FO_DELETE = 1005;
const int ID_FO_CANCEL = 1006;
const int ID_FO_DEL_OK = 1010;
const int ID_FO_DEL_NO = 1011;
const int ID_FO_INFO_OK = 1012;
const int ID_FO_RN_OK = 1020;
const int ID_FO_RN_CANCEL = 1021;
const int ID_FO_RN_SHIFT = 1022;
const int ID_FO_RN_SPACE = 1023;
const int ID_FO_RN_CLEAR = 1024;
const int ID_FO_RN_BACK = 1025;
const int ID_FO_KEY_BASE = 1100;      /* 1100 + ASCII code */
const int ID_FO_DEST_ROW_BASE = 1300; /* 0..4 */
const int ID_FO_DEST_UP = 1305;
const int ID_FO_DEST_OK = 1306;
const int ID_FO_DEST_CANCEL = 1307;
const int ID_FO_DEST_PREV = 1308;
const int ID_FO_DEST_NEXT = 1309;
}

class FileOpsPage : public UiPage
{
public:
  FileOpsPage(const char *path, const char *name, bool isdir, uint32_t size,
              int initial_screen = 0, int book_index = -1, const char *initial_input = nullptr)
      : m_screen(initial_screen), m_dir(isdir), m_size(size), m_shift(false),
        m_book_index(book_index)
  {
    strncpy(m_path, path ? path : "", sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = 0;
    strncpy(m_name, name ? name : "", sizeof(m_name) - 1);
    m_name[sizeof(m_name) - 1] = 0;
    strncpy(m_input, initial_input && initial_input[0] ? initial_input : m_name,
            sizeof(m_input) - 1);
    m_input[sizeof(m_input) - 1] = 0;
    m_dest[0] = 0;
    m_msg[0] = 0;
    m_dir_count = 0;
    m_dest_page = 0;
    makeParentDest();
  }
  const char *name() const override { return "file-ops"; }
  bool fastRefresh() const override { return true; }
  int uiFontSize() const override { return 22; }
  int fontBold() const override { return 2; }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    ui_gray_begin();
    Kk::fill(r, 0, 0, Kk::W, Kk::H, 0, Kk::themeBw() ? Kk::PAPER : 187);
    if (fs_job_busy()) { draw_progress(r); ui_gray_end(); return; }
    switch (m_screen)
    {
    case 0: draw_menu(r); break;
    case 1: draw_delete(r); break;
    case 2: draw_info(r); break;
    case 3: draw_rename(r); break;
    default: draw_dest(r); break;
    }
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (fs_job_busy()) return UiEventResult::HANDLED;   /* 任务执行中锁定操作 */
    if (id == ID_FO_BG)
    {
      if (m_screen != 3) app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    if (m_screen == 0)
    {
      if (id == ID_FO_VIEW) { m_screen = 2; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_MOVE) { m_screen = 4; m_msg[0] = 0; makeParentDest(); loadDirs(); app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_COPY) { m_screen = 5; m_msg[0] = 0; makeParentDest(); loadDirs(); app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_RENAME) { m_screen = 3; m_msg[0] = 0; makeParentDest(); app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_DELETE) { m_screen = 1; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_CANCEL) { app.requestPop(1); return UiEventResult::HANDLED; }
    }
    else if (m_screen == 1)
    {
      if (id == ID_FO_DEL_NO) { m_screen = 0; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_DEL_OK)
      {
        if (fs_job_start_remove(m_path) == 0) app.markDirty();
        else
        {
          rt_snprintf(m_msg, sizeof(m_msg), "任务繁忙，请稍后再试");
          m_screen = 0;
          app.markDirty();
        }
        return UiEventResult::HANDLED;
      }
    }
    else if (m_screen == 2)
    {
      if (id == ID_FO_INFO_OK) { m_screen = 0; app.markDirty(); return UiEventResult::HANDLED; }
    }
    else if (m_screen == 3)
    {
      if (id == ID_FO_RN_CANCEL) { m_screen = 0; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_RN_SHIFT) { m_shift = !m_shift; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_RN_SPACE) { appendChar(' '); app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_RN_CLEAR) { m_input[0] = 0; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_RN_BACK) { backspaceUtf8(); app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_RN_OK) { commitRename(app); return UiEventResult::HANDLED; }
      if (id >= ID_FO_KEY_BASE && id < ID_FO_KEY_BASE + 128)
      {
        char ch = (char)(id - ID_FO_KEY_BASE);
        if (m_shift && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        appendChar(ch);
        app.markDirty();
        return UiEventResult::HANDLED;
      }
    }
    else
    {
      const bool move = (m_screen == 4);
      (void)move;
      if (id == ID_FO_DEST_CANCEL) { app.requestPop(1); return UiEventResult::HANDLED; }
      if (id == ID_FO_DEST_UP) { parentDest(); m_dest_page = 0; loadDirs(); m_dest_page = 0; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_DEST_PREV) { if (m_dest_page > 0) m_dest_page--; app.markDirty(); return UiEventResult::HANDLED; }
      if (id == ID_FO_DEST_NEXT) { m_dest_page++; app.markDirty(); return UiEventResult::HANDLED; }
      if (id >= ID_FO_DEST_ROW_BASE && id < ID_FO_DEST_ROW_BASE + 5)
      {
        const int off = (strcmp(m_dest, kFilesRoot) != 0) ? 1 : 0;
        const int idx = m_dest_page * 5 + (id - ID_FO_DEST_ROW_BASE);
        const int di = idx - off;
        if (di >= 0 && di < m_dir_count)
        {
          char next[192];
          rt_snprintf(next, sizeof(next), "%s/%s", m_dest, m_dirs[di]);
          strncpy(m_dest, next, sizeof(m_dest) - 1);
          m_dest[sizeof(m_dest) - 1] = 0;
          loadDirs();
          m_dest_page = 0;
          app.markDirty();
        }
        return UiEventResult::HANDLED;
      }
      if (id == ID_FO_DEST_OK)
      {
        transfer(m_screen == 4);   /* 校验失败写 m_msg；成功则后台任务接管，画面切进度 */
        app.markDirty();
        return UiEventResult::HANDLED;
      }
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (fs_job_busy()) return UiEventResult::HANDLED;
    if (input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT)
    {
      if (m_screen == 0 || m_screen == 4 || m_screen == 5) app.requestPop(1);
      else { m_screen = 0; app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  static void fmt_size(uint32_t bytes, char *out, int cap)
  {
    uint32_t kb = (bytes + 1023u) / 1024u;
    if (kb >= 1024u * 1024u) rt_snprintf(out, cap, "%.1f GB", kb / 1048576.0f);
    else if (kb >= 1024u) rt_snprintf(out, cap, "%.1f MB", kb / 1024.0f);
    else rt_snprintf(out, cap, "%u KB", (unsigned)kb);
  }

  void afterFsChange()
  {
    s_file_ops_changed = true;
    epub_list_state.is_loaded = false;
    ui_covers_invalidate();
    shelf_scan_start();
  }

  void makeParentDest()
  {
    const char *slash = strrchr(m_path, '/');
    if (!slash || slash <= m_path) { strcpy(m_dest, kFilesRoot); return; }
    int n = (int)(slash - m_path);
    if (n >= (int)sizeof(m_dest)) n = (int)sizeof(m_dest) - 1;
    memcpy(m_dest, m_path, n);
    m_dest[n] = 0;
    if (!m_dest[0]) strcpy(m_dest, kFilesRoot);
  }

  void parentDest()
  {
    if (!strcmp(m_dest, kFilesRoot)) return;
    const char *slash = strrchr(m_dest, '/');
    if (!slash || slash <= m_dest) { strcpy(m_dest, kFilesRoot); return; }
    if (slash == m_dest || (slash - m_dest) < (int)strlen(kFilesRoot)) { strcpy(m_dest, kFilesRoot); return; }
    int n = (int)(slash - m_dest);
    m_dest[n] = 0;
  }

  static int dir_cmp(const char *a, const char *b) { return strcasecmp(a, b); }

  void loadDirs()
  {
    m_dir_count = 0;
    DIR *d = opendir(m_dest);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && m_dir_count < 32)
    {
      if (ent->d_name[0] == '.') continue;
      if (ent->d_type != DT_DIR) continue;
      strncpy(m_dirs[m_dir_count], ent->d_name, sizeof(m_dirs[0]) - 1);
      m_dirs[m_dir_count][sizeof(m_dirs[0]) - 1] = 0;
      m_dir_count++;
    }
    closedir(d);
    for (int i = 1; i < m_dir_count; i++)
    {
      char key[96];
      strcpy(key, m_dirs[i]);
      int j = i - 1;
      while (j >= 0 && dir_cmp(m_dirs[j], key) > 0) { strcpy(m_dirs[j + 1], m_dirs[j]); j--; }
      strcpy(m_dirs[j + 1], key);
    }
  }

  void appendChar(char ch)
  {
    int n = (int)strlen(m_input);
    if (n >= (int)sizeof(m_input) - 2) return;
    m_input[n] = ch;
    m_input[n + 1] = 0;
  }

  void backspaceUtf8()
  {
    int n = (int)strlen(m_input);
    if (n <= 0) return;
    n--;
    while (n > 0 && ((unsigned char)m_input[n] & 0xC0) == 0x80) n--;
    m_input[n] = 0;
  }

  bool commitRename(UiApp &app)
  {
    if (!m_input[0] || strchr(m_input, '/'))
    {
      rt_snprintf(m_msg, sizeof(m_msg), "名称不能为空或包含 /");
      return false;
    }
    if (!strcmp(m_input, ".") || !strcmp(m_input, ".."))
    {
      rt_snprintf(m_msg, sizeof(m_msg), "名称无效");
      return false;
    }
    char dst[384];
    rt_snprintf(dst, sizeof(dst), "%s/%s", m_dest, m_input);
    if (!strcmp(dst, m_path)) { app.requestPop(1); return true; }
    struct stat st;
    if (stat(dst, &st) == 0)
    {
      rt_snprintf(m_msg, sizeof(m_msg), "同名文件已存在");
      return false;
    }
    /* 改名目标在同一目录内，rename 是瞬时元数据操作，无需后台任务。 */
    if (rename(m_path, dst) != 0)
    {
      rt_snprintf(m_msg, sizeof(m_msg), "改名失败");
      return false;
    }
    /* 书架改名保留阅读进度：先把内存索引和进度文件里的路径换成新路径。 */
    if (m_book_index >= 0)
    {
      for (int i = 0; i < epub_list_state.num_epubs; ++i)
      {
        EpubListItem &it = epub_list_state.epub_list[i];
        if (strcmp(it.path, m_path)) continue;
        strncpy(it.path, dst, MAX_PATH_SIZE - 1);
        it.path[MAX_PATH_SIZE - 1] = 0;
        bookmarks_replace_path(m_path, dst);
        save_reading_progress();
        break;
      }
    }
    afterFsChange();
    app.requestPop(1);
    return true;
  }

  bool transfer(bool move)
  {
    if (!m_msg[0]) m_msg[0] = 0;
    if (m_dir)
    {
      size_t l = strlen(m_path);
      if (!strncmp(m_dest, m_path, l) && (m_dest[l] == '/' || m_dest[l] == 0))
      {
        rt_snprintf(m_msg, sizeof(m_msg), "不能移动到自身文件夹内");
        return false;
      }
    }
    char dst[384];
    rt_snprintf(dst, sizeof(dst), "%s/%s", m_dest, m_name);
    if (!strcmp(dst, m_path))
    {
      rt_snprintf(m_msg, sizeof(m_msg), "目标位置相同");
      return false;
    }
    struct stat st;
    if (stat(dst, &st) == 0)
    {
      rt_snprintf(m_msg, sizeof(m_msg), "目标位置已有同名项目");
      return false;
    }
    /* 交给后台线程：大文件同步拷贝会冻住 UI 并触发看门狗复位。 */
    if (fs_job_start_transfer(m_path, dst, move ? 1 : 0) != 0)
    {
      rt_snprintf(m_msg, sizeof(m_msg), "任务繁忙，请稍后再试");
      return false;
    }
    return true;
  }

  void draw_progress(Renderer *r)
  {
    Kk::text_c(r, Kk::W / 2, 300, fs_job_status_text(), 28, true, Kk::INK);
    Kk::text_fit(r, 72, 360, 614, m_name, 22, false, Kk::G_MUTE);
    const int pct = fs_job_pct();
    const uint32_t done = fs_job_done_bytes(), total = fs_job_total_bytes();
    char pb[64];
    if (total)
      rt_snprintf(pb, sizeof(pb), "%d%%  %u / %u KB", pct,
                  (unsigned)(done / 1024), (unsigned)(total / 1024));
    else
      rt_snprintf(pb, sizeof(pb), "%d%%", pct);
    Kk::text_c(r, Kk::W / 2, 430, pb, 22, false, Kk::INK);
    Kk::progress(r, 72, 480, 614, 16, pct);
    Kk::text_c(r, Kk::W / 2, 560, "完成后自动返回，期间请勿关机", 20, false, Kk::G_SUB);
  }

  void onPoll(UiApp &app) override
  {
    const int st = fs_job_state();
    if (st == 1)
    {
      const int pct = fs_job_pct();
      const rt_tick_t now = rt_tick_get_millisecond();
      if (pct != m_last_pct && now - m_job_redraw_at >= 800)
      {
        m_last_pct = pct;
        m_job_redraw_at = now;
        app.markDirty();
      }
      return;
    }
    if (st == 2)
    {
      afterFsChange();
      fs_job_ack();
      app.requestPop(1);
      return;
    }
    if (st == 3)
    {
      rt_snprintf(m_msg, sizeof(m_msg), "%s", fs_job_status_text());
      fs_job_ack();
      m_screen = 0;
      app.markDirty();
    }
  }

  void draw_backdrop(Renderer *r)
  {
    g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_FO_BG, UI_CTL_TAP);
  }

  void draw_button(Renderer *r, int x, int y, int w, int h, const char *label, bool filled, int id,
                   const char *warn = nullptr)
  {
    (void)warn;
    if (filled)
    {
      Kk::fill(r, x, y, w, h, 16, Kk::G_ACCENT);
      Kk::text_crisp_c(r, x + w / 2, y + (h - 22) / 2, label, 22, true, Kk::PAPER);
    }
    else
    {
      Kk::fill(r, x, y, w, h, 16, Kk::PAPER);
      ui_round_stroke(r, x, y, w, h, 16, 2, Kk::INK);
      Kk::text_c(r, x + w / 2, y + (h - 22) / 2, label, 22, true, Kk::INK);
    }
    g_ui_controls.add(x, y, w, h, id, UI_CTL_TAP);
  }

  void draw_menu(Renderer *r)
  {
    draw_backdrop(r);
    const int CX = 64, CY = 168, CW = 630, CH = 596;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    if (Kk::themeBw()) ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 96, CY + 24, "文件操作", 20, true, Kk::G_SUB);
    Kk::text_fit(r, 96, CY + 56, CW - 64, m_name, 24, true, Kk::INK);
    Kk::rule_full(r, CX, CY + 104, CW, Kk::G_RULE);
    static const char *kActs[5] = {"查看", "复制", "移动", "改名", "删除"};
    static const int kIds[5] = {ID_FO_VIEW, ID_FO_COPY, ID_FO_MOVE, ID_FO_RENAME, ID_FO_DELETE};
    const int y0 = CY + 112;
    for (int i = 0; i < 5; i++)
    {
      const int ry = y0 + i * 68;
      Kk::text(r, 100, ry + 20, kActs[i], 24, true, Kk::INK);
      Kk::icon(r, Kk::IC_CHEVRON_R, 668, ry + 34, LCH, Kk::INK);
      if (i < 4) Kk::rule_full(r, CX, ry + 67, CW, Kk::G_RULE);
      g_ui_controls.add(CX, ry, CW, 68, kIds[i], UI_CTL_TAP);
    }
    draw_button(r, 96, CY + CH - 84, CW - 64, 64, "取消", false, ID_FO_CANCEL);
  }

  void draw_delete(Renderer *r)
  {
    draw_backdrop(r);
    const int CX = 80, CY = 280, CW = 598, CH = 380;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    if (Kk::themeBw()) ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 112, CY + 32, "删除", 28, true, Kk::INK);
    char line[160];
    rt_snprintf(line, sizeof(line), "确定删除“%s”？", m_name);
    int starts[4], lens[4];
    int nl = Kk::wrap_lines(r, line, CW - 64, 24, true, starts, 2, lens);
    for (int i = 0; i < nl; i++)
    {
      char tmp[128];
      int len = lens[i];
      if (len >= (int)sizeof(tmp)) len = sizeof(tmp) - 1;
      memcpy(tmp, line + starts[i], len);
      tmp[len] = 0;
      Kk::text(r, 112, CY + 92 + i * 34, tmp, 24, true, Kk::INK);
    }
    if (m_dir)
      Kk::text(r, 112, CY + 176, "文件夹内的所有内容也会一起删除。", 20, false, Kk::G_SUB);
    draw_button(r, 104, CY + CH - 100, 250, 64, "取消", false, ID_FO_DEL_NO);
    draw_button(r, 404, CY + CH - 100, 250, 64, "删除", true, ID_FO_DEL_OK);
  }

  void draw_info(Renderer *r)
  {
    draw_backdrop(r);
    const int CX = 64, CY = 168, CW = 630, CH = 636;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    if (Kk::themeBw()) ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 96, CY + 28, "文件信息", 28, true, Kk::INK);
    Kk::rule_full(r, CX, CY + 84, CW, Kk::G_RULE);
    auto field = [&](int y, const char *lab, const char *val, int px) {
      Kk::text(r, 96, y, lab, 20, true, Kk::G_SUB);
      Kk::text_fit(r, 190, y - 2, 440, val, px, true, Kk::INK);
    };
    field(CY + 116, "名称", m_name, 22);
    field(CY + 172, "类型", m_dir ? "文件夹" : "文件", 22);
    char sz[32] = "—";
    if (!m_dir) fmt_size(m_size, sz, sizeof(sz));
    field(CY + 228, "大小", sz, 22);
    Kk::text(r, 96, CY + 284, "位置", 20, true, Kk::G_SUB);
    int starts[4], lens[4];
    int nl = Kk::wrap_lines(r, m_path, CW - 64, 20, false, starts, 3, lens);
    for (int i = 0; i < nl; i++)
    {
      char tmp[192];
      int len = lens[i];
      if (len >= (int)sizeof(tmp)) len = sizeof(tmp) - 1;
      memcpy(tmp, m_path + starts[i], len);
      tmp[len] = 0;
      Kk::text(r, 96, CY + 320 + i * 30, tmp, 20, false, Kk::INK);
    }
    draw_button(r, 96, CY + CH - 88, CW - 64, 64, "关闭", false, ID_FO_INFO_OK);
  }

  void draw_rename(Renderer *r)
  {
    draw_backdrop(r);
    const int CX = 24, CY = 110, CW = 710, CH = 760;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    if (Kk::themeBw()) ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 56, CY + 30, "改名", 28, true, Kk::INK);
    Kk::fill(r, 48, CY + 84, CW - 48, 64, 16, Kk::PAPER);
    ui_round_stroke(r, 48, CY + 84, CW - 48, 64, 16, 2, Kk::INK);
    Kk::text_fit(r, 66, CY + 102, CW - 84, m_input, 24, true, Kk::INK);
    if (m_msg[0]) Kk::text(r, 56, CY + 166, m_msg, 20, true, Kk::INK);
    else Kk::text(r, 56, CY + 166, "可继续编辑；预填的中文书名也可以直接确认", 20, false, Kk::G_SUB);

    static const char *kRows[4] = {"1234567890", "qwertyuiop", "asdfghjkl.", "zxcvbnm-_"};
    const int kw = 62, kh = 60, gap = 4, x0 = 51, y0 = CY + 206;
    for (int row = 0; row < 4; row++)
    {
      const int ky = y0 + row * (kh + 8);
      for (int col = 0; col < 10; col++)
      {
        const int kx = x0 + col * (kw + gap);
        Kk::fill(r, kx, ky, kw, kh, 16, Kk::PAPER);
        ui_round_stroke(r, kx, ky, kw, kh, 16, 2, Kk::INK);
        if (row == 3 && col == 9)
        {
          Kk::text_c(r, kx + kw / 2, ky + 18, "退格", 20, true, Kk::INK);
          g_ui_controls.add(kx, ky, kw, kh, ID_FO_RN_BACK, UI_CTL_TAP);
        }
        else
        {
          char ch = kRows[row][col];
          char label[2] = {0, 0};
          if (row > 0 && m_shift && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
          label[0] = ch;
          Kk::text_c(r, kx + kw / 2, ky + 16, label, 24, true, Kk::INK);
          g_ui_controls.add(kx, ky, kw, kh, ID_FO_KEY_BASE + (int)(unsigned char)kRows[row][col], UI_CTL_TAP);
        }
      }
    }
    const int by = y0 + 4 * (kh + 8) + 8;
    const int bw = 126, bg = 8;
    const char *bl[5] = {"大写", "空格", "清空", "取消", "确定"};
    const int bids[5] = {ID_FO_RN_SHIFT, ID_FO_RN_SPACE, ID_FO_RN_CLEAR, ID_FO_RN_CANCEL, ID_FO_RN_OK};
    for (int i = 0; i < 5; i++)
    {
      const int bx = 48 + i * (bw + bg);
      if (i == 4) draw_button(r, bx, by, bw, 64, bl[i], true, bids[i]);
      else
      {
        /* 填充与描边同用 16 像素圆角：原来填 9、描 16，四个角白底会露到黑框外面 */
        Kk::fill(r, bx, by, bw, 64, 16, i == 0 && m_shift ? Kk::G_ACCENT : Kk::PAPER);
        ui_round_stroke(r, bx, by, bw, 64, 16, 2, Kk::INK);
        Kk::text_c(r, bx + bw / 2, by + 19, bl[i], 22, true,
                   (i == 0 && m_shift) ? Kk::PAPER : Kk::INK);
        g_ui_controls.add(bx, by, bw, 64, bids[i], UI_CTL_TAP);
      }
    }
  }

  void draw_dest(Renderer *r)
  {
    draw_backdrop(r);
    const bool move = (m_screen == 4);
    const int CX = 32, CY = 90, CW = 694, CH = 844;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    if (Kk::themeBw()) ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 64, CY + 30, move ? "移动到" : "复制到", 28, true, Kk::INK);
    Kk::text_fit(r, 64, CY + 78, CW - 64, m_dest, 20, false, Kk::G_SUB);
    Kk::rule_full(r, CX, CY + 116, CW, Kk::G_RULE);

    const int off = (strcmp(m_dest, kFilesRoot) != 0) ? 1 : 0;
    const int total = off + m_dir_count;
    int pages = (total + 4) / 5;
    if (pages < 1) pages = 1;
    if (m_dest_page >= pages) m_dest_page = pages - 1;
    if (m_dest_page < 0) m_dest_page = 0;
    const int y0 = CY + 132, rh = 88;
    if (total == 0)
    {
      Kk::text_c(r, Kk::W / 2, CY + 320, "没有子文件夹", 24, true, Kk::G_SUB);
    }
    for (int i = 0; i < 5; i++)
    {
      const int idx = m_dest_page * 5 + i;
      if (idx >= total) break;
      const int ry = y0 + i * rh;
      const int cy = ry + rh / 2;
      const int di = idx - off;
      const bool isup = (off && idx == 0);
      const char *nm = isup ? "上一级" : m_dirs[di];
      Kk::icon(r, isup ? Kk::IC_CHEVRON_U : Kk::IC_FILES, 84, cy, 28, Kk::INK);
      Kk::text_fit(r, 126, cy - 14, 520, nm, 22, true, Kk::INK);
      Kk::icon(r, Kk::IC_CHEVRON_R, 688, cy, LCH, Kk::INK);
      if (i < 4 && idx + 1 < total) Kk::rule_full(r, CX, ry + rh - 1, CW, Kk::G_RULE);
      g_ui_controls.add(CX, ry, CW, rh, isup ? ID_FO_DEST_UP : ID_FO_DEST_ROW_BASE + i, UI_CTL_TAP);
    }
    if (pages > 1)
    {
      char pg[32];
      rt_snprintf(pg, sizeof(pg), "%d / %d", m_dest_page + 1, pages);
      Kk::text_c(r, Kk::W / 2, CY + 592, pg, 20, true, Kk::G_SUB);
      if (m_dest_page > 0)
      {
        Kk::text(r, 64, CY + 590, "‹ 上一页", 20, true, Kk::INK);
        g_ui_controls.add(64, CY + 576, 180, 52, ID_FO_DEST_PREV, UI_CTL_TAP);
      }
      if (m_dest_page + 1 < pages)
      {
        Kk::text_r(r, 694, CY + 590, "下一页 ›", 20, true, Kk::INK);
        g_ui_controls.add(514, CY + 576, 180, 52, ID_FO_DEST_NEXT, UI_CTL_TAP);
      }
    }
    if (m_msg[0]) Kk::text_c(r, Kk::W / 2, CY + 624, m_msg, 20, true, Kk::INK);
    draw_button(r, 64, CY + CH - 92, 300, 64, "取消", false, ID_FO_DEST_CANCEL);
    /* 两个按钮等宽（300）：原来第二个只有 298，差 2 像素看不出来但不对称 */
    draw_button(r, 394, CY + CH - 92, 300, 64, move ? "移到这里" : "复制到这里", true, ID_FO_DEST_OK);
  }

  int m_screen;
  bool m_dir;
  uint32_t m_size;
  bool m_shift;
  int m_book_index;
  char m_path[384];
  char m_name[96];
  char m_input[96];
  char m_msg[64];
  char m_dest[192];
  char m_dirs[32][96];
  int m_dir_count;
  int m_dest_page;
int m_last_pct = -1;          /* 文件任务进度重绘节流 */
rt_tick_t m_job_redraw_at = 0;
};

// ===========================================================================
// 书架长按：单本书籍操作
// ===========================================================================
namespace
{
const int ID_BO_BG = 1200;
const int ID_BO_RENAME = 1201;
const int ID_BO_CLEAR_PROGRESS = 1202;
const int ID_BO_REMOVE = 1203;
const int ID_BO_CLEAR_CACHE = 1204;
const int ID_BO_DELETE = 1205;
const int ID_BO_CANCEL = 1206;
const int ID_BO_CONFIRM = 1207;
const int ID_BO_BACK = 1208;
const int ID_BO_CLOSE = 1209;
const int ID_BO_INFO = 1210;

int find_book_by_path(const char *path)
{
  for (int i = 0; i < epub_list_state.num_epubs; ++i)
    if (!strcmp(epub_list_state.epub_list[i].path, path)) return i;
  return -1;
}

/* 书架增删之后要整页重画：返回书架时由 RootPage::resume 清掉。 */
bool s_shelf_changed = false;

void remove_book_from_shelf(const char *path, bool save_progress)
{
  const int index = find_book_by_path(path);
  if (index < 0) return;
  for (int i = index; i + 1 < epub_list_state.num_epubs; ++i)
    epub_list_state.epub_list[i] = epub_list_state.epub_list[i + 1];
  epub_list_state.num_epubs--;
  memset(&epub_list_state.epub_list[epub_list_state.num_epubs], 0, sizeof(EpubListItem));

  /* 扫描线程可能正拿着旧快照：同一本书也从扫描结果里去掉，
   * 否则扫描结束时会把刚删的书写回书架。 */
  for (int i = 0; i < s_scan_state.num_epubs;)
  {
    if (strcmp(s_scan_state.epub_list[i].path, path) != 0) { i++; continue; }
    for (int k = i; k + 1 < s_scan_state.num_epubs; ++k)
      s_scan_state.epub_list[k] = s_scan_state.epub_list[k + 1];
    s_scan_state.num_epubs--;
  }

  if (g_last_read_index == index) g_last_read_index = -1;
  else if (g_last_read_index > index) g_last_read_index--;
  if (epub_list_state.selected_item == index) epub_list_state.selected_item = -1;
  else if (epub_list_state.selected_item > index) epub_list_state.selected_item--;

  shelf_index_save(true);
  /* 索引已经按内存里的结果写盘：不要因为缓存标记失效又从旧索引里把书读回来。 */
  epub_list_state.is_loaded = true;
  if (save_progress)
  {
    if (epub_list_state.num_epubs > 0) save_reading_progress();
    else unlink("/progress.cfg");
  }
  ui_covers_invalidate();
  s_shelf_changed = true;
  ui_request_redraw = 1;
  rt_kprintf("[shelf] removed %s n=%d\n", path, epub_list_state.num_epubs);
}

void build_suggested_book_name(const char *path, const char *title, char *out, size_t cap)
{
  if (!out || cap == 0) return;
  out[0] = 0;
  const char *base = strrchr(path ? path : "", '/');
  base = base ? base + 1 : (path ? path : "");
  const char *source = title && title[0] ? title : base;
  size_t n = 0;
  for (; *source && n + 8 < cap; ++source)
  {
    unsigned char c = (unsigned char)*source;
    if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|')
      out[n++] = '_';
    else
      out[n++] = (char)c;
  }
  while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '.')) --n;
  out[n] = 0;
  if (!n)
  {
    strncpy(out, "book", cap - 1);
    out[cap - 1] = 0;
    n = strlen(out);
  }

  const char *ext = strrchr(base, '.');
  if (ext && ext[1])
  {
    const size_t ext_len = strlen(ext);
    if (n + ext_len < cap && (n < ext_len || strcasecmp(out + n - ext_len, ext) != 0))
    {
      memcpy(out + n, ext, ext_len + 1);
      return;
    }
  }
  out[n] = 0;
}
}

class BookOpsPage : public UiPage
{
public:
  explicit BookOpsPage(int index)
  {
    if (index >= 0 && index < epub_list_state.num_epubs)
    {
      const EpubListItem &it = epub_list_state.epub_list[index];
      strncpy(m_path, it.path, sizeof(m_path) - 1);
      strncpy(m_title, it.title, sizeof(m_title) - 1);
    }
    m_path[sizeof(m_path) - 1] = 0;
    m_title[sizeof(m_title) - 1] = 0;
  }

  const char *name() const override { return "book-ops"; }
  bool fastRefresh() const override { return true; }

  void resume(UiApp &app) override
  {
    /* 改名页完成后原路径已不存在：直接回到书架。 */
    struct stat st;
    if (m_path[0] && stat(m_path, &st) != 0) app.requestPop(1);
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    ui_gray_begin();
    ui_dither_mask(r, 0, 0, Kk::W, Kk::H);
    g_ui_controls.add(0, 0, Kk::W, Kk::H, ID_BO_BG, UI_CTL_TAP);

    if (m_screen == 0) draw_menu(r);
    else if (m_screen == 1) draw_confirm(r);
    else if (m_screen == 3) draw_info(r);
    else draw_message(r);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture;
    (void)x;
    (void)y;
    if (m_screen == 0)
    {
      if (id == ID_BO_BG || id == ID_BO_CANCEL)
      {
        app.requestPop(1);
        return UiEventResult::HANDLED;
      }
      if (id == ID_BO_RENAME)
      {
        openRename(app);
        return UiEventResult::HANDLED;
      }
      if (id == ID_BO_INFO)
      {
        m_screen = 3;
        app.markDirty();
        return UiEventResult::HANDLED;
      }
      if (id == ID_BO_CLEAR_CACHE)
      {
        clearCache();
        m_screen = 2;
        app.markDirty();
        return UiEventResult::HANDLED;
      }
      if (id == ID_BO_CLEAR_PROGRESS || id == ID_BO_REMOVE || id == ID_BO_DELETE)
      {
        m_action = id;
        m_screen = 1;
        app.markDirty();
        return UiEventResult::HANDLED;
      }
      return UiEventResult::IGNORED;
    }
    if (m_screen == 1)
    {
      if (id == ID_BO_BG || id == ID_BO_BACK)
      {
        m_screen = 0;
        app.markDirty();
        return UiEventResult::HANDLED;
      }
      if (id == ID_BO_CONFIRM)
      {
        applyAction(app);
        m_screen = 2;
        app.markDirty();
        return UiEventResult::HANDLED;
      }
      return UiEventResult::IGNORED;
    }
    if (m_screen == 3)
    {
      if (id == ID_BO_BG || id == ID_BO_BACK)
      {
        m_screen = 0;
        app.markDirty();
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_BO_BG || id == ID_BO_CLOSE)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_DOWN || input.gesture == UiGesture::SWIPE_RIGHT)
    {
      if (m_screen == 1 || m_screen == 3)
      {
        m_screen = 0;
        app.markDirty();
      }
      else app.requestPop(1);
    }
    return UiEventResult::HANDLED;
  }

private:
  void draw_menu(Renderer *r)
  {
    const int CX = 64, CY = 176, CW = 630, CH = 612;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 96, CY + 24, "书籍操作", 20, true, Kk::G_SUB);
    Kk::text_fit(r, 96, CY + 56, CW - 64, m_title, 24, true, Kk::INK);
    Kk::rule_full(r, CX, CY + 104, CW, Kk::G_RULE);

    static const char *kLabels[6] = {"查看详细", "重命名", "删除阅读记录", "移出书架", "清空缓存",
                                     "删除书籍文件"};
    static const int kIds[6] = {ID_BO_INFO, ID_BO_RENAME, ID_BO_CLEAR_PROGRESS, ID_BO_REMOVE,
                                ID_BO_CLEAR_CACHE, ID_BO_DELETE};
    for (int i = 0; i < 6; ++i)
    {
      const int ry = CY + 112 + i * 68;
      Kk::text(r, 100, ry + 20, kLabels[i], 24, true, Kk::INK);
      Kk::icon(r, Kk::IC_CHEVRON_R, 668, ry + 34, LCH, Kk::INK);
      if (i < 5) Kk::rule_full(r, CX, ry + 67, CW, Kk::G_RULE);
      g_ui_controls.add(CX, ry, CW, 68, kIds[i], UI_CTL_TAP);
    }
    Kk::button(r, 96, CY + CH - 84, CW - 64, 64, "取消", false);
    g_ui_controls.add(96, CY + CH - 84, CW - 64, 64, ID_BO_CANCEL, UI_CTL_TAP);
  }

  static void fmt_size(uint32_t bytes, char *out, int cap)
  {
    uint32_t kb = (bytes + 1023u) / 1024u;
    if (kb >= 1024u * 1024u) rt_snprintf(out, cap, "%.1f GB", kb / 1048576.0f);
    else if (kb >= 1024u) rt_snprintf(out, cap, "%.1f MB", kb / 1024.0f);
    else rt_snprintf(out, cap, "%u KB", (unsigned)kb);
  }

  /* 书籍详情：路径、大小、格式、作者、章节数、阅读进度。 */
  void draw_info(Renderer *r)
  {
    /* 面板高度留够：路径最多折三行，最后一行不能压到下面的“关闭”按钮。 */
    const int CX = 64, CY = 168, CW = 630, CH = 700;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, 96, CY + 28, "书籍详情", 28, true, Kk::INK);
    Kk::rule_full(r, CX, CY + 84, CW, Kk::G_RULE);

    const int index = find_book_by_path(m_path);
    char meta_title[MAX_TITLE_SIZE] = {0};
    char author[64] = {0};
    if (book_epub_metadata_cached(m_path, meta_title, sizeof(meta_title), author,
                                  sizeof(author)) != 0 ||
        !meta_title[0])
      book_epub_metadata(m_path, meta_title, sizeof(meta_title), author, sizeof(author));
    if (!meta_title[0]) strncpy(meta_title, m_title, sizeof(meta_title) - 1);
    if (!author[0]) strncpy(author, "—", sizeof(author) - 1);

    const char *ext = strrchr(m_path, '.');
    char kind[16] = "—";
    if (ext && ext[1])
    {
      size_t n = 0;
      for (const char *p = ext + 1; *p && n + 1 < sizeof(kind); ++p)
        kind[n++] = (char)(((*p >= 'a' && *p <= 'z') ? *p - 32 : *p));
      kind[n] = 0;
    }

    struct stat st;
    char size[32] = "—";
    if (stat(m_path, &st) == 0) fmt_size((uint32_t)st.st_size, size, sizeof(size));

    char chapters[32] = "未知";
    char progress[32] = "未开始";
    if (index >= 0)
    {
      const EpubListItem &it = epub_list_state.epub_list[index];
      if (it.total_sections > 0) rt_snprintf(chapters, sizeof(chapters), "共 %u 章", (unsigned)it.total_sections);
      if (book_started(it))
      {
        char pct[16];
        book_pct_text(it, pct, sizeof(pct));
        rt_snprintf(progress, sizeof(progress), "已读 %s", pct);
      }
    }

    auto field = [&](int cy, const char *lab, const char *val) {
      Kk::text_mid(r, 96, cy, lab, 20, true, Kk::G_SUB);
      Kk::text_mid_fit(r, 190, cy, 440, val, 22, true, Kk::INK);
    };
    field(CY + 130, "书名", meta_title);
    field(CY + 186, "作者", author);
    field(CY + 242, "格式", kind);
    field(CY + 298, "大小", size);
    field(CY + 354, "章节", chapters);
    field(CY + 410, "进度", progress);

    Kk::text_mid(r, 96, CY + 466, "路径", 20, true, Kk::G_SUB);
    int starts[4], lens[4];
    const int nl = Kk::wrap_lines(r, m_path, CW - 64, 20, false, starts, 3, lens);
    for (int i = 0; i < nl; i++)
    {
      char tmp[192];
      int len = lens[i];
      if (len >= (int)sizeof(tmp)) len = sizeof(tmp) - 1;
      memcpy(tmp, m_path + starts[i], len);
      tmp[len] = 0;
      Kk::text_mid(r, 96, CY + 502 + i * 30, tmp, 20, false, Kk::INK);
    }

    Kk::button(r, 96, CY + CH - 88, CW - 64, 64, "关闭", false);
    g_ui_controls.add(96, CY + CH - 88, CW - 64, 64, ID_BO_BACK, UI_CTL_TAP);
  }

  void draw_confirm(Renderer *r)
  {
    const int CX = 80, CY = 300, CW = 598, CH = 330;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    const char *title = m_action == ID_BO_CLEAR_PROGRESS ? "删除阅读记录" :
                        m_action == ID_BO_REMOVE ? "移出书架" : "删除书籍文件";
    const char *detail = m_action == ID_BO_CLEAR_PROGRESS ? "阅读进度和书签位置会清零，书籍文件保留。" :
                         m_action == ID_BO_REMOVE ? "书籍文件保留在存储卡，手动重新扫描可恢复。" :
                         "书籍文件会从存储卡永久删除，无法恢复。";
    Kk::text(r, 112, CY + 32, title, 28, true, Kk::INK);
    Kk::text_fit(r, 112, CY + 92, CW - 64, m_title, 22, true, Kk::INK);
    Kk::text_fit(r, 112, CY + 140, CW - 64, detail, 20, false, Kk::G_SUB);
    Kk::button(r, 104, CY + CH - 100, 250, 64, "取消", false);
    Kk::button(r, 404, CY + CH - 100, 250, 64, "确定", true);
    g_ui_controls.add(104, CY + CH - 100, 250, 64, ID_BO_BACK, UI_CTL_TAP);
    g_ui_controls.add(404, CY + CH - 100, 250, 64, ID_BO_CONFIRM, UI_CTL_TAP);
  }

  void draw_message(Renderer *r)
  {
    const int CX = 110, CY = 360, CW = 538, CH = 250;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);
    Kk::text(r, CX + 32, CY + 32, "已完成", 28, true, Kk::INK);
    Kk::text_fit(r, CX + 32, CY + 92, CW - 64, m_message, 22, false, Kk::INK);
    Kk::button(r, CX + 32, CY + CH - 88, CW - 64, 64, "关闭", true);
    g_ui_controls.add(CX + 32, CY + CH - 88, CW - 64, 64, ID_BO_CLOSE, UI_CTL_TAP);
  }

  void openRename(UiApp &app)
  {
    const int index = find_book_by_path(m_path);
    if (index < 0) return;
    char meta_title[MAX_TITLE_SIZE] = {0};
    char author[64] = {0};
    const EpubListItem &it = epub_list_state.epub_list[index];
    if (book_epub_metadata(m_path, meta_title, sizeof(meta_title), author, sizeof(author)) != 0 ||
        !meta_title[0])
      strncpy(meta_title, it.title, sizeof(meta_title) - 1);
    char suggested[96];
    build_suggested_book_name(m_path, meta_title, suggested, sizeof(suggested));
    const char *name = strrchr(m_path, '/');
    name = name ? name + 1 : m_path;
    struct stat st;
    const uint32_t size = stat(m_path, &st) == 0 ? (uint32_t)st.st_size : 0;
    app.push(new FileOpsPage(m_path, name, false, size, 3, index, suggested));
  }

  void clearCache()
  {
    const int index = find_book_by_path(m_path);
    if (index >= 0) ui_cover_clear_cache(index);
    pnc_clear_book(m_path);
    inc_clear_book(m_path);
    book_epub_metadata_cache_clear(m_path);
    rt_snprintf(m_message, sizeof(m_message), "封面、整页、插图和书名缓存已清空");
  }

  void applyAction(UiApp &app)
  {
    int index = find_book_by_path(m_path);
    if (index < 0)
    {
      /* 改名之后路径变了：按书名兜底找回同一本书，否则会误报“已不在书架”。 */
      for (int i = 0; i < epub_list_state.num_epubs; ++i)
      {
        if (strcmp(epub_list_state.epub_list[i].title, m_title) != 0) continue;
        strncpy(m_path, epub_list_state.epub_list[i].path, sizeof(m_path) - 1);
        m_path[sizeof(m_path) - 1] = 0;
        index = i;
        break;
      }
    }
    if (index < 0)
    {
      rt_snprintf(m_message, sizeof(m_message), "书籍已不在书架中");
      return;
    }
    if (m_action == ID_BO_CLEAR_PROGRESS)
    {
      EpubListItem &it = epub_list_state.epub_list[index];
      it.current_section = 0;
      it.current_page = 0;
      it.pages_in_current_section = 0;
      it.current_offset = 0;
      it.progress_permille = 0;
      it.total_sections = 0;
      if (g_last_read_index == index) g_last_read_index = -1;
      bookmarks_remove_path(m_path);
      save_reading_progress();
      rt_snprintf(m_message, sizeof(m_message), "阅读记录已删除");
    }
    else if (m_action == ID_BO_REMOVE)
    {
      shelf_ignore_add(m_path);
      remove_book_from_shelf(m_path, false);
      rt_snprintf(m_message, sizeof(m_message), "已移出书架，文件仍保留");
    }
    else
    {
      /* 先清缓存再删文件：封面 / 整页 / 插图 / 元数据缓存跟着书一起走。 */
      ui_cover_clear_cache(index);
      pnc_clear_book(m_path);
      inc_clear_book(m_path);
      book_epub_metadata_cache_clear(m_path);
      if (unlink(m_path) != 0)
      {
        rt_snprintf(m_message, sizeof(m_message), "删除失败，请检查存储卡");
        return;
      }
      shelf_ignore_remove(m_path);
      bookmarks_remove_path(m_path);
      remove_book_from_shelf(m_path, true);
      rt_snprintf(m_message, sizeof(m_message), "书籍文件已删除");
    }
    /* 书架内容变了：整页重画，别让下面那层缓存把旧书架再贴回来。 */
    app.invalidateLowerCache();
    app.markDirty();
  }

  int m_screen = 0;
  int m_action = 0;
  char m_path[MAX_PATH_SIZE] = {0};
  char m_title[MAX_TITLE_SIZE] = {0};
  char m_message[96] = {0};
};

UiPage *make_book_ops_page(int index)
{
  return new BookOpsPage(index);
}

class FilesTab
{
public:
  void invalidate() { m_loaded = false; m_stats_ms = 0; }
  void goHome() { if (m_mode != 0) { m_mode = 0; m_page = 0; } }
  FilesTab() : m_count(0), m_page(0), m_mode(0), m_cat(0), m_stats_ms(0), m_total_kb(0),
               m_free_kb(0), m_no_card(false)
  {
    strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = '\0';
  }

  void enter(UiApp &app)
  {
    (void)app;
    if (!m_loaded) rescan();
    refresh_stats();
  }

  void draw(UiApp &app, Renderer *renderer)
  {
    (void)app;
    if (!m_loaded) rescan();
    ui_gray_begin();
    renderer->set_margin_top(0);
    renderer->set_margin_left(0);
    renderer->set_margin_right(0);
    renderer->set_margin_bottom(0);
    if (m_mode == 0) draw_launcher(renderer);
    else draw_browser(renderer);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)x; (void)y;
    if (id == ID_FILES_BACK)
    {
      if (m_mode == 1 && strcmp(m_path, kFilesRoot) != 0)
      {
        goParentDir();
        app.requestPageSwitch();
        return UiEventResult::HANDLED;
      }
      m_mode = 0;
      app.requestPageSwitch();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_BROWSE)
    {
      m_mode = 1; m_page = 0;
      strncpy(m_path, kFilesRoot, sizeof(m_path) - 1);
      m_path[sizeof(m_path) - 1] = '\0';
      rescan();
      app.requestPageSwitch();
      return UiEventResult::HANDLED;
    }
    if (id >= ID_FILES_CAT_BASE && id < ID_FILES_CAT_BASE + 4)
    {
      m_cat = id - ID_FILES_CAT_BASE;
      m_page = 0;
      rescan();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_PREV || id == ID_FILES_NEXT)
    {
      const int pages = (m_count + FILES_ROWS - 1) / FILES_ROWS;
      if (id == ID_FILES_PREV && m_page > 0) m_page--;
      else if (id == ID_FILES_NEXT && m_page + 1 < pages) m_page++;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_FILES_ALBUM) { app.push(new PageAlbum()); return UiEventResult::HANDLED; }
    if (id == ID_FILES_USB) { ui_usb_mode_request = 1; app.markDirty(); return UiEventResult::HANDLED; }
    if (id == ID_FILES_PAN)
    {
      if (!bluetooth_ui_enabled) bluetooth_pending_toggle = true;
      return UiEventResult::HANDLED;
    }
    if (id >= ID_FILES_ROW_BASE && id < ID_FILES_ROW_BASE + FILES_ROWS)
    {
      int index = m_page * FILES_ROWS + (id - ID_FILES_ROW_BASE);
      if (index >= 0 && index < m_count)
      {
        Entry &e = m_entries[index];
        if (gesture == UiGesture::LONG)
        {
          char full[384];
          joinPath(full, sizeof(full), e.name);
          app.push(new FileOpsPage(full, e.name, e.dir != 0, e.size));
          return UiEventResult::HANDLED;
        }
        if (e.dir) { enterDir(e.name); app.requestPageSwitch(); }
        else
        {
          int n = strlen(e.name);
          const bool is_epub = n > 5 && !strcasecmp(e.name + n - 5, ".epub");
          const bool is_txt = n > 4 && !strcasecmp(e.name + n - 4, ".txt");
          if (is_epub || is_txt)
          {
            char full[256];
            joinPath(full, sizeof(full), e.name);
            openEpub(app, full);
          }
        }
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input)
  {
    (void)app;
    if (m_mode != 1) return UiEventResult::IGNORED;
    if (input.gesture == UiGesture::SWIPE_RIGHT || input.gesture == UiGesture::SWIPE_DOWN)
    {
      if (input.gesture == UiGesture::SWIPE_RIGHT)
      {
        if (strcmp(m_path, kFilesRoot) != 0) goParentDir();
        else m_mode = 0;
        app.requestPageSwitch();
        return UiEventResult::HANDLED;
      }
    }
    int pages = (m_count + FILES_ROWS - 1) / FILES_ROWS;
    if (pages < 1) pages = 1;
    if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < pages) { m_page++; return UiEventResult::HANDLED; }
    if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0) { m_page--; return UiEventResult::HANDLED; }
    return UiEventResult::IGNORED;
  }

private:
  static const int FILES_ROWS = 9;
  static const int MAX_ENTRIES = 96;
  struct Entry
  {
    char name[96];
    uint8_t dir;
    uint32_t size;
  };

  void joinPath(char *out, int cap, const char *name) const
  {
    rt_snprintf(out, cap, "%s/%s", m_path, name);
  }

  static int entry_cmp(const Entry &a, const Entry &b)
  {
    if (a.dir != b.dir) return a.dir ? -1 : 1;
    return strcasecmp(a.name, b.name);
  }

  bool ext_match(const char *name) const
  {
    int n = strlen(name);
    auto endswith = [&](const char *ext) {
      int e = strlen(ext);
      return n >= e && !strcasecmp(name + n - e, ext);
    };
    (void)endswith;
    return true;
  }

  void rescan()
  {
    m_count = 0;
    m_page = 0;
    m_loaded = true;
    DIR *dir = opendir(m_path);
    if (!dir) { m_no_card = true; return; }
    m_no_card = false;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL)
    {
      if (ent->d_name[0] == '.') continue;
      if (m_count >= MAX_ENTRIES) break;
      Entry &e = m_entries[m_count];
      memset(&e, 0, sizeof(e));
      strncpy(e.name, ent->d_name, sizeof(e.name) - 1);
      e.dir = (ent->d_type == DT_DIR) ? 1 : 0;
      if (!e.dir)
      {
        char full[256];
        joinPath(full, sizeof(full), e.name);
        struct stat st;
        if (stat(full, &st) == 0) e.size = (uint32_t)st.st_size;
        if (!ext_match(e.name)) continue;
      }
      m_count++;
    }
    closedir(dir);
    for (int i = 1; i < m_count; i++)
    {
      Entry key = m_entries[i];
      int j = i - 1;
      while (j >= 0 && entry_cmp(m_entries[j], key) > 0) { m_entries[j + 1] = m_entries[j]; j--; }
      m_entries[j + 1] = key;
    }
  }

  void goParentDir()
  {
    const char *slash = strrchr(m_path, '/');
    if (!slash || slash <= m_path) return;
    if (!strncmp(m_path, kFilesRoot, strlen(kFilesRoot)) && (int)(slash - m_path) <= (int)strlen(kFilesRoot))
    {
      strcpy(m_path, kFilesRoot);
    }
    else
    {
      int n = (int)(slash - m_path);
      m_path[n] = 0;
    }
    rescan();
  }

  void enterDir(const char *name)
  {
    char next[160];
    rt_snprintf(next, sizeof(next), "%s/%s", m_path, name);
    strncpy(m_path, next, sizeof(m_path) - 1);
    m_path[sizeof(m_path) - 1] = '\0';
    rescan();
  }

  void openEpub(UiApp &app, const char *full)
  {
    int index = -1;
    for (int i = 0; i < epub_list_state.num_epubs; i++)
      if (!strcmp(epub_list_state.epub_list[i].path, full)) { index = i; break; }
    if (index < 0)
    {
      if (epub_list_state.num_epubs >= MAX_EPUB_LIST_SIZE) return;
      index = epub_list_state.num_epubs++;
      EpubListItem &it = epub_list_state.epub_list[index];
      memset(&it, 0, sizeof(it));
      strncpy(it.path, full, MAX_PATH_SIZE - 1);
      const char *base = strrchr(full, '/');
      base = base ? base + 1 : full;
      size_t title_len = strlen(base);
      if (title_len > 5 && !strcasecmp(base + title_len - 5, ".epub")) title_len -= 5;
      else if (title_len > 4 && !strcasecmp(base + title_len - 4, ".txt")) title_len -= 4;
      if (title_len >= MAX_TITLE_SIZE) title_len = MAX_TITLE_SIZE - 1;
      memcpy(it.title, base, title_len);
      it.title[title_len] = 0;
      if (title_len > 5 && !strcasecmp(base + title_len - 5, ".epub"))
      {
        char meta_title[MAX_TITLE_SIZE] = {0};
        char author[64];
        if (book_epub_metadata_cached(full, meta_title, sizeof(meta_title),
                                      author, sizeof(author)) == 0 && meta_title[0])
        {
          strncpy(it.title, meta_title, MAX_TITLE_SIZE - 1);
          it.title[MAX_TITLE_SIZE - 1] = 0;
        }
      }
      epub_list_state.selected_item = index;
    }
    show_opening_hint(app, epub_list_state.epub_list[index].title);
    app.push(new PageReader(index));
  }

  static void fmt_size(uint32_t kb, char *out, int cap)
  {
    if (kb >= 1024u * 1024u) rt_snprintf(out, cap, "%.1f GB", kb / 1048576.0f);
    else if (kb >= 1024u) rt_snprintf(out, cap, "%.1f MB", kb / 1024.0f);
    else rt_snprintf(out, cap, "%u KB", (unsigned)kb);
  }

  void refresh_stats()
  {
    rt_tick_t now = rt_tick_get_millisecond();
    if (m_stats_ms && now - m_stats_ms < 15000) return;
    m_stats_ms = now;
    struct statfs st;
    memset(&st, 0, sizeof(st));
    if (statfs(kFilesRoot, &st) == 0 && st.f_blocks)
    {
      m_total_kb = (uint32_t)((uint64_t)st.f_blocks * st.f_bsize / 1024);
      m_free_kb = (uint32_t)((uint64_t)st.f_bfree * st.f_bsize / 1024);
    }
    else
    {
      m_total_kb = 0;
      m_free_kb = 0;
    }
  }

  void draw_launcher(Renderer *renderer)
  {
    Renderer *r = renderer;
    Kk::text(r, 40, 56, "文件", 40, true, Kk::INK);

    /* 文件页与设置页共用同一张通栏卡片：上边框一致，下边框贴近底部导航。 */
    const int CARD_Y = PAGE_CARD_Y;
    const int CARD_H = PAGE_CARD_BOTTOM - CARD_Y;
    Kk::panel(r, LX, CARD_Y, LW, CARD_H, 30, Kk::G_CARD);

    /* 存储空间 */
    Kk::text(r, LX + 40, CARD_Y + 18, "存储空间", 22, false, Kk::INK);
    int pct = 0;
    if (m_total_kb)
    {
      const uint32_t used_kb = m_free_kb < m_total_kb ? m_total_kb - m_free_kb : 0;
      char used[32], total[32];
      fmt_size(used_kb, used, sizeof(used));
      fmt_size(m_total_kb, total, sizeof(total));
      char line[64];
      rt_snprintf(line, sizeof(line), "已用 %s", used);
      Kk::text_fit(r, LX + 40, CARD_Y + 54, 460, line, 40, true, Kk::INK);
      rt_snprintf(line, sizeof(line), "共 %s", total);
      Kk::text_mid_r(r, LRV, CARD_Y + 80, line, 22, false, Kk::INK);
      pct = (int)((uint64_t)used_kb * 100 / m_total_kb);
    }
    else
    {
      Kk::text(r, LX + 40, CARD_Y + 54, "存储卡不可用", 40, true, Kk::INK);
    }
    thin_bar(r, LX + 40, CARD_Y + 120, LW - 80, pct, 12);
    g_ui_controls.add(LX, CARD_Y, LW, 160, ID_FILES_BROWSE, UI_CTL_TAP);
    hair_rule(r, LX + 40, CARD_Y + 164, LW - 80);

    /* 浏览文件 / 相册 */
    char nb[48];
    rt_snprintf(nb, sizeof(nb), "%d 项", m_count > 0 ? m_count : 0);
    value_row(r, 334, Kk::LIST_ROW_H, "浏览文件", m_count > 0 ? nb : "", Kk::IC_FILES, ID_FILES_BROWSE);
    hair_rule(r, LX + 40, 404, LW - 80);
    value_row(r, 404, Kk::LIST_ROW_H, "相册", "查看图片", Kk::IC_IMAGE, ID_FILES_ALBUM);
    hair_rule(r, LX + 40, 826, LW - 80);

    /* U 盘模式放到卡片底部 */
    value_row(r, 826, Kk::LIST_ROW_H, "U 盘模式", "连接电脑传输文件", Kk::IC_USB, ID_FILES_USB);
  }

  void draw_browser(Renderer *renderer)
  {
    Renderer *r = renderer;
    Kk::nav_bar(r, "存储卡", ID_FILES_BACK);
    int pages = (m_count + FILES_ROWS - 1) / FILES_ROWS;
    if (pages < 1) pages = 1;
    if (m_page >= pages) m_page = pages - 1;
    if (m_page < 0) m_page = 0;
    if (m_count == 0)
    {
      Kk::text_c(r, Kk::W / 2, 360, m_no_card ? "存储卡不可用" : "这里还没有文件",
                 28, true, Kk::INK);
      return;
    }
    const int rh = Kk::LIST_ROW_H;
    const int LY = 168;
    const int rows = m_count - m_page * FILES_ROWS > FILES_ROWS ? FILES_ROWS : m_count - m_page * FILES_ROWS;
    Kk::panel(r, LX, LY, LW, rh * rows, 30, Kk::G_CARD);
    for (int i = 0; i < rows; i++)
    {
      Entry &e = m_entries[m_page * FILES_ROWS + i];
      const int ry = LY + i * rh;
      const int cy = ry + rh / 2;
      Kk::icon(r, e.dir ? Kk::IC_FILES : Kk::IC_BOOK, LX + 48, cy, 28, Kk::INK);
      char sub[32];
      if (e.dir) rt_snprintf(sub, sizeof(sub), "文件夹");
      else fmt_size((e.size + 1023) / 1024, sub, sizeof(sub));
      Kk::text_mid_fit(r, LX + 86, cy - 13, 500, e.name, 22, true, Kk::INK);
      Kk::text_mid(r, LX + 86, cy + 15, sub, 20, false, Kk::G_MUTE);
      Kk::icon(r, Kk::IC_CHEVRON_R, LRC, cy, LCH, Kk::INK);
      if (i < rows - 1) Kk::rule_full(r, LX, ry + rh - 1, LW, Kk::G_RULE);
      g_ui_controls.add(LX, ry, LW, rh, ID_FILES_ROW_BASE + i, UI_CTL_TAP | UI_CTL_LONG);
    }
    if (pages > 1)
    {
      const int PY = 820, PH = 56;
      Kk::button(r, LX, PY, 220, PH, "上一页", false);
      Kk::button(r, LR - 220, PY, 220, PH, "下一页", false);
      char pg[24];
      rt_snprintf(pg, sizeof(pg), "第 %d / %d 页", m_page + 1, pages);
      Kk::text_mid_c(r, Kk::W / 2, PY + PH / 2, pg, 22, false, Kk::G_MUTE);
      if (m_page > 0) g_ui_controls.add(LX, PY, 220, PH, ID_FILES_PREV, UI_CTL_TAP);
      if (m_page + 1 < pages) g_ui_controls.add(LR - 220, PY, 220, PH, ID_FILES_NEXT, UI_CTL_TAP);
    }
  }

  Entry m_entries[MAX_ENTRIES];
  int m_count;
  int m_page;
  bool m_loaded = false;
  bool m_no_card;
  int m_mode;
  int m_cat;
  rt_tick_t m_stats_ms;
  uint32_t m_total_kb, m_free_kb;
  char m_path[128];
};

// ===========================================================================
// 设置：首页 + 子页（显示与亮度 / 蓝牙与联网 / 锁屏与电源 / 关于本机）
// ===========================================================================
UiPage *make_time_settings_page();
UiPage *make_battery_page();

class SettingsTab
{
public:
  void draw(Renderer *renderer)
  {
    Renderer *r = renderer;
    ui_gray_begin();
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    Kk::text(r, 40, 56, "设置", 40, true, Kk::INK);

    /* 设置项全部用点击进入二级页面，首页不滚动、不做上下翻页。 */
    const int RH = Kk::LIST_ROW_H;
    const int Y1 = 170;
    Kk::text_c(r, Kk::W / 2, 136, "常用", 20, true, Kk::G_SUB);
    rows_card(r, Y1, 4, RH);
    value_row(r, Y1 + RH * 0, RH, "显示与刷新", "阅读 · 书架 · 前光", Kk::IC_SUN, ID_SET_ROW_BASE + 0);
    value_row(r, Y1 + RH * 1, RH, "蓝牙与联网", bluetooth_status_label(), Kk::IC_BT, ID_SET_ROW_BASE + 1);
    int hh = 0, mm = 0;
    time_sync_get_local(nullptr, nullptr, nullptr, &hh, &mm);
    char clock[16];
    rt_snprintf(clock, sizeof(clock), "%02d:%02d", hh, mm);
    value_row(r, Y1 + RH * 2, RH, "日期与时间", clock, Kk::IC_CLOCK, ID_SET_ROW_BASE + 2);
    static const char *lock_styles[4] = {"票根", "书封", "拼贴", "纯色"};
    const int lock_style = ui_settings().lock_style >= 0 && ui_settings().lock_style < 4
                               ? ui_settings().lock_style : 0;
    char lock_value[48];
    rt_snprintf(lock_value, sizeof(lock_value), "%s · %s", lock_styles[lock_style],
                sleep_text(screen_get_timeout_shutdown_minutes()));
    value_row(r, Y1 + RH * 3, RH, "锁屏与电源", lock_value, Kk::IC_LOCK, ID_SET_ROW_BASE + 3);

    const int Y2 = Y1 + RH * 4 + 48;
    Kk::text_c(r, Kk::W / 2, Y2 - 34, "系统", 20, true, Kk::G_SUB);
    rows_card(r, Y2, 2, RH);
    value_row(r, Y2 + RH * 0, RH, "关于本机", "INK601 · BC-601", Kk::IC_INFO, ID_SET_ROW_BASE + 4);
    value_row(r, Y2 + RH * 1, RH, "高级实验", "性能与灰阶调试", Kk::IC_SETTINGS, ID_SET_ROW_BASE + 5);
    Kk::text(r, 84, Y2 + RH * 2 + 24, "点任意一项进入下一页；所有设置都在二级页面里完成。",
             20, false, Kk::G_SUB);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_SET_ROW_BASE + 0) { app.push(new SettingsSubPage(0)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 1) { app.push(new SettingsSubPage(1)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 2) { app.push(make_time_settings_page()); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 3) { app.push(new SettingsSubPage(2)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 4) { app.push(new SettingsSubPage(3)); return UiEventResult::HANDLED; }
    if (id == ID_SET_ROW_BASE + 5) { app.push(new SettingsSubPage(4)); return UiEventResult::HANDLED; }
    return UiEventResult::IGNORED;
  }
};

// ===========================================================================
// RootPage：三个标签页 + 状态栏/标签栏
// ===========================================================================
RootPage::RootPage() : m_tab(0)
{
  m_lib = new LibraryTab();
  m_files = new FilesTab();
  m_settings = new SettingsTab();
}

RootPage::~RootPage()
{
  delete m_lib;
  delete m_files;
  delete m_settings;
}

void RootPage::enter(UiApp &app)
{
  app.resetMargins();
  m_lib->enter(app);
}

void RootPage::onStorageExit()
{
  epub_list_state.is_loaded = false;
  ui_covers_invalidate();
  shelf_scan_start();
  m_lib->invalidate();
  m_files->invalidate();
}

void RootPage::resume(UiApp &app)
{
  /* UiApp::pop() applies the transition after resume(), so pages cannot override it. */
  app.markDirty();
  /* 只有文件操作真正改动了存储卡才刷新书库/文件列表；
   * 关闭快捷面板等普通浮层返回时不重复扫描。 */
  if (s_file_ops_changed)
  {
    s_file_ops_changed = false;
    m_lib->invalidate();
    m_files->invalidate();
  }
  /* 长按菜单里删书 / 移出书架之后：按当前内存里的书库整页重画。
     索引标记保持“已加载”，不会从磁盘把刚删的书再读回来。 */
  if (s_shelf_changed)
  {
    s_shelf_changed = false;
    m_lib->invalidate();
    app.markDirty();
  }
}

void RootPage::switchTab(UiApp &app, int tab)
{
  if (tab < 0) tab = 0;
  if (tab > UiTheme::TAB_COUNT - 1) tab = UiTheme::TAB_COUNT - 1;
  const bool changed = (tab != m_tab);
  const int prev_tab = m_tab;
  m_tab = tab;
  if (tab <= 1)
  {
    m_lib->setShelf(tab == 1);
    m_lib->enter(app);   /* 再次点击当前标签也回到第一页 */
  }
  else if (tab == 2)
  {
    if (changed) m_files->enter(app);
    else m_files->goHome();
  }
  /* 切回主页 / 回到书库首页同样强制全刷 */
  app.requestPageSwitch(tab >= prev_tab ? 1 : -1);   /* 切到右侧标签向后翻，左侧向前翻 */
  app.markDirty();
}

void RootPage::draw(UiApp &app, Renderer *renderer)
{
  renderer->set_margin_top(0);
  renderer->set_margin_left(0);
  renderer->set_margin_right(0);
  renderer->set_margin_bottom(0);
  Kk::page_background(renderer);
  if (s_covers_dirty) { s_covers_dirty = 0; ui_covers_invalidate(); }

  switch (m_tab)
  {
  case 0: m_lib->setShelf(false); m_lib->draw(app, renderer); break;
  case 1: m_lib->setShelf(true); m_lib->draw(app, renderer); break;
  case 2: m_files->draw(app, renderer); break;
  default: m_settings->draw(renderer); break;
  }

  ui_gray_end();
  ui_draw_chrome(renderer, m_tab);
  for (int i = 0; i < UiTheme::TAB_COUNT; i++)
  {
    int x, y, w, h;
    ui_get_bottom_nav_rect(i, x, y, w, h);
    g_ui_controls.add(x, y, w, h, ID_NAV_BASE + i, UI_CTL_TAP);
  }
}

UiEventResult RootPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  if (id >= ID_NAV_BASE && id < ID_NAV_BASE + UiTheme::TAB_COUNT)
  {
    switchTab(app, id - ID_NAV_BASE);
    return UiEventResult::HANDLED;
  }
  switch (m_tab)
  {
  case 0:
  case 1: return m_lib->onControl(app, id, gesture, x, y);
  case 2: return m_files->onControl(app, id, gesture, x, y);
  default: return m_settings->onControl(app, id, gesture, x, y);
  }
}

UiEventResult RootPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_DOWN && input.start_y < Kk::STATUS_H + 20)
  {
    app.push(new QuickPanelPage());
    return UiEventResult::HANDLED;
  }
  UiEventResult own = UiEventResult::IGNORED;
  switch (m_tab)
  {
  case 0:
  case 1: own = m_lib->onInput(app, input); break;
  case 2: own = m_files->onInput(app, input); break;
  default: break;
  }
  if (own != UiEventResult::IGNORED) return own;
  if (input.gesture == UiGesture::SWIPE_LEFT) { switchTab(app, m_tab + 1); return UiEventResult::HANDLED; }
  if (input.gesture == UiGesture::SWIPE_RIGHT) { switchTab(app, m_tab - 1); return UiEventResult::HANDLED; }
  return UiEventResult::IGNORED;
}

// ===========================================================================
// 设置子页里的“二选一”小弹窗：风格参考电源弹窗，但尺寸和字号更紧凑
// ===========================================================================
class SettingsChoicePage : public UiPage
{
public:
  explicit SettingsChoicePage(int kind) : m_kind(kind) {}
  const char *name() const override { return "settings-choice"; }
  bool fastRefresh() const override { return true; }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    ui_gray_begin();
    const int W = Kk::W, H = Kk::H;
    ui_dither_mask(r, 0, 0, W, H);
    g_ui_controls.add(0, 0, W, H, ID_CHOICE_BG, UI_CTL_TAP);

    const int CX = (m_kind == 0) ? 129 : 79, CW = (m_kind == 0) ? 500 : 600;
    const char *labels[kRefreshModeCount];
    int count;
    int selected;
    if (m_kind == 0)
    {
      labels[0] = "灰阶面板";
      labels[1] = "纯黑白色";
      count = 2;
      selected = ui_settings().theme ? 1 : 0;
    }
    else
    {
      /* 与设置行共用 kRefreshModes：行上显示的三态都能在这里选到 */
      for (int i = 0; i < kRefreshModeCount; i++) labels[i] = kRefreshModes[i].name;
      count = kRefreshModeCount;
      selected = refresh_mode_index();
    }
    /* One line under each option, same wording as the note on the settings page. */
    const char *descs[kRefreshModeCount] = {
        "最快。先刷成纯黑白，停手后补一次，字会先粗后细",
        "推荐。一次刷出完整灰阶，文字边缘细致，约每 40 页清一次残影",
        "最稳。所有刷新都用原厂波形，出现残影或显示异常时选用"};
    const int oh = (m_kind == 0) ? 64 : 88;
    /* 高度随选项数变化，弹窗中线固定在 y=493（与两选项时完全一致的位置） */
    const int CH = 100 + count * (oh + 12) + 74;
    const int CY = 493 - CH / 2;
    Kk::fill(r, CX, CY, CW, CH, 16, Kk::PAPER);
    if (Kk::themeBw()) ui_round_stroke(r, CX, CY, CW, CH, 16, 2, Kk::INK);

    const char *title = (m_kind == 0) ? "界面主题" : "刷新模式";
    const char *sub = (m_kind == 0) ? "选择系统界面使用的配色主题"
                                    : "选择阅读与界面的翻页刷新方式";
    Kk::text(r, CX + 32, CY + 26, title, 28, true, Kk::INK);
    Kk::text(r, CX + 32, CY + 62, sub, 18, false, Kk::G_SUB);

    const int ox = CX + 32, ow = CW - 64;
    for (int i = 0; i < count; i++)
    {
      const int oy = CY + 100 + i * (oh + 12);
      const bool sel = (i == selected);
      if (sel)
      {
        Kk::fill(r, ox, oy, ow, oh, 16, Kk::G_ACCENT);
      }
      else
      {
        Kk::fill(r, ox, oy, ow, oh, 16, Kk::PAPER);
        ui_round_stroke(r, ox, oy, ow, oh, 16, 2, Kk::INK);
      }
      if (sel)
        Kk::text_crisp(r, ox + 22, oy + 20, labels[i], 22, true, Kk::PAPER);
      else
        Kk::text(r, ox + 22, oy + 20, labels[i], 22, true, Kk::INK);
      if (m_kind != 0)
        Kk::text_fit(r, ox + 22, oy + 52, ow - 64, descs[i], 17, false, sel ? Kk::PAPER : Kk::G_SUB);
      if (sel) Kk::icon(r, Kk::IC_CHECK, ox + ow - 30, oy + 22, 20, Kk::PAPER);
      g_ui_controls.add(ox, oy, ow, oh, ID_CHOICE_OPT_BASE + i, UI_CTL_TAP);
    }
    Kk::text_c(r, W / 2, CY + CH - 58, "取消", 20, false, Kk::G_MUTE);
    g_ui_controls.add(ox, CY + CH - 70, ow, 52, ID_CHOICE_CANCEL, UI_CTL_TAP);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_CHOICE_BG || id == ID_CHOICE_CANCEL)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    const int count = (m_kind == 0) ? 2 : kRefreshModeCount;
    if (id >= ID_CHOICE_OPT_BASE && id < ID_CHOICE_OPT_BASE + count)
    {
      const int pick = id - ID_CHOICE_OPT_BASE;
      if (m_kind == 0)
      {
        ui_settings().theme = pick ? 1 : 0;
        Kk::setTheme(ui_settings().theme);
        ui_settings_save_deferred();
        app.requestFullRefresh();
      }
      else
      {
        const RefreshModeItem &mode = kRefreshModes[pick];
        ui_settings().official_refresh = mode.official ? 1 : 0;
        ui_board_epd_set_official_only(ui_settings().official_refresh);
        /* 官方只切波形开关；极速黑白 / 灰阶才改全刷周期 */
        if (!mode.official && screen_get_full_refresh_period() != mode.period)
        {
          screen_set_full_refresh_period(mode.period);
          ui_board_epd_set_full_refresh_period(mode.period);
        }
        ui_settings_save_deferred();
      }
      app.requestPop(1);
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_DOWN)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  int m_kind;
};

// ===========================================================================
// 时区选择
// ===========================================================================
namespace
{

struct TzOption { int minutes; const char *label; };
const TzOption kTimezones[] = {
    {-480, "UTC-8  太平洋时间"},
    {-300, "UTC-5  纽约"},
    {0,    "UTC+0  伦敦"},
    {60,   "UTC+1  柏林"},
    {180,  "UTC+3  莫斯科"},
    {330,  "UTC+5:30  印度"},
    {480,  "UTC+8  北京"},
    {540,  "UTC+9  东京"},
    {600,  "UTC+10  悉尼"},
    {720,  "UTC+12  奥克兰"},
};
const int kTimezoneCount = sizeof(kTimezones) / sizeof(kTimezones[0]);

class TimezonePage : public UiPage
{
public:
  const char *name() const override { return "timezone"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0); r->set_margin_left(0);
    r->set_margin_right(0); r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "时区", ID_TZ_BACK);
    const int sel = ui_settings().tz_min;
    for (int i = 0; i < kTimezoneCount; i++)
    {
      const int y = 168 + i * 70;
      const bool on = (kTimezones[i].minutes == sel);
      if (on)
      {
        Kk::fill(r, LX, y + 3, LW, 64, 16, Kk::INK);
        Kk::text_crisp(r, LX + 32, y + 35 - 22 * 3 / 4, kTimezones[i].label, 22, true, Kk::PAPER);
        Kk::icon(r, Kk::IC_CHECK, LR - 32, y + 35, 22, Kk::PAPER);
      }
      else
      {
        Kk::text_mid(r, LX + 32, y + 35, kTimezones[i].label, 22, false, Kk::INK);
        Kk::rule_full(r, LX, y + 69, LW, Kk::G_RULE);
      }
      g_ui_controls.add(LX, y + 3, LW, 64, ID_TZ_ROW_BASE + i, UI_CTL_TAP);
    }
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_TZ_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id >= ID_TZ_ROW_BASE && id < ID_TZ_ROW_BASE + kTimezoneCount)
    {
      ui_settings().tz_min = kTimezones[id - ID_TZ_ROW_BASE].minutes;
      ui_settings_save_deferred();
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }
};

// ===========================================================================
// 日历工具：每月天数 / 星期（0=周日）
// ===========================================================================
int days_in_month(int y, int mo)
{
  static const int md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (mo == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
  return md[mo - 1];
}

int day_of_week(int y, int mo, int d)
{
  static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (mo < 3) y -= 1;
  return (y + y / 4 - y / 100 + y / 400 + t[mo - 1] + d) % 7;
}

const int kYearMin = 2020, kYearMax = 2099;

// ===========================================================================
// 日期选择：月历网格，点一天即生效。点标题逐级进入选月、选年。
// ===========================================================================
class DatePickerPage : public UiPage
{
public:
  const char *name() const override { return "date-picker"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    int h, mi;
    time_sync_get_local(&m_y, &m_mo, &m_d, &h, &mi);
    m_today_y = m_y; m_today_mo = m_mo; m_today_d = m_d;
    m_mode = 0;
    m_year_page = (m_y - kYearMin) / 16;
    app.requestFullRefresh();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0); r->set_margin_left(0);
    r->set_margin_right(0); r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "设置日期", ID_DP_BACK);

    char title[48];
    if (m_mode == 0) rt_snprintf(title, sizeof(title), "%d年%d月", m_y, m_mo);
    else if (m_mode == 1) rt_snprintf(title, sizeof(title), "%d年", m_y);
    else
    {
      const int lo = kYearMin + m_year_page * 16;
      int hi = lo + 15; if (hi > kYearMax) hi = kYearMax;
      rt_snprintf(title, sizeof(title), "%d - %d", lo, hi);
    }
    Kk::icon_button(r, 75, 186, 64, Kk::IC_CHEVRON_L, Kk::CHEVRON_SIZE);
    Kk::icon_button(r, 683, 186, 64, Kk::IC_CHEVRON_R, Kk::CHEVRON_SIZE);
    Kk::text_mid_c(r, 379, 186, title, 28, true, Kk::INK);
    if (m_mode < 2)
    {
      const int tw = Kk::text_width(r, title, 28, true);
      Kk::icon(r, Kk::IC_CHEVRON_D, 379 + tw / 2 + 24, 186, 18, Kk::INK);
      g_ui_controls.add(180, 154, 398, 64, ID_DP_TITLE, UI_CTL_TAP);
    }
    g_ui_controls.add(43, 154, 64, 64, ID_DP_PREV, UI_CTL_TAP);
    g_ui_controls.add(651, 154, 64, 64, ID_DP_NEXT, UI_CTL_TAP);

    if (m_mode == 0) drawDays(r);
    else if (m_mode == 1) drawMonths(r);
    else drawYears(r);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_DP_BACK) return goBack(app);
    if (id == ID_DP_PREV || id == ID_DP_NEXT)
    {
      const int dir = (id == ID_DP_NEXT) ? 1 : -1;
      if (m_mode == 0)
      {
        m_mo += dir;
        if (m_mo < 1) { m_mo = 12; m_y -= 1; }
        if (m_mo > 12) { m_mo = 1; m_y += 1; }
        if (m_y < kYearMin) { m_y = kYearMin; m_mo = 1; }
        if (m_y > kYearMax) { m_y = kYearMax; m_mo = 12; }
      }
      else if (m_mode == 1)
      {
        m_y += dir;
        if (m_y < kYearMin) m_y = kYearMin;
        if (m_y > kYearMax) m_y = kYearMax;
      }
      else
      {
        m_year_page += dir;
        if (m_year_page < 0) m_year_page = 0;
        if (m_year_page > (kYearMax - kYearMin) / 16) m_year_page = (kYearMax - kYearMin) / 16;
      }
      if (m_d > days_in_month(m_y, m_mo)) m_d = days_in_month(m_y, m_mo);
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_DP_TITLE)
    {
      if (m_mode < 2)
      {
        m_mode += 1;
        if (m_mode == 2) m_year_page = (m_y - kYearMin) / 16;
        app.requestPageSwitch();
        app.markDirty();
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_DP_TODAY)
    {
      int h, mi;
      time_sync_get_local(&m_y, &m_mo, &m_d, &h, &mi);
      m_mode = 0;
      app.requestPageSwitch();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id >= ID_DP_DAY_BASE && id < ID_DP_DAY_BASE + 42)
    {
      const int d = id - ID_DP_DAY_BASE + 1;
      if (d <= days_in_month(m_y, m_mo))
      {
        int yy, mm, dd, h, mi;
        time_sync_get_local(&yy, &mm, &dd, &h, &mi);
        time_sync_set_manual(m_y, m_mo, d, h, mi);
        app.requestPop(1);
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_DP_MONTH_BASE && id < ID_DP_MONTH_BASE + 12)
    {
      m_mo = id - ID_DP_MONTH_BASE + 1;
      if (m_d > days_in_month(m_y, m_mo)) m_d = days_in_month(m_y, m_mo);
      m_mode = 0;
      app.requestPageSwitch();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id >= ID_DP_YEAR_BASE && id < ID_DP_YEAR_BASE + 16)
    {
      const int yy = kYearMin + m_year_page * 16 + (id - ID_DP_YEAR_BASE);
      if (yy <= kYearMax)
      {
        m_y = yy;
        if (m_d > days_in_month(m_y, m_mo)) m_d = days_in_month(m_y, m_mo);
        m_mode = 1;
        app.requestPageSwitch();
        app.markDirty();
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
      return goBack(app);
    return UiEventResult::IGNORED;
  }

private:
  UiEventResult goBack(UiApp &app)
  {
    if (m_mode > 0)
    {
      m_mode -= 1;
      app.requestPageSwitch();
      app.markDirty();
    }
    else app.requestPop(1);
    return UiEventResult::HANDLED;
  }

  void drawDays(Renderer *r)
  {
    static const char *wd[7] = {"日", "一", "二", "三", "四", "五", "六"};
    const int cw = 96, x0 = 43, top = 306, ch = 92;
    for (int i = 0; i < 7; i++)
      Kk::text_mid_c(r, x0 + cw * i + cw / 2, 268, wd[i], 20, false, Kk::G_SUB);
    const int lead = day_of_week(m_y, m_mo, 1);
    const int dim = days_in_month(m_y, m_mo);
    for (int d = 1; d <= dim; d++)
    {
      const int cell = lead + d - 1;
      const int gx = x0 + cw * (cell % 7), gy = top + ch * (cell / 7);
      const int cx = gx + cw / 2, cy = gy + ch / 2;
      char nb[8];
      rt_snprintf(nb, sizeof(nb), "%d", d);
      const bool sel = (d == m_d);
      const bool today = (m_y == m_today_y && m_mo == m_today_mo && d == m_today_d);
      if (sel)
      {
        r->fill_circle(cx, cy, 38, Kk::INK);
        Kk::text_mid_crisp_c(r, cx, cy, nb, 24, true, Kk::PAPER);
      }
      else
      {
        if (today)
        {
          r->fill_circle(cx, cy, 38, Kk::INK);
          r->fill_circle(cx, cy, 35, Kk::pageBg());
        }
        Kk::text_mid_c(r, cx, cy, nb, 24, today, Kk::INK);
      }
      g_ui_controls.add(gx, gy, cw, ch, ID_DP_DAY_BASE + d - 1, UI_CTL_TAP);
    }
    Kk::button(r, 44, 906, 670, 56, "回到今天", false);   /* standard button height */
    g_ui_controls.add(44, 906, 670, 56, ID_DP_TODAY, UI_CTL_TAP);
  }

  void drawMonths(Renderer *r)
  {
    const int cw = 223, ch = 118, x0 = 44, top = 306;
    for (int i = 0; i < 12; i++)
    {
      const int x = x0 + (i % 3) * cw, y = top + (i / 3) * ch;
      char lb[12];
      rt_snprintf(lb, sizeof(lb), "%d月", i + 1);
      if (i + 1 == m_mo)
      {
        Kk::fill(r, x + 12, y + 12, cw - 24, ch - 24, 16, Kk::INK);
        Kk::text_mid_crisp_c(r, x + cw / 2, y + ch / 2, lb, 26, true, Kk::PAPER);
      }
      else
      {
        Kk::text_mid_c(r, x + cw / 2, y + ch / 2, lb, 26, false, Kk::INK);
      }
      g_ui_controls.add(x, y, cw, ch, ID_DP_MONTH_BASE + i, UI_CTL_TAP);
    }
  }

  void drawYears(Renderer *r)
  {
    const int cw = 167, ch = 118, x0 = 44, top = 306;
    for (int i = 0; i < 16; i++)
    {
      const int yy = kYearMin + m_year_page * 16 + i;
      if (yy > kYearMax) break;
      const int x = x0 + (i % 4) * cw, y = top + (i / 4) * ch;
      char lb[12];
      rt_snprintf(lb, sizeof(lb), "%d", yy);
      if (yy == m_y)
      {
        Kk::fill(r, x + 10, y + 12, cw - 20, ch - 24, 16, Kk::INK);
        Kk::text_mid_crisp_c(r, x + cw / 2, y + ch / 2, lb, 26, true, Kk::PAPER);
      }
      else
      {
        Kk::text_mid_c(r, x + cw / 2, y + ch / 2, lb, 26, false, Kk::INK);
      }
      g_ui_controls.add(x, y, cw, ch, ID_DP_YEAR_BASE + i, UI_CTL_TAP);
    }
  }

  int m_y = 2026, m_mo = 1, m_d = 1;
  int m_today_y = 2026, m_today_mo = 1, m_today_d = 1;
  int m_mode = 0;        // 0 选日 1 选月 2 选年
  int m_year_page = 0;
};

// ===========================================================================
// 时间选择：数字键盘，从左到右输入 4 位（HHMM），逐位限制范围。
// ===========================================================================
class TimePickerPage : public UiPage
{
public:
  const char *name() const override { return "time-picker"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    m_len = 0;
    m_buf[0] = 0;
    app.requestFullRefresh();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0); r->set_margin_left(0);
    r->set_margin_right(0); r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "设置时间", ID_TP_BACK);

    int yy, mo, dd, hh, mi;
    time_sync_get_local(&yy, &mo, &dd, &hh, &mi);
    char cur[40];
    rt_snprintf(cur, sizeof(cur), "当前 %02d:%02d", hh, mi);
    Kk::text_mid_c(r, 379, 190, cur, 22, false, Kk::G_SUB);

    const int cxs[4] = {244, 318, 440, 514};
    for (int i = 0; i < 4; i++)
    {
      if (i < m_len)
      {
        char s[2] = {m_buf[i], 0};
        Kk::text_mid_c(r, cxs[i], 292, s, 64, true, Kk::INK);
      }
      else
      {
        Kk::text_mid_c(r, cxs[i], 292, "-", 64, true, Kk::G_RULE);
      }
    }
    Kk::text_mid_c(r, 379, 288, ":", 64, true, Kk::INK);
    if (m_len == 4) Kk::text_mid_c(r, 379, 372, "点完成生效", 20, false, Kk::G_SUB);
    else Kk::text_mid_c(r, 379, 372, "依次输入4位数字，如 0930 表示 9:30", 20, false, Kk::G_SUB);

    const int kx[3] = {44, 278, 512}, kw = 202, kh = 104;
    const int ky[4] = {420, 540, 660, 780};
    const char *keys[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "清除", "0", "删除"};
    for (int i = 0; i < 12; i++)
    {
      const int x = kx[i % 3], y = ky[i / 3];
      Kk::fill(r, x, y, kw, kh, 16, Kk::PAPER);
      if (Kk::themeBw()) Kk::outline(r, x, y, kw, kh, 16, Kk::HAIR);
      int kid;
      if (i == 9) kid = ID_TP_CLEAR;
      else if (i == 11) kid = ID_TP_DEL;
      else kid = ID_TP_KEY_BASE + ((i == 10) ? 0 : i + 1);
      const bool word = (i == 9 || i == 11);
      Kk::text_mid_c(r, x + kw / 2, y + kh / 2, keys[i], word ? 24 : 32, true, Kk::INK);
      g_ui_controls.add(x, y, kw, kh, kid, UI_CTL_TAP);
    }
    Kk::button(r, 44, 908, 670, 88, "完成", m_len == 4);
    g_ui_controls.add(44, 908, 670, 88, ID_TP_OK, UI_CTL_TAP);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_TP_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id >= ID_TP_KEY_BASE && id <= ID_TP_KEY_BASE + 9)
    {
      const int digit = id - ID_TP_KEY_BASE;
      if (m_len < 4)
      {
        bool allow = true;
        if (m_len == 0 && digit > 2) allow = false;
        if (m_len == 1 && m_buf[0] == '2' && digit > 3) allow = false;
        if (m_len == 2 && digit > 5) allow = false;
        if (allow)
        {
          m_buf[m_len++] = (char)('0' + digit);
          m_buf[m_len] = 0;
          app.markDirty();
        }
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_TP_DEL)
    {
      if (m_len > 0) { m_buf[--m_len] = 0; app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    if (id == ID_TP_CLEAR)
    {
      m_len = 0; m_buf[0] = 0; app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_TP_OK)
    {
      if (m_len == 4)
      {
        const int hh = (m_buf[0] - '0') * 10 + (m_buf[1] - '0');
        const int mm = (m_buf[2] - '0') * 10 + (m_buf[3] - '0');
        int yy, mo, dd, h, mi;
        time_sync_get_local(&yy, &mo, &dd, &h, &mi);
        time_sync_set_manual(yy, mo, dd, hh, mm);
        app.requestPop(1);
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  char m_buf[5] = {0};
  int m_len = 0;
};

// ===========================================================================
// 日期与时间：自动校时 / 时区 / 手动设置
// ===========================================================================
class TimeSettingsPage : public UiPage
{
public:
  const char *name() const override { return "time-settings"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    m_last_sync_state = -1;
    m_last_min = -1;
    app.requestFullRefresh();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0); r->set_margin_left(0);
    r->set_margin_right(0); r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "日期与时间", ID_TIME_BACK);

    UiSettingsData &s = ui_settings();
    Kk::panel(r, LX, 168, LW, LROW * 3, 30, Kk::G_CARD);
    auto row = [&](int y, const char *label, const char *value, bool chevron,
                   int id, int toggle_state, bool rule, bool reserve_chev = false) {
      const int cy = y + LROW / 2;
      Kk::text_mid(r, LTX, cy, label, 22, true, Kk::INK);
      if (toggle_state >= 0) Kk::toggle(r, LRV, cy, toggle_state != 0);
      else
      {
        if (value && value[0])
          text_mid_right_fit(r, (chevron || reserve_chev) ? LRV_CH : LRV, cy, 400, value,
                             22, false, Kk::G_MUTE);
        if (chevron) Kk::icon(r, Kk::IC_CHEVRON_R, LRC, cy, LCH, Kk::INK);
      }
      if (rule) Kk::rule_full(r, LX, y + LROW - 1, LW, Kk::G_RULE);
      g_ui_controls.add(LX, y, LW, LROW, id, UI_CTL_TAP);
    };
    row(168, "自动同步时间", nullptr, false, ID_TIME_AUTO, s.time_auto ? 1 : 0, true);
    char tz[40];
    time_sync_tz_label(s.tz_min, tz, sizeof(tz));
    row(168 + LROW, "时区", tz, true, ID_TIME_TZ, -1, true);
    row(168 + LROW * 2, "立即同步", time_sync_status_text(), false, ID_TIME_SYNC, -1, false, true);

    int yy, mo, dd, hh, mi;
    time_sync_get_local(&yy, &mo, &dd, &hh, &mi);
    const int card2_y = 168 + LROW * 3 + 24;
    Kk::panel(r, LX, card2_y, LW, LROW * 2, 30, Kk::G_CARD);
    char db[32], tb[16];
    rt_snprintf(db, sizeof(db), "%d-%02d-%02d", yy, mo, dd);
    rt_snprintf(tb, sizeof(tb), "%02d:%02d", hh, mi);
    row(card2_y, "日期", db, true, ID_TIME_DATE, -1, true);
    row(card2_y + LROW, "时间", tb, true, ID_TIME_TIME, -1, false);
    Kk::text(r, LX + 32, card2_y + LROW * 2 + 16, "点日期或时间进行修改，开启自动同步后联网会再次校准。", 20, false, Kk::G_SUB);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    UiSettingsData &s = ui_settings();
    if (id == ID_TIME_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id == ID_TIME_AUTO)
    {
      s.time_auto = s.time_auto ? 0 : 1;
      ui_settings_save_deferred();
      if (s.time_auto) time_sync_request();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_TIME_TZ) { app.push(new TimezonePage()); return UiEventResult::HANDLED; }
    if (id == ID_TIME_SYNC) { time_sync_request(); app.markDirty(); return UiEventResult::HANDLED; }

    if (id == ID_TIME_DATE) { app.push(new DatePickerPage()); return UiEventResult::HANDLED; }
    if (id == ID_TIME_TIME) { app.push(new TimePickerPage()); return UiEventResult::HANDLED; }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  void onPoll(UiApp &app) override
  {
    const int st = time_sync_state();
    if (st != m_last_sync_state)
    {
      m_last_sync_state = st;
      app.markDirty();
    }
    int yy, mo, dd, hh, mi;
    time_sync_get_local(&yy, &mo, &dd, &hh, &mi);
    if (mi != m_last_min)
    {
      m_last_min = mi;
      app.markDirty();
    }
  }

private:
  int m_last_sync_state = -1;
  int m_last_min = -1;
};

// ===========================================================================
// 蓝牙传文件（SPP 接收状态）
// ===========================================================================
class BtFilePage : public UiPage
{
public:
  const char *name() const override { return "bt-file"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    m_last_state = -1;
    m_last_received = 0;
    app.requestFullRefresh();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0); r->set_margin_left(0);
    r->set_margin_right(0); r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "蓝牙传文件", ID_BTF_BACK);

    Kk::panel(r, LX, 168, LW, 84, 30, Kk::G_CARD);
    Kk::text(r, LTX, 168 + 42 - 17, "允许接收", 22, true, Kk::INK);
    Kk::toggle(r, LRV, 168 + 42, bt_file_enabled() != 0);
    g_ui_controls.add(LX, 168, LW, 84, ID_BTF_TOGGLE, UI_CTL_TAP);

    Kk::panel(r, LX, 292, LW, 252, 30, Kk::G_CARD);
    static const char *kStates[4] = {"等待连接", "正在接收", "已完成", "失败"};
    int st = bt_file_state();
    if (st < 0 || st > 3) st = 0;
    Kk::text(r, LTX, 292 + 42 - 17, "状态", 22, true, Kk::INK);
    Kk::text_r(r, LRV, 292 + 42 - 17, kStates[st], 22, false, Kk::G_MUTE);
    Kk::rule_full(r, LX, 292 + 83, LW, Kk::G_RULE);

    Kk::text(r, LTX, 376 + 42 - 17, "文件", 22, true, Kk::INK);
    const char *fn = bt_file_name();
    Kk::text_fit(r, LX + 168, 376 + 42 - 17, LW - 208, (fn && fn[0]) ? fn : "—", 22, false, Kk::G_MUTE);
    Kk::rule_full(r, LX, 376 + 83, LW, Kk::G_RULE);

    Kk::text(r, LTX, 460 + 25 - 17, "进度", 22, true, Kk::INK);
    const uint32_t total = bt_file_total(), got = bt_file_received();
    const int pct = total ? (int)((uint64_t)got * 100 / total) : 0;
    char pb[40];
    if (total)
      rt_snprintf(pb, sizeof(pb), "%u%%  %u / %u KB", (unsigned)pct,
                  (unsigned)(got / 1024), (unsigned)(total / 1024));
    else rt_snprintf(pb, sizeof(pb), "—");
    Kk::text_r(r, LRV, 460 + 25 - 17, pb, 20, false, Kk::G_MUTE);
    Kk::progress(r, LTX, 460 + 52, LW - 80, 12, pct);

    Kk::text(r, LTX, 580, bt_file_status_text(), 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 632, "在手机或电脑上通过蓝牙串口（SPP）发送文件。", 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 668, "服务名 INK601-File，文件保存到存储卡 Bluetooth 目录。", 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 704, "电脑端可用 tools/bt_send_file.py 发送。", 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 740, "书籍传完后自动出现在书架。", 20, false, Kk::G_SUB);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_BTF_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id == ID_BTF_TOGGLE)
    {
      bt_file_set_enabled(bt_file_enabled() ? 0 : 1);
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  void onPoll(UiApp &app) override
  {
    const int st = bt_file_state();
    const uint32_t got = bt_file_received();
    if (st != m_last_state || (st == 1 && got - m_last_received >= 64 * 1024))
    {
      m_last_state = st;
      m_last_received = got;
      app.markDirty();
    }
  }

private:
  int m_last_state = -1;
  uint32_t m_last_received = 0;
};

// ===========================================================================
// 无线传书（HTTP 上传服务状态）
// ===========================================================================
class WebUploadPage : public UiPage
{
public:
  const char *name() const override { return "web-up"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    m_last_state = -1; m_last_rx = 0;
    app.requestFullRefresh();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0); r->set_margin_left(0);
    r->set_margin_right(0); r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "无线传书", ID_WEB_BACK);

    Kk::panel(r, LX, 168, LW, 84, 30, Kk::G_CARD);
    Kk::text(r, LTX, 168 + 42 - 17, "开启服务", 22, true, Kk::INK);
    Kk::toggle(r, LRV, 168 + 42, web_upload_want() != 0);
    g_ui_controls.add(LX, 168, LW, 84, ID_WEB_TOGGLE, UI_CTL_TAP);

    Kk::panel(r, LX, 292, LW, 252, 30, Kk::G_CARD);
    Kk::text(r, LTX, 292 + 42 - 17, "网址", 22, true, Kk::INK);
    Kk::text_r(r, LRV, 292 + 42 - 17, web_upload_running() ? web_upload_url() : "未开启",
               20, false, Kk::G_MUTE);
    Kk::rule_full(r, LX, 292 + 83, LW, Kk::G_RULE);

    Kk::text(r, LTX, 376 + 42 - 17, "状态", 22, true, Kk::INK);
    Kk::text_r(r, LRV, 376 + 42 - 17, web_upload_status(), 22, false, Kk::G_MUTE);
    Kk::rule_full(r, LX, 376 + 83, LW, Kk::G_RULE);

    Kk::text(r, LTX, 460 + 25 - 17, "进度", 22, true, Kk::INK);
    const uint32_t total = web_upload_total(), got = web_upload_rx();
    const int pct = total ? (int)((uint64_t)got * 100 / total) : 0;
    char pb[48];
    if (total)
      rt_snprintf(pb, sizeof(pb), "%u%%  %u / %u KB", (unsigned)pct,
                  (unsigned)(got / 1024), (unsigned)(total / 1024));
    else rt_snprintf(pb, sizeof(pb), "已收 %d 个文件", web_upload_file_count());
    Kk::text_r(r, LRV, 460 + 25 - 17, pb, 20, false, Kk::G_MUTE);
    Kk::progress(r, LTX, 460 + 52, LW - 80, 12, pct);

    const char *ln = web_upload_last_name();
    Kk::text(r, LTX, 580, (ln && ln[0]) ? ln : "尚未接收文件", 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 632, "先开启蓝牙联网，再在手机或电脑浏览器打开上方网址。", 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 668, "选择或拖入文件即可上传，书籍传完自动出现在书架。", 20, false, Kk::G_SUB);
    Kk::text(r, LTX, 704, "文件保存到存储卡 Bluetooth 目录，传输时请保持网页打开。", 20, false, Kk::G_SUB);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_WEB_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id == ID_WEB_TOGGLE)
    {
      if (web_upload_want()) web_upload_stop(); else web_upload_start();
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  void onPoll(UiApp &app) override
  {
    const int st = web_upload_state();
    const uint32_t got = web_upload_rx();
    if (st != m_last_state || (st == 2 && got - m_last_rx >= 64 * 1024))
    {
      m_last_state = st; m_last_rx = got;
      app.markDirty();
    }
  }

private:
  int m_last_state = -1;
  uint32_t m_last_rx = 0;
};

// ===========================================================================
// 蓝牙设备：当前连接 / 断开 / 切换已配对 / 主动搜索
// ===========================================================================
void bt_fmt_mac(const uint8_t m[6], char *out, int cap)
{
  rt_snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X",
              m[5], m[4], m[3], m[2], m[1], m[0]);
}

class BtDevicePage : public UiPage
{
public:
  const char *name() const override { return "bt-device"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    m_tab = 0;
    m_scan_page = 0;
    m_scan_err = false;
    m_sig = 0;
    m_sig_valid = false;
    m_last_conn_key = conn_key();
    refreshBonded();
    app.requestFullRefresh();
  }

  void leave(UiApp &app) override
  {
    (void)app;
    /* 离开页面后不再空转搜索。 */
    pan_service_scan_stop();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "蓝牙设备", ID_BTDEV_BACK);

    const bool bt_on = bluetooth_ui_enabled;
    const bool ready = pan_service_is_ready();
    const bool connected = pan_service_is_bt_connected();
    const bool pan = pan_service_is_pan_connected();
    const bool connecting = pan_service_is_connecting() != 0;
    const bool scanning = pan_service_scan_active() != 0;
    char peer[64] = {0}, mac[20] = {0};
    if (connected)
    {
      pan_service_peer_name(peer, sizeof(peer));
      pan_service_peer_mac(mac, sizeof(mac));
    }
    const char *status = bluetooth_start_failed ? "启动失败" :
                         !bt_on ? "蓝牙已关闭" :
                         !ready ? "正在启动" :
                         connecting ? "正在连接" :
                         pan ? "已联网" :
                         connected ? "已连接（未联网）" : "未连接";

    Kk::panel(r, LX, 168, LW, 70 * 3, 30, Kk::G_CARD);
    auto kv = [&](int y, const char *label, const char *value) {
      const int cy = y + 35;
      Kk::text_mid(r, LTX, cy, label, 22, true, Kk::INK);
      text_mid_right_fit(r, LRV, cy, 400, value, 22, false, Kk::INK);
    };
    kv(168, "当前设备", connected ? (peer[0] ? peer : "已连接") : "—");
    Kk::rule_full(r, LX, 168 + 69, LW, Kk::G_RULE);
    kv(238, "状态", status);
    Kk::rule_full(r, LX, 168 + 139, LW, Kk::G_RULE);
    kv(308, "地址", (connected && mac[0]) ? mac : "—");

    const int btn_y = 168 + 210 + 14;
    const bool can_disc = connected || pan;
    if (can_disc)
    {
      Kk::button(r, LX, btn_y, 320, 60, "断开连接", false);
      g_ui_controls.add(LX, btn_y, 320, 60, ID_BTDEV_DISCONNECT, UI_CTL_TAP);
    }
    else
    {
      /* 未连接时明确禁用，避免看起来可点却无响应。 */
      Kk::fill_gray(r, LX, btn_y, 320, 60, 30, 1);
      Kk::text_mid_c(r, LX + 160, btn_y + 30, "断开连接", 22, true, Kk::G_MUTE);
    }

    const bool can_scan = bt_on && ready && !bluetooth_start_failed;
    if (can_scan || scanning)
    {
      Kk::button(r, LR - 320, btn_y, 320, 60, scanning ? "停止搜索" : "搜索附近设备", !scanning);
      g_ui_controls.add(LR - 320, btn_y, 320, 60, ID_BTDEV_SCAN, UI_CTL_TAP);
    }
    else
    {
      Kk::fill_gray(r, LR - 320, btn_y, 320, 60, 30, 1);
      Kk::text_mid_c(r, LR - 160, btn_y + 30, "搜索附近设备", 22, true, Kk::G_MUTE);
    }

    static const char *kTabs[2] = {"已配对", "附近设备"};
    const int seg_y = btn_y + 60 + 14;
    Kk::segmented(r, LX, seg_y, LW, 60, kTabs, 2, m_tab, ID_BTDEV_TAB_BASE);

    draw_list(r, scanning, bt_on, ready);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_BTDEV_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id == ID_BTDEV_DISCONNECT)
    {
      if (pan_service_is_bt_connected() || pan_service_is_pan_connected())
      {
        pan_service_disconnect();
        m_sig_valid = false;
        m_last_conn_key = -1;
        app.markDirty();
      }
      return UiEventResult::HANDLED;
    }
    if (id == ID_BTDEV_SCAN)
    {
      if (pan_service_scan_active())
      {
        pan_service_scan_stop();
      }
      else
      {
        m_tab = 1;
        m_scan_page = 0;
        m_scan_err = pan_service_scan_start() != 0;
      }
      m_sig_valid = false;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id >= ID_BTDEV_TAB_BASE && id < ID_BTDEV_TAB_BASE + 2)
    {
      const int t = id - ID_BTDEV_TAB_BASE;
      if (t != m_tab) { m_tab = t; m_scan_page = 0; m_sig_valid = false; app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    if (id == ID_BTDEV_SCAN_PREV)
    {
      if (m_scan_page > 0) { m_scan_page--; m_sig_valid = false; app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    if (id == ID_BTDEV_SCAN_NEXT)
    {
      const int total = pan_service_scan_count();
      const int pages = (total + 4) / 5;
      if (m_scan_page + 1 < pages) { m_scan_page++; m_sig_valid = false; app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_BTDEV_BOND_ROW_BASE && id < ID_BTDEV_BOND_ROW_BASE + BOND_MAX)
    {
      const int idx = id - ID_BTDEV_BOND_ROW_BASE;
      if (idx >= 0 && idx < m_bond_n)
      {
        pan_service_connect_device(m_bond_mac[idx]);
        m_last_conn_key = -1;
        m_sig_valid = false;
        app.markDirty();
      }
      return UiEventResult::HANDLED;
    }
    if (id >= ID_BTDEV_SCAN_ROW_BASE && id < ID_BTDEV_SCAN_ROW_BASE + 5)
    {
      const int idx = m_scan_page * 5 + (id - ID_BTDEV_SCAN_ROW_BASE);
      const pan_scan_item_t *it = pan_service_scan_item(idx);
      if (it)
      {
        pan_service_connect_device(it->mac);
        m_last_conn_key = -1;
        m_sig_valid = false;
        app.markDirty();
      }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  void onPoll(UiApp &app) override
  {
    const int ck = conn_key();
    const uint32_t hseq = bt_history_seq();
    if (ck != m_last_conn_key || hseq != m_last_hist_seq)
    {
      m_last_conn_key = ck;
      refreshBonded();
    }

    char peer[64] = {0}, mac[20] = {0};
    const bool connected = pan_service_is_bt_connected();
    if (connected)
    {
      pan_service_peer_name(peer, sizeof(peer));
      pan_service_peer_mac(mac, sizeof(mac));
    }
    const bool scanning = pan_service_scan_active() != 0;
    const int count = pan_service_scan_count();
    const int start = m_scan_page * 5;

    uint32_t sig = 2166136261u;
    auto mix = [&](const void *p, int n) {
      const uint8_t *b = (const uint8_t *)p;
      for (int i = 0; i < n; ++i) { sig ^= b[i]; sig *= 16777619u; }
    };
    auto mixs = [&](const char *str) { mix(str, (int)strlen(str)); };
    const uint8_t flags[8] = {
        (uint8_t)(bluetooth_ui_enabled ? 1 : 0), (uint8_t)(pan_service_is_ready() ? 1 : 0),
        (uint8_t)(connected ? 1 : 0), (uint8_t)(pan_service_is_pan_connected() ? 1 : 0),
        (uint8_t)(pan_service_is_connecting() ? 1 : 0), (uint8_t)(scanning ? 1 : 0),
        (uint8_t)m_tab, (uint8_t)m_scan_page};
    mix(flags, sizeof(flags));
    mixs(peer);
    mixs(mac);
    mix(&m_scan_err, sizeof(m_scan_err));
    mix(&count, sizeof(count));
    for (int i = 0; i < m_bond_n; ++i)
    {
      mix(&m_bond_cur[i], sizeof(m_bond_cur[i]));
      mixs(m_bond_name[i]);
    }
    if (m_tab == 1)
    {
      for (int i = start; i < count && i < start + 5; ++i)
      {
        const pan_scan_item_t *it = pan_service_scan_item(i);
        if (!it) break;
        mix(it->mac, 6);
        mix(it->name, (int)strlen(it->name));
        mix(&it->paired, sizeof(it->paired));
      }
    }
    if (!m_sig_valid || sig != m_sig)
    {
      m_sig = sig;
      m_sig_valid = true;
      app.markDirty();
    }
  }

private:
  static const int BOND_MAX = 4;

  int conn_key() const
  {
    return (pan_service_is_bt_connected() ? 1 : 0) |
           (pan_service_is_pan_connected() ? 2 : 0) |
           (pan_service_is_connecting() ? 4 : 0);
  }

  void refreshBonded()
  {
    m_bond_n = 0;
    int n = pan_service_bonded_count();
    if (n < 0) n = 0;
    if (n > BOND_MAX) n = BOND_MAX;
    for (int i = 0; i < n; ++i)
    {
      if (!pan_service_bonded_get(i, m_bond_mac[m_bond_n], m_bond_name[m_bond_n],
                                  sizeof(m_bond_name[0]), &m_bond_cur[m_bond_n]))
        break;
      m_bond_n++;
    }
    m_last_hist_seq = bt_history_seq();
  }

  void draw_list(Renderer *r, bool scanning, bool bt_on, bool ready)
  {
    const int LY = 540;
    const int RH = 70;
    if (m_tab == 0)
    {
      if (m_bond_n <= 0)
      {
        Kk::panel(r, LX, LY, LW, 132, 30, Kk::G_CARD);
        Kk::text_mid_c(r, Kk::W / 2, LY + 42, "还没有已配对设备", 22, true, Kk::G_SUB);
        Kk::text_mid_c(r, Kk::W / 2, LY + 84, "在手机蓝牙列表里选择 EPD_Reader 配对", 22, false, Kk::G_SUB);
        return;
      }
      const int n = m_bond_n > BOND_MAX ? BOND_MAX : m_bond_n;
      Kk::panel(r, LX, LY, LW, n * RH, 30, Kk::G_CARD);
      for (int i = 0; i < n; ++i)
      {
        const int y = LY + i * RH, cy = y + RH / 2;
        char mac[24];
        bt_fmt_mac(m_bond_mac[i], mac, sizeof(mac));
        Kk::text_mid_fit(r, LTX, cy - 15, 460, m_bond_name[i][0] ? m_bond_name[i] : "未命名设备",
                         22, true, Kk::INK);
        Kk::text_mid(r, LTX, cy + 15, mac, 22, false, Kk::G_MUTE);
        if (m_bond_cur[i])
          Kk::text_mid_r(r, LRV, cy - 15, "当前", 22, true, Kk::INK);
        if (i < n - 1) Kk::rule_full(r, LX, y + RH - 1, LW, Kk::G_RULE);
        g_ui_controls.add(LX, y, LW, RH, ID_BTDEV_BOND_ROW_BASE + i, UI_CTL_TAP);
      }
      return;
    }

    int total = pan_service_scan_count();
    if (total > PAN_SCAN_MAX) total = PAN_SCAN_MAX;
    int pages = (total + 4) / 5;
    if (pages < 1) pages = 1;
    if (m_scan_page >= pages) m_scan_page = pages - 1;
    if (m_scan_page < 0) m_scan_page = 0;

    if (total == 0)
    {
      Kk::panel(r, LX, LY, LW, 132, 30, Kk::G_CARD);
      const char *msg = scanning ? "正在搜索附近设备…" :
                        m_scan_err ? "搜索启动失败" :
                        !bt_on ? "蓝牙已关闭" :
                        !ready ? "蓝牙正在启动" :
                        "还没有搜索到设备";
      Kk::text_mid_c(r, Kk::W / 2, LY + 42, msg, 22, true, Kk::G_SUB);
      if (!scanning && !m_scan_err && bt_on && ready)
        Kk::text_mid_c(r, Kk::W / 2, LY + 84, "点上方“搜索附近设备”开始查找", 22, false, Kk::G_SUB);
      return;
    }

    const int start = m_scan_page * 5;
    int n = total - start;
    if (n > 5) n = 5;
    if (n < 0) n = 0;
    if (n > 0)
    {
      Kk::panel(r, LX, LY, LW, n * RH, 30, Kk::G_CARD);
      for (int i = 0; i < n; ++i)
      {
        const pan_scan_item_t *it = pan_service_scan_item(start + i);
        if (!it) break;
        const int y = LY + i * RH, cy = y + RH / 2;
        char mac[24];
        bt_fmt_mac(it->mac, mac, sizeof(mac));
        Kk::text_mid_fit(r, LTX, cy - 15, 420, it->name[0] ? it->name : "未命名设备",
                         22, true, Kk::INK);
        Kk::text_mid(r, LTX, cy + 15, mac, 22, false, Kk::G_MUTE);
        if (it->paired) Kk::text_mid_r(r, LRV, cy - 15, "已配对", 22, true, Kk::INK);
        if (i < n - 1) Kk::rule_full(r, LX, y + RH - 1, LW, Kk::G_RULE);
        g_ui_controls.add(LX, y, LW, RH, ID_BTDEV_SCAN_ROW_BASE + i, UI_CTL_TAP);
      }
    }
    if (pages > 1)
    {
      const int PY = 906, PH = 56;
      Kk::button(r, LX, PY, 220, PH, "上一页", false);
      Kk::button(r, LR - 220, PY, 220, PH, "下一页", false);
      char pb[24];
      rt_snprintf(pb, sizeof(pb), "%d / %d", m_scan_page + 1, pages);
      Kk::text_mid_c(r, Kk::W / 2, PY + PH / 2, pb, 22, false, Kk::G_MUTE);
      if (m_scan_page > 0) g_ui_controls.add(LX, PY, 220, PH, ID_BTDEV_SCAN_PREV, UI_CTL_TAP);
      if (m_scan_page + 1 < pages)
        g_ui_controls.add(LR - 220, PY, 220, PH, ID_BTDEV_SCAN_NEXT, UI_CTL_TAP);
    }
  }

  int m_tab = 0;
  int m_scan_page = 0;
  bool m_scan_err = false;
  int m_bond_n = 0;
  uint8_t m_bond_mac[BOND_MAX][6];
  char m_bond_name[BOND_MAX][64];
  int m_bond_cur[BOND_MAX];
  uint32_t m_last_hist_seq = 0;
  int m_last_conn_key = 0;
  uint32_t m_sig = 0;
  bool m_sig_valid = false;
};

// ===========================================================================
// 蓝牙记录：连接记录 / 文件传输记录
// ===========================================================================
void bt_hist_size_text(uint32_t bytes, char *out, int cap)
{
  if (bytes >= 1024u * 1024u)
    rt_snprintf(out, cap, "%.1f MB", bytes / 1048576.0f);
  else if (bytes >= 1024u)
    rt_snprintf(out, cap, "%u KB", (unsigned)((bytes + 1023u) / 1024u));
  else
    rt_snprintf(out, cap, "%u B", (unsigned)bytes);
}

class BtHistoryPage : public UiPage
{
public:
  explicit BtHistoryPage(int tab = 0) : m_tab(tab == 1 ? 1 : 0) {}
  const char *name() const override { return "bt-history"; }
  bool opaque() const override { return true; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override
  {
    m_page = 0;
    reload();
    app.requestFullRefresh();
  }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "连接与传输记录", ID_BTHIST_BACK);

    static const char *kTabs[2] = {"连接记录", "传输记录"};
    Kk::segmented(r, LX, 128, LW, 60, kTabs, 2, m_tab, ID_BTHIST_TAB_BASE);

    if (m_count == 0)
    {
      Kk::panel(r, LX, 196, LW, 168, 30, Kk::G_CARD);
      Kk::text_mid_c(r, 379, 252, m_tab == 0 ? "暂无连接记录" : "暂无传输记录",
                     22, true, Kk::G_SUB);
      Kk::text_mid_c(r, 379, 300, "记录会自动保存到存储卡 logs 目录", 22, false, Kk::G_SUB);
    }
    else
    {
      const int rh = Kk::LIST_ROW_H;
      const int card_h = m_count * rh;
      Kk::panel(r, LX, 196, LW, card_h, 30, Kk::G_CARD);
      for (int i = 0; i < m_count; ++i)
      {
        const bt_history_item_t &it = m_items[i];
        const int y = 196 + i * rh, cy = y + rh / 2;
        if (m_tab == 0)
        {
          Kk::text_mid_fit(r, LTX, cy - 16, 420, it.name[0] ? it.name : "未知设备",
                           22, true, Kk::INK);
          Kk::text_mid_r(r, LRV, cy - 16, it.time[0] ? it.time : "--", 22, false, Kk::G_MUTE);
          Kk::text_mid_fit(r, LTX, cy + 16, 580, it.mac[0] ? it.mac : "—", 22, false, Kk::G_MUTE);
        }
        else
        {
          Kk::text_mid_fit(r, LTX, cy - 16, 430, it.name[0] ? it.name : "未知文件",
                           22, true, Kk::INK);
          Kk::text_mid_r(r, LRV, cy - 16, it.time[0] ? it.time : "--", 22, false, Kk::G_MUTE);
          char sz[24], sub[64];
          bt_hist_size_text(it.bytes, sz, sizeof(sz));
          rt_snprintf(sub, sizeof(sub), "%s · %s", it.source[0] ? it.source : "未知", sz);
          Kk::text_mid_fit(r, LTX, cy + 16, 460, sub, 22, false, Kk::G_MUTE);
          Kk::text_mid_r(r, LRV, cy + 16, it.ok ? "成功" : "失败", 22, it.ok ? false : true,
                         Kk::INK);
        }
        if (i + 1 < m_count) Kk::rule_full(r, LX, y + rh - 1, LW, Kk::G_RULE);
      }

      if (m_pages > 1)
      {
        const int py = 196 + card_h + 16;
        Kk::button(r, LX, py, 260, 56, "上一页", false);
        Kk::button(r, LR - 260, py, 260, 56, "下一页", false);
        char pb[24];
        rt_snprintf(pb, sizeof(pb), "%d / %d", m_page + 1, m_pages);
        Kk::text_mid_c(r, 379, py + 28, pb, 22, false, Kk::G_MUTE);
        if (m_page > 0) g_ui_controls.add(LX, py, 260, 56, ID_BTHIST_PREV, UI_CTL_TAP);
        if (m_page + 1 < m_pages) g_ui_controls.add(LR - 260, py, 260, 56, ID_BTHIST_NEXT, UI_CTL_TAP);
      }
    }
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture; (void)x; (void)y;
    if (id == ID_BTHIST_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
    if (id >= ID_BTHIST_TAB_BASE && id < ID_BTHIST_TAB_BASE + 2)
    {
      const int t = id - ID_BTHIST_TAB_BASE;
      if (t != m_tab) { m_tab = t; m_page = 0; reload(); app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    if (id == ID_BTHIST_PREV)
    {
      if (m_page > 0) { m_page--; reload(); app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    if (id == ID_BTHIST_NEXT)
    {
      if (m_page + 1 < m_pages) { m_page++; reload(); app.markDirty(); }
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_UP && m_page + 1 < m_pages)
    {
      m_page++; reload(); return UiEventResult::HANDLED;
    }
    if (input.gesture == UiGesture::SWIPE_DOWN && m_page > 0)
    {
      m_page--; reload(); return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  void onPoll(UiApp &app) override
  {
    if (bt_history_seq() != m_seq)
    {
      reload();
      app.markDirty();
    }
  }

private:
  static const int ROWS = 9;
  void reload()
  {
    m_seq = bt_history_seq();
    m_total = bt_history_count(m_tab);
    m_pages = m_total > 0 ? (m_total + ROWS - 1) / ROWS : 1;
    if (m_page >= m_pages) m_page = m_pages - 1;
    if (m_page < 0) m_page = 0;
    m_count = m_total > 0 ? bt_history_get_page(m_tab, m_page, ROWS, m_items, ROWS) : 0;
  }

  int m_tab = 0;
  int m_page = 0;
  int m_total = 0;
  int m_pages = 1;
  int m_count = 0;
  uint32_t m_seq = 0;
  bt_history_item_t m_items[ROWS];
};

}  // namespace

UiPage *make_time_settings_page()
{
  return new TimeSettingsPage();
}

// ===========================================================================
// 电池页：当前电量 / 电压、每小时电量曲线、处理器频率
// ===========================================================================
namespace
{
const int ID_BATT_BACK = 1400;
const int ID_BATT_CPU = 1401;
const int ID_BATT_RANGE_BASE = 1410;   /* 1410..1413：24 小时 / 7 天 / 一个月 / 充满以来 */

const char *kBattRangeLabels[4] = {"24 小时", "7 天", "一个月", "充满以来"};
const char *kBattRangeNames[3] = {"24 小时", "7 天", "一个月"};

class BatteryPage : public UiPage
{
public:
  const char *name() const override { return "battery"; }
  bool fastRefresh() const override { return true; }

  void enter(UiApp &app) override { app.requestFullRefresh(); }

  void draw(UiApp &app, Renderer *r) override
  {
    (void)app;
    r->set_margin_top(0);
    r->set_margin_left(0);
    r->set_margin_right(0);
    r->set_margin_bottom(0);
    Kk::page_background(r);
    ui_gray_begin();
    Kk::nav_bar(r, "电池", ID_BATT_BACK);

    Battery *b = UiServices::battery();
    const int pct = b ? b->get_percentage() : -1;
    const int mv = b ? (int)(b->get_voltage() + 0.5f) : 0;
    const bool chg = b && b->is_charging();

    auto row = [&](int y, int h, const char *label, const char *value, bool chevron, int id) {
      const int cy = y + h / 2;
      Kk::text_mid(r, LTX, cy, label, 22, true, Kk::INK);
      if (value && value[0]) text_mid_right_fit(r, chevron ? LRV_CH : LRV, cy, 400, value, 22, false, Kk::G_MUTE);
      if (chevron) Kk::icon(r, Kk::IC_CHEVRON_R, LRC, cy, LCH, Kk::INK);
      if (id) g_ui_controls.add(LX, y, LW, h, id, UI_CTL_TAP);
    };

    /* 当前 */
    Kk::text_c(r, Kk::W / 2, 136, "当前", 20, true, Kk::G_SUB);
    Kk::panel(r, LX, 168, LW, LROW * 2, 30, Kk::G_CARD);
    char v1[48], v2[32];
    if (pct >= 0) rt_snprintf(v1, sizeof(v1), "%d%%%s", pct > 100 ? 100 : pct, chg ? " · 充电中" : "");
    else rt_snprintf(v1, sizeof(v1), "—");
    rt_snprintf(v2, sizeof(v2), "%d mV", mv);
    row(168, LROW, "电量", v1, false, 0);
    Kk::rule_full(r, LX, 168 + LROW - 1, LW, Kk::G_RULE);
    row(168 + LROW, LROW, "电压", v2, false, 0);

    /* 每小时曲线 */
    Kk::text_c(r, Kk::W / 2, 340, "每小时电量", 20, true, Kk::G_SUB);
    Kk::panel(r, LX, 372, LW, 300, 30, Kk::G_CARD);
    Kk::segmented(r, LX + 20, 388, LW - 40, 52, kBattRangeLabels, 4, m_range, ID_BATT_RANGE_BASE);
    draw_chart(r, LX, 372, LW, 300, m_range);

    /* 处理器频率 */
    Kk::text_c(r, Kk::W / 2, 686, "省电", 20, true, Kk::G_SUB);
    Kk::panel(r, LX, 718, LW, LROW, 30, Kk::G_CARD);
    row(718, LROW, "处理器频率", ui_power_freq_name(ui_settings().cpu_freq), true, ID_BATT_CPU);
    Kk::text(r, LTX, 822, "频率越低越省电，界面和翻页会变慢。", 20, false, Kk::G_SUB);
    ui_gray_end();
  }

  UiEventResult onControl(UiApp &app, int id, UiGesture gesture, int x, int y) override
  {
    (void)gesture;
    (void)x;
    (void)y;
    if (id == ID_BATT_BACK)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    if (id >= ID_BATT_RANGE_BASE && id < ID_BATT_RANGE_BASE + 4)
    {
      m_range = id - ID_BATT_RANGE_BASE;
      app.markDirty();
      return UiEventResult::HANDLED;
    }
    if (id == ID_BATT_CPU)
    {
      int level = ui_settings().cpu_freq;
      if (level < 0 || level > 3) level = 0;
      app.push(new UiChoicePage("处理器频率", "降低频率更省电，界面会变慢",
                                kCpuChoiceOptions, 4, level, apply_cpu_choice));
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

  UiEventResult onInput(UiApp &app, const UiInput &input) override
  {
    if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
    {
      app.requestPop(1);
      return UiEventResult::HANDLED;
    }
    return UiEventResult::IGNORED;
  }

private:
  int m_range = 0;   /* 0 过去 24 小时，1 过去 7 天，2 过去一个月，3 上次充满电以来 */

  /* 最近一次“充满电”的采样位置：电量到 98% 以上，或充电中且到 95% 以上 */
  static int last_full_index(void)
  {
    const int n = ui_battery_log_count();
    for (int i = n - 1; i >= 0; i--)
    {
      const UiBatterySample *s = ui_battery_log_at(i);
      if (!s) continue;
      if (s->pct >= 98 || (s->charging && s->pct >= 95)) return i;
    }
    return -1;
  }

  static void chart_line(Renderer *r, int x0, int y0, int x1, int y1)
  {
    const int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    const int steps = dx > dy ? dx : dy;
    if (steps <= 0)
    {
      r->fill_rect(x0 - 1, y0 - 1, 3, 3, Kk::INK);
      return;
    }
    for (int i = 0; i <= steps; i++)
    {
      const int x = x0 + (x1 - x0) * i / steps;
      const int y = y0 + (y1 - y0) * i / steps;
      r->fill_rect(x - 1, y - 1, 3, 3, Kk::INK);
    }
  }

  /* 折线图：纵轴 0..100%，横轴按采样顺序等距铺开；点太多时抽稀到 40 个以内 */
  static void draw_chart(Renderer *r, int x, int y, int w, int h, int range)
  {
    const int px = x + 64, py = y + 84;
    const int pw = w - 64 - 32, ph = h - 84 - 46;
    for (int i = 0; i <= 2; i++)
    {
      const int gy = py + ph * i / 2;
      for (int xx = px; xx < px + pw; xx += 6) r->fill_rect(xx, gy, 3, 2, Kk::INK);   /* 虚线网格 */
      char lab[8];
      rt_snprintf(lab, sizeof(lab), "%d", 100 - i * 50);
      Kk::text_mid_r(r, px - 12, gy, lab, 18, false, Kk::G_SUB);
    }
    const int n = ui_battery_log_count();
    int start = 0;
    bool since_full = false;
    bool full_missing = false;
    if (range == 0) start = n > 24 ? n - 24 : 0;
    else if (range == 1) start = n > 168 ? n - 168 : 0;
    else if (range == 2) start = n > UI_BATTERY_LOG_MAX ? n - UI_BATTERY_LOG_MAX : 0;
    else
    {
      since_full = true;
      const int f = last_full_index();
      start = f >= 0 ? f : 0;
      full_missing = (f < 0);
    }
    const int count = n - start;
    if (n <= 0 || count <= 0)
    {
      Kk::text_mid_c(r, x + w / 2, py + ph / 2, "还没有记录，设备每小时自动记一次", 20, false, Kk::G_SUB);
      return;
    }
    const int step = (count + 39) / 40;   /* 最多画 40 个点 */
    int prev_x = 0, prev_y = 0;
    int last_drawn = -1;
    for (int i = start; i < n; i += (step > 0 ? step : 1))
    {
      const UiBatterySample *s = ui_battery_log_at(i);
      if (!s) continue;
      const int cx = (count == 1) ? px + pw / 2 : px + pw * (i - start) / (count - 1);
      const int cy = py + ph - ph * (s->pct > 100 ? 100 : s->pct) / 100;
      if (last_drawn >= 0) chart_line(r, prev_x, prev_y, cx, cy);
      r->fill_circle(cx, cy, 4, Kk::INK);
      prev_x = cx;
      prev_y = cy;
      last_drawn = i;
    }
    /* 抽稀后补上最后一个点，曲线才落到“现在” */
    if (last_drawn >= 0 && last_drawn != n - 1)
    {
      const UiBatterySample *s = ui_battery_log_at(n - 1);
      if (s)
      {
        const int cx = px + pw;
        const int cy = py + ph - ph * (s->pct > 100 ? 100 : s->pct) / 100;
        chart_line(r, prev_x, prev_y, cx, cy);
        r->fill_circle(cx, cy, 4, Kk::INK);
      }
    }
    char axis[64];
    if (since_full && full_missing)
      rt_snprintf(axis, sizeof(axis), "没有充满电的记录 · 显示全部 %d 个点", count);
    else if (since_full)
      rt_snprintf(axis, sizeof(axis), "上次充满电以来 · 共 %d 个点", count);
    else if (step <= 1)
      rt_snprintf(axis, sizeof(axis), "过去 %s · 每小时一个点", kBattRangeNames[range]);
    else
      rt_snprintf(axis, sizeof(axis), "过去 %s · 每 %d 小时一个点", kBattRangeNames[range], step);
    Kk::text_mid_c(r, x + w / 2, y + h - 26, axis, 18, false, Kk::G_SUB);
  }
};
}

UiPage *make_battery_page()
{
  return new BatteryPage();
}

// ===========================================================================
// 设置子页
// ===========================================================================
void SettingsSubPage::enter(UiApp &app)
{
  app.requestFullRefresh();
}

void SettingsSubPage::applyLight(int id, int x)
{
  int *value = (id <= ID_SET_COLD_BAR) ? &ui_settings().cold : &ui_settings().warm;
  if (id == ID_SET_COLD_MINUS || id == ID_SET_WARM_MINUS)
  {
    if (*value > 0) --*value;
  }
  else if (id == ID_SET_COLD_PLUS || id == ID_SET_WARM_PLUS)
  {
    if (*value < 100) ++*value;
  }
  else
  {
    const int pct = Kk::level_bar_value_at(LIGHT_BAR_X, LIGHT_BAR_W, x);
    if (pct < 0) return;
    *value = pct;
  }
  if (ui_settings().light_on)
    ui_board_frontlight_apply(ui_settings().cold, ui_settings().warm);
  else
    ui_board_frontlight_apply(0, 0);
}

void SettingsSubPage::draw(UiApp &app, Renderer *r)
{
  /* 子页统一 32..726，与主设置页 / 顶栏内容边距对齐 */
  const int SU_X = 32, SU_W = 694, SU_R = 726;
  const int SU_TX = SU_X + 40;        // 72：行内文字左边
  const int SU_RV = SU_R - 26;        // 700：右值右边缘（与主设置页一致）
  const int SU_RC = SU_R - 4;         // 722：箭头中心（箭头右缘贴 726）
  const int SU_RV_CH = SU_R - 26;     // 700：有箭头时右值右边缘（与主设置页一致）
  const int SU_BAR_X = 180, SU_BAR_W = 420;
  (void)app;
  r->set_margin_top(0);
  r->set_margin_left(0);
  r->set_margin_right(0);
  r->set_margin_bottom(0);
  Kk::page_background(r);
  ui_gray_begin();
  static const char *titles[6] = {"显示与刷新", "蓝牙与联网", "锁屏与电源",
                                 "关于本机", "高级实验", "文件传输"};
  Kk::nav_bar(r, titles[m_kind], ID_SET_BACK);

  auto row = [&](int y, int h, const char *label, const char *value, const char *sub,
                 bool chevron, int id, int toggle_state, bool rule) {
    const int cy = y + h / 2;
    if (sub && sub[0])
    {
      /* 两行：标题墨迹中心 cy-15，说明 cy+15，整块仍然以行中心为准 */
      Kk::text_mid(r, SU_TX, cy - 15, label, 22, true, Kk::INK);
      Kk::text_mid(r, SU_TX, cy + 15, sub, 20, false, Kk::G_SUB);
    }
    else Kk::text_mid(r, SU_TX, cy, label, 22, true, Kk::INK);
    if (toggle_state >= 0)
    {
      Kk::toggle(r, SU_RV, cy, toggle_state != 0);
    }
    else
    {
      if (value && value[0])
        text_mid_right_fit(r, chevron ? SU_RV_CH : SU_RV, cy, 380, value, 22, false, Kk::G_MUTE);
      if (chevron) Kk::icon(r, Kk::IC_CHEVRON_R, SU_RC, cy, LCH, Kk::INK);
    }
    if (rule) Kk::rule_full(r, SU_X, y + h - 1, SU_W, Kk::G_RULE);
    if (id) g_ui_controls.add(SU_X, y, SU_W, h, id, UI_CTL_TAP);
  };

  if (m_kind == 0)
  {
    UiSettingsData &s = ui_settings();
    Kk::text_c(r, Kk::W / 2, 136, "阅读与书架", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 168, SU_W, LROW * 2, 30, Kk::G_CARD);
    row(168, LROW, "阅读设置", "字体 · 排版 · 翻页", nullptr, true,
        ID_SET_OPEN_READING, -1, true);
    row(168 + LROW, LROW, "书架管理", "管理书籍与进度", nullptr, true,
        ID_SET_OPEN_SHELF, -1, false);

    Kk::text_c(r, Kk::W / 2, 330, "前光", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 362, SU_W, LROW * 3, 30, Kk::G_CARD);
    row(362, LROW, "灯光开关", nullptr, nullptr, false, ID_SET_LIGHT,
        s.light_on ? 1 : 0, true);
    struct { const char *label; int value; int minus; int plus; int bar; } sl[2] = {
        {"背光", s.cold, ID_SET_COLD_MINUS, ID_SET_COLD_PLUS, ID_SET_COLD_BAR},
        {"暖色", s.warm, ID_SET_WARM_MINUS, ID_SET_WARM_PLUS, ID_SET_WARM_BAR}};
    for (int i = 0; i < 2; i++)
    {
      const int y = 362 + (i + 1) * LROW, bar_cy = y + LROW / 2;
      Kk::text_mid(r, SU_TX, bar_cy, sl[i].label, 24, true, Kk::INK);
      char vb[16];
      rt_snprintf(vb, sizeof(vb), "%d%%", sl[i].value);
      Kk::text_mid_r(r, SU_RV, bar_cy, vb, 22, true, Kk::G_MUTE);
      Kk::level_bar(r, SU_BAR_X, bar_cy, SU_BAR_W, sl[i].value, sl[i].minus, sl[i].plus,
                    sl[i].bar, Kk::PAPER);
      if (i == 0) Kk::rule_full(r, SU_X, y + LROW - 1, SU_W, Kk::G_RULE);
    }
    Kk::text_c(r, Kk::W / 2, 594, "屏幕", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 626, SU_W, LROW, 30, Kk::G_CARD);
    row(626, LROW, "刷新模式", refresh_mode_text(), nullptr, true, ID_SET_REFRESH, -1, false);
    /* Manual full refresh is kept in the quick panel, where it is an immediate action. */
    Kk::text(r, SU_X + 32, 712, "灰阶适合日常阅读；极速更快；官方模式用于排查刷新异常。", 19, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 746, "临时清除残影请从顶部下拉栏点“立即刷新”。", 19, false, Kk::G_SUB);
  }
  else if (m_kind == 1)
  {
    const bool pan_connected = pan_service_is_pan_connected();
    const bool phone_connected = pan_service_is_bt_connected();
    const bool can_connect = bluetooth_ui_enabled && pan_service_is_ready() &&
                             phone_connected && !pan_connected;
    const char *pan_action = bluetooth_start_failed ? "启动失败" :
                             !bluetooth_ui_enabled ? "先打开蓝牙" :
                             !pan_service_is_ready() ? "正在启动" :
                             pan_connected ? "已联网" :
                             phone_connected ? "点击连接" : "等待配对";
    Kk::text_c(r, Kk::W / 2, 136, "手机网络共享", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 168, SU_W, LROW * 2, 30, Kk::G_CARD);
    row(168, LROW, "蓝牙", nullptr, nullptr, false, ID_SET_BT,
        bluetooth_ui_enabled ? 1 : 0, true);
    row(168 + LROW, LROW, "蓝牙联网", pan_action, nullptr, can_connect,
        can_connect ? ID_SET_PAN : 0, -1, false);
    if (bluetooth_start_failed)
      Kk::text(r, SU_X + 32, 320, "蓝牙核心未就绪，系统已自动关闭蓝牙以避免反复重启。", 20, false, Kk::G_SUB);
    else
    {
      Kk::text(r, SU_X + 32, 320, "打开蓝牙后，在手机列表中选择 EPD_Reader 配对。", 20, false, Kk::G_SUB);
      Kk::text(r, SU_X + 32, 354, "开启手机“蓝牙网络共享”，再点“蓝牙联网”。",
               20, false, Kk::G_SUB);
    }

    Kk::text_c(r, Kk::W / 2, 392, "设备与记录", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 424, SU_W, LROW * 2, 30, Kk::G_CARD);
    char peer[64] = {0};
    if (bluetooth_ui_enabled && pan_service_is_bt_connected())
      pan_service_peer_name(peer, sizeof(peer));
    row(424, LROW, "当前设备", peer[0] ? peer : "未连接", nullptr, true, ID_SET_BTDEV, -1, true);
    row(424 + LROW, LROW, "连接与传输记录", "查看", nullptr, true, ID_SET_BTHIST, -1, false);

    Kk::text_c(r, Kk::W / 2, 584, "传输", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 616, SU_W, LROW, 30, Kk::G_CARD);
    row(616, LROW, "文件传输", "无线传书 · 蓝牙传文件", nullptr, true, ID_SET_OPEN_XFER, -1, false);
    Kk::text(r, SU_X + 32, 704, "点“当前设备”可断开连接、切换已配对设备或搜索附近设备。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 738, "连接与传输记录保存在存储卡 logs 目录。", 20, false, Kk::G_SUB);
  }
  else if (m_kind == 2)
  {
    static const char *kLockStyles[4] = {"阅读票根", "书封", "书架拼贴", "纯色"};
    int ls = ui_settings().lock_style;
    if (ls < 0 || ls > 3) ls = 0;
    Kk::text_c(r, Kk::W / 2, 136, "锁屏", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 168, SU_W, LROW, 30, Kk::G_CARD);
    row(168, LROW, "锁屏样式", kLockStyles[ls], nullptr, true, ID_SET_LOCK_STYLE, -1, false);

    Battery *b = UiServices::battery();
    char batt[48];
    if (b)
    {
      const int pct = b->get_percentage();
      rt_snprintf(batt, sizeof(batt), "%d%% · %s", pct < 0 ? 0 : pct,
                  b->is_charging() ? "充电中" : "使用电池");
    }
    else rt_snprintf(batt, sizeof(batt), "—");
    Kk::text_c(r, Kk::W / 2, 254, "电源", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 286, SU_W, LROW * 2, 30, Kk::G_CARD);
    row(286, LROW, "自动熄屏", sleep_text(screen_get_timeout_shutdown_minutes()), nullptr, true,
        ID_SET_SLEEP, -1, true);
    row(286 + LROW, LROW, "电池", batt, nullptr, true, ID_SET_OPEN_BATT, -1, false);
    Kk::text(r, SU_X + 32, 440, "锁屏画面样式在上方选择；息屏后按电源键唤醒。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 474, "点“电池”查看电量曲线与处理器频率。", 20, false, Kk::G_SUB);
  }
  else if (m_kind == 3)
  {
    char stor[64];
    struct statfs st;
    memset(&st, 0, sizeof(st));
    if (statfs("/sdcard", &st) == 0 && st.f_blocks)
      rt_snprintf(stor, sizeof(stor), "%lu MB / %lu MB",
                  (unsigned long)(((uint64_t)st.f_blocks - st.f_bfree) * st.f_bsize / 1048576),
                  (unsigned long)((uint64_t)st.f_blocks * st.f_bsize / 1048576));
    else rt_snprintf(stor, sizeof(stor), "未插入存储卡");
    Kk::text_c(r, Kk::W / 2, 136, "设备", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 168, SU_W, LROW * 3, 30, Kk::G_CARD);
    row(168, LROW, "型号", "ink601", nullptr, false, 0, -1, true);
    row(168 + LROW, LROW, "屏幕", "6 寸 · 16 灰阶", nullptr, false, 0, -1, true);
    row(168 + LROW * 2, LROW, "存储卡", stor, nullptr, false, 0, -1, false);
    Kk::text(r, SU_X + 32, 394, "第三方测试固件 · RT-Thread · SiFli SF32LB52X", 20, false, Kk::G_SUB);
  }
  else if (m_kind == 4)
  {
    const UiSettingsData &s = ui_settings();
    Kk::text_c(r, Kk::W / 2, 136, "实验功能", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 168, SU_W, LROW * 5, 30, Kk::G_CARD);
    row(168, LROW, "省电模式", nullptr, nullptr, false, ID_SET_EXP_POWER, s.exp_power ? 1 : 0, true);
    row(168 + LROW, LROW, "刷屏电源常驻", nullptr, nullptr, false, ID_SET_EXP_HOLD, s.exp_epd_hold ? 1 : 0, true);
    row(168 + LROW * 2, LROW, "水波纹错相清屏", nullptr, nullptr, false, ID_SET_EXP_RIPPLE, s.exp_ripple_wipe ? 1 : 0, true);
    row(168 + LROW * 3, LROW, "灰阶推白增强", nullptr, nullptr, false, ID_SET_EXP_WHITE, s.exp_white_boost ? 1 : 0, true);
    row(168 + LROW * 4, LROW, "照片灰阶标定", nullptr, nullptr, false, ID_SET_EXP_PHOTOCAL, s.exp_photo_cal ? 1 : 0, false);
    Kk::text(r, SU_X + 32, 532, "省电模式：没有操作时降低处理器速度和电压。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 568, "电源常驻：翻页更快，可能影响触摸，异常请关闭。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 604, "错相清屏：水波纹沿翻页方向逐步切换，不整屏刷白。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 640, "推白增强：加强白底残影清理，需对比灰度与残影。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 676, "照片标定：补偿面板灰阶不均，减少照片硬色带。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 724, "实验功能可能不稳定，出现异常时请关闭。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 760, "GPU 加速还在适配中，暂时不提供。", 20, false, Kk::G_SUB);
  }
  else
  {
    Kk::text_c(r, Kk::W / 2, 136, "发送与接收文件", 20, true, Kk::G_SUB);
    Kk::panel(r, SU_X, 168, SU_W, LROW * 3, 30, Kk::G_CARD);
    row(168, LROW, "无线传书", web_upload_running() ? "运行中" : "已关闭",
        nullptr, true, ID_SET_WEBUP, -1, true);
    row(168 + LROW, LROW, "蓝牙传文件", ui_settings().bt_file_enabled ? "允许接收" : "已关闭",
        nullptr, true, ID_SET_BTFILE, -1, true);
    row(168 + LROW * 2, LROW, "传输记录", "查看", nullptr, true, ID_SET_BTFHIST, -1, false);
    Kk::text(r, SU_X + 32, 392, "无线传书：在同一个蓝牙网络里用浏览器打开设备地址上传。", 20, false, Kk::G_SUB);
    Kk::text(r, SU_X + 32, 426, "蓝牙传文件使用 SPP 发送工具；U 盘模式在文件页。",
             20, false, Kk::G_SUB);
  }
  ui_gray_end();
}

UiEventResult SettingsSubPage::onControl(UiApp &app, int id, UiGesture gesture, int x, int y)
{
  (void)gesture; (void)y;
  UiSettingsData &s = ui_settings();
  if (id == ID_SET_BACK) { app.requestPop(1); return UiEventResult::HANDLED; }
  if (id >= ID_SET_COLD_MINUS && id <= ID_SET_WARM_BAR)
  {
    /* 前光档位条：加减每次 1%，点方框直接跳到对应档位。 */
    applyLight(id, x);
    ui_settings_save_deferred();
    app.markDirty();
    return UiEventResult::HANDLED;
  }
  switch (id)
  {
  case ID_SET_BT:
    bluetooth_pending_toggle = true;
    break;
  case ID_SET_PAN:
    if (bluetooth_ui_enabled && g_bluetooth_connected && !pan_service_is_pan_connected())
      pan_service_request_connect();   /* 已配对手机：主动发起 PAN 联网 */
    break;
  case ID_SET_OPEN_READING:
    app.push(new ReadingSettingsPage());
    return UiEventResult::HANDLED;
  case ID_SET_OPEN_SHELF:
    app.push(new ShelfManagePage());
    return UiEventResult::HANDLED;
  case ID_SET_OPEN_BATT:
    app.push(make_battery_page());
    return UiEventResult::HANDLED;
  case ID_SET_OPEN_XFER:
    app.push(new SettingsSubPage(5));
    return UiEventResult::HANDLED;
  case ID_SET_BTDEV:
    app.push(new BtDevicePage());
    return UiEventResult::HANDLED;
  case ID_SET_BTHIST:
    app.push(new BtHistoryPage(0));
    return UiEventResult::HANDLED;
  case ID_SET_BTFHIST:
    app.push(new BtHistoryPage(1));
    return UiEventResult::HANDLED;
  case ID_SET_BTFILE:
    app.push(new BtFilePage());
    return UiEventResult::HANDLED;
  case ID_SET_WEBUP:
    app.push(new WebUploadPage());
    return UiEventResult::HANDLED;
  case ID_SET_EXP_POWER:
    s.exp_power = s.exp_power ? 0 : 1;
    ui_power_set_save(s.exp_power != 0);
    s.cpu_freq = s.exp_power ? 3 : 0;   /* 与电池页的处理器频率保持一致 */
    ui_settings_save_deferred();
    break;
  case ID_SET_EXP_HOLD:
    s.exp_epd_hold = s.exp_epd_hold ? 0 : 1;
    ui_board_epd_set_power_hold(s.exp_epd_hold != 0);
    ui_settings_save_deferred();
    break;
  case ID_SET_EXP_RIPPLE:
    s.exp_ripple_wipe = s.exp_ripple_wipe ? 0 : 1;
    ui_board_epd_set_ripple_wipe(s.exp_ripple_wipe != 0);
    ui_settings_save_deferred();
    break;
  case ID_SET_EXP_WHITE:
    s.exp_white_boost = s.exp_white_boost ? 0 : 1;
    ui_board_epd_set_white_boost(s.exp_white_boost ? 4 : 0);
    ui_settings_save_deferred();
    break;
  case ID_SET_EXP_PHOTOCAL:
    s.exp_photo_cal = s.exp_photo_cal ? 0 : 1;
    page_album_photo_cal_enable(s.exp_photo_cal);
    ui_settings_save_deferred();
    break;
  case ID_SET_LIGHT:
    s.light_on = s.light_on ? 0 : 1;
    if (s.light_on) ui_board_frontlight_apply(s.cold, s.warm);
    else ui_board_frontlight_apply(0, 0);
    ui_settings_save_deferred();
    break;
  case ID_SET_OFFICIAL:
    s.official_refresh = s.official_refresh ? 0 : 1;
    ui_board_epd_set_official_only(s.official_refresh);
    ui_settings_save_deferred();
    break;
  case ID_SET_REFRESH:
    app.push(new UiChoicePage("刷新模式", "选择阅读与界面的刷新方式",
                              kRefreshChoiceOptions, kRefreshModeCount,
                              refresh_mode_index(), apply_refresh_choice));
    return UiEventResult::HANDLED;
  case ID_SET_LOCK_STYLE:
  {
    int selected = s.lock_style;
    if (selected < 0 || selected > 3) selected = 0;
    app.push(new UiChoicePage("锁屏样式", "选择息屏后显示的画面",
                              kLockChoiceOptions, 4, selected, apply_lock_choice));
    return UiEventResult::HANDLED;
  }
  case ID_SET_SLEEP:
    app.push(new UiChoicePage("自动熄屏", "无操作多久后进入锁屏",
                              kSleepChoiceOptions, 5, sleep_choice_index(), apply_sleep_choice));
    return UiEventResult::HANDLED;
  default:
    return UiEventResult::IGNORED;
  }
  app.markDirty();
  return UiEventResult::HANDLED;
}

UiEventResult SettingsSubPage::onInput(UiApp &app, const UiInput &input)
{
  if (input.gesture == UiGesture::SWIPE_RIGHT && input.start_x < 160)
  {
    app.requestPop(1);
    return UiEventResult::HANDLED;
  }
  return UiEventResult::IGNORED;
}
