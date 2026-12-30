/*
 * ui_refresh.cpp — 刷新策略的唯一决策点。实现见 ui_refresh.h。
 *
 * 优先级（高到低）：
 *   1. 开机第一帧 / 页面要求先刷白  → 白场两步刷新
 *   2. CLEAN（强全刷）            → GC16 全刷
 *   3. WHITE_FULL                 → 白场全刷（不黑闪）
 *   4. REINFORCE                  → 隐形全刷
 *   5. GRAY_ONCE                  → GL16 灰阶差分
 *   6. 水波纹翻页                  → 错相揭示
 *   7. 快速页 + 灰阶必须一次到位    → GL16
 *   8. 快速页 + 极速黑白可用        → 10 帧快表，欠一次润色
 *   9. 快速页                      → 12 帧局刷，每 16 次插一次隐形全刷
 *  10. 其它                        → 驱动自己按周期决定
 *
 * 改顺序、改参数、加新意图都只动这一个文件。
 */
#include "ui_refresh.h"

#include <string.h>
#include <rtthread.h>
#include <finsh.h>

#include "Renderer/Renderer.h"
#include "ui_board.h"
#include "ui_core.h"
#include "ui_settings.h"
#include "ui_settings.h"

namespace
{
/* ---- 一次性意图 ---- */
bool s_full_once = false;
bool s_white_once = false;      /* 下一帧先整屏刷白 */
bool s_gl16_once = false;
bool s_gl16_clean_once = false;
bool s_reinforce_once = false;
bool s_white_full_once = false;
bool s_all_rows_once = false;
bool s_fast_bw_once = false;
bool s_gray_pending = false;    /* 快翻之后欠一次 GL16 抗锯齿润色 */
bool s_gray_content = false;    /* 当前帧含封面 / 插图，弱补刷会让灰阶边缘发糊 */
int s_wipe_dir = 0;

/* ---- 计数器 ---- */
int s_fast_count = 0;           /* 快速局刷计数 */
int s_switch_count = 0;         /* 整页切换计数 */
bool s_switch_polish = false;   /* 整页切换后欠一次 GL16 收敛 */
rt_tick_t s_last_tick = 0;      /* 最近一次刷屏时刻 */
bool s_boot_cleaned = false;    /* 开机第一帧一定先整屏刷白 */

/* ---- 可调参数（msh antifade / pagesw） ---- */
int s_switch_clean_idle_ms = 2000;      /* 停手多久后清残影 */
int s_switch_clean_idle_gray_ms = 700;
int s_switch_clean_max = 8;             /* 连续切换多少次强制清一次 */
int s_switch_polish_ms = 600;           /* 切换后多久补一次 GL16 收敛 */
int s_antifade_idle_ms = 0;            /* 静置抗衰减，0 = 关（关：放置几秒发灰就是它每隔 30s 补一次差分） */

const char *s_last_wave = "none";
/* Set by the caller right before ui_refresh_polish(): also re-land solid black text. */
static int s_polish_reland_black = 0;
unsigned s_frames = 0;

void note(const char *what)
{
  s_last_wave = what;
}
}  // namespace

extern "C" {

void ui_refresh_request(int what)
{
  switch (what)
  {
  case UI_REFRESH_CLEAN:
    /* A white-field full refresh is the stronger request for this frame. RootPage::resume()
     * runs after a quick-panel leave and used to replace it with GC16, which drove the gray
     * panel directly into the gray home artwork and made the result soft. */
    if (s_white_full_once) break;
    s_reinforce_once = false;
    s_fast_bw_once = false;
    s_gl16_clean_once = false;
    s_gl16_once = false;
    s_gray_pending = false;
    s_full_once = true;
    break;
  case UI_REFRESH_WHITE_FIRST:
    s_white_full_once = false;
    s_reinforce_once = false;
    s_fast_bw_once = false;
    s_gl16_clean_once = false;
    s_gl16_once = false;
    s_gray_pending = false;
    s_white_once = true;
    s_full_once = true;
    break;
  case UI_REFRESH_GRAY_ONCE:
    s_fast_bw_once = false;
    s_gray_pending = false;
    s_gl16_clean_once = false;
    s_gl16_once = true;
    break;
  case UI_REFRESH_GL16_CLEAN:
    s_fast_bw_once = false;
    s_gray_pending = false;
    s_gl16_once = false;
    s_gl16_clean_once = true;
    /* 整栏/面板级内容替换（页面切换、浮层分页、大变化）：连续计数清零，
     * 只有真正的小控件点击（fast_page 分支）才累计到 16 次触发白场全刷。 */
    s_fast_count = 0;
    break;
  case UI_REFRESH_REINFORCE:
    s_fast_bw_once = false;
    s_gl16_clean_once = false;
    s_gl16_once = false;
    s_gray_pending = false;
    s_reinforce_once = true;
    break;
  case UI_REFRESH_ALL_ROWS:
    s_all_rows_once = true;
    break;
  case UI_REFRESH_WHITE_FULL:
    /* The page entering asks for a white full refresh. A plain full refresh left pending
     * by the page being left would take priority and turn this into a black-flashing GC16. */
    s_full_once = false;
    s_reinforce_once = false;
    s_fast_bw_once = false;
    s_gl16_clean_once = false;
    s_gl16_once = false;
    s_gray_pending = false;
    s_white_full_once = true;
    break;
  case UI_REFRESH_FAST_BW:
    s_gl16_clean_once = false;
    s_gl16_once = false;
    s_gray_pending = false;
    s_fast_bw_once = true;
    break;
  default:
    break;
  }
}

void ui_refresh_page_switch(int direction, int ripple_on)
{
  /* 页面明确要求先刷白（照片）：保留两步刷新，不覆盖。 */
  if (s_white_once) return;
  /* 整页切换是这一帧的最终意图。页面 enter()/resume() 遗留的请求全部清掉，
   * 避免同一帧由多个模块争抢波形。 */
  s_full_once = false;
  s_white_full_once = false;
  s_reinforce_once = false;
  s_fast_bw_once = false;
  s_gl16_once = false;
  s_gl16_clean_once = false;
  s_all_rows_once = false;
  s_gray_pending = false;
  if (ripple_on)
  {
    /* 水波纹错相揭示：GC16 全刷按条带沿方向扫过，残影一次清干净，不整屏黑闪。
     * 之后不再补任何清屏——补的那一次要么黑闪要么整屏泛白，用户明确不要。 */
    s_full_once = false;
    s_gl16_once = false;
    s_reinforce_once = false;
    s_switch_polish = false;
    /* 幅度按 ±2 传：让页面切换也走「清洁灰阶差分 + 白底/黑字维护」表（与阅读翻页一致）；
     * 之前传 ±1 走的是官方普通差分表（对角项 0、不重落白底），页面一切换就叠一层残影。 */
    s_wipe_dir = (direction < 0) ? -2 : 2;
    /* 连续切换保护不能在这里清零：以前每次水波纹都清 s_switch_count，
     * 默认开启水波纹时“连续切 8 次后白场全刷清残影”永远不会触发。 */
    if (++s_switch_count >= s_switch_clean_max)
    {
      s_switch_count = 0;
      s_wipe_dir = 0;
      s_white_full_once = true;   /* 连续切换太多次：从白场重新落位，避免残影累积 */
    }
    return;
  }
  /* 整页切换走一次清洁灰阶差分（带白底 / 黑字对角维护），不黑闪；
   * 水波纹关掉时也用它，不再落到不带白底维护的普通差分表。 */
  s_gl16_clean_once = true;
  /* One GL16 frame already resolves the page transition. A delayed second pass
   * made thin UI and reader glyph edges appear gray on this panel. */
  s_switch_polish = false;
  if (++s_switch_count >= s_switch_clean_max)
  {
    s_switch_count = 0;
    s_white_full_once = true;   /* 连续切换太多次：从白场重新落位，避免灰阶直接互转发糊 */
  }
}

void ui_refresh_cancel_wipe(void) { s_wipe_dir = 0; }

int ui_refresh_white_first(Renderer *r)
{
  if (!r) return 0;
  /* 白场全刷本身已经包含整屏推白和落位。开机首帧不能再额外排一个 GC16，
   * 否则它会排在白场全刷前面并把后者覆盖掉。 */
  if (s_white_full_once)
  {
    s_boot_cleaned = true;
    return 0;
  }
  uint8_t *fb = r->raw_framebuffer();
  if (!fb) return 0;
  const bool requested = s_white_once;
  if (s_boot_cleaned && !requested) return 0;
  s_boot_cleaned = true;
  s_full_once = true;
  memset(fb, 0xFF, (size_t)UiTheme::SCREEN_W * UiTheme::SCREEN_H / 2);
  r->flush_display();
  if (requested)
  {
    /* 页面明确要求的两步刷新：只需等白色这一帧被提交（快照进扫描缓冲），
     * 不必等它刷完——画面帧随后提交时会被推迟到白场扫描结束才真正上屏，
     * 顺序由扫描信号量保证。以前连扫描完成一起等（最长 600×5ms 阻塞
     * 主循环），照片打开白白多等一整轮扫描。仍保留超时兜底：提交一直
     * 不成功时按旧行为继续画（画面顶替白帧，等于没先刷白，但不卡死）。 */
    for (int i = 0; i < 600 && r->flush_pending(); ++i)
    {
      r->poll_rescan();
      if (r->flush_pending()) rt_thread_mdelay(5);
    }
  }
  s_white_once = false;
  return 1;
}

const char *ui_refresh_frame(Renderer *r, const UiFrame *f)
{
  UiFrame d = {1, 0, 0, 0, 0, 0};
  if (f) d = *f;
  s_frames++;

  s_gray_content = d.gray_exact != 0;

  const int wipe_dir = s_wipe_dir;
  s_wipe_dir = 0;
  const bool wipe_now = wipe_dir && !s_full_once && !s_reinforce_once && !s_gl16_once;
  if (wipe_now && !s_white_full_once && r)
  {
    r->request_page_wipe(wipe_dir);
    /* 水波纹直接揭示本身走 GL16 + 白/黑维护，不再叠加快翻或停顿补刷。 */
    s_gray_pending = false;
    s_fast_count = 0;
  }

  const bool had_all_rows = s_all_rows_once;
  if (s_all_rows_once)
  {
    s_all_rows_once = false;
    ui_board_epd_request_all_rows();
  }

  /* 小控件局部刷新：无更强整页意图时走 GL16 clean + 驱动脏区（只驱动
   * 脏区 x 条带）。连续局刷计数与小控件点击共用 s_fast_count：攒到
   * 32 次（与驱动 FAST_CLEAN_LIMIT 一致）改走白场全刷清残影；停手
   * 6 秒且攒够 6 次由 ui_refresh_idle 提前清。任一整页意图在场时
   * 脏区作废；无脏区的帧也清掉驱动里可能残留的旧脏区（推迟帧被
   * 新帧顶替时，旧脏区绝不能裁剪新画面）。 */
  bool region_now = false;
  if (d.region_x1 > d.region_x0 && !s_full_once && !s_white_full_once &&
      !s_reinforce_once && !s_fast_bw_once && !s_gl16_once &&
      !s_gl16_clean_once && !wipe_now && !had_all_rows)
  {
    if (++s_fast_count >= 32)
    {
      s_fast_count = 0;
      s_white_full_once = true;   /* 连续局刷到上限：白场全刷清残影 */
      ui_board_epd_clear_region();
    }
    else
    {
      region_now = true;
      s_gl16_clean_once = true;
      ui_board_epd_request_region(d.region_x0, d.region_x1);
    }
  }
  else
  {
    ui_board_epd_clear_region();
  }

  const char *wave = "driver";
  if (s_full_once)
  {
    s_full_once = false;
    s_gl16_once = false;
    s_gl16_clean_once = false;
    s_reinforce_once = false;
    s_gray_pending = false;
    s_white_full_once = false;
    s_fast_bw_once = false;
    ui_board_epd_request_full();
    s_fast_count = 0;
    /* A clean refresh is final for the current frame. Do not schedule a delayed
     * second waveform against the same image; on this panel it creates gray text halos. */
    s_switch_count = 0;
    s_switch_polish = false;
    wave = "full";
  }
  else if (s_white_full_once)
  {
    s_white_full_once = false;
    s_gl16_once = false;
    s_gl16_clean_once = false;
    s_gray_pending = false;
    ui_board_epd_request_white_full();
    s_fast_count = 0;
    wave = "white_full";
  }
  else if (s_reinforce_once)
  {
    s_reinforce_once = false;
    s_gl16_once = false;
    s_gl16_clean_once = false;
    s_gray_pending = false;
    ui_board_epd_request_reinforce();
    s_fast_count = 0;
    wave = "reinforce";
  }
  else if (s_fast_bw_once)
  {
    s_fast_bw_once = false;
    s_gray_pending = false;
    ui_board_epd_request_fast_bw();
    wave = "fast_bw";
  }
  else if (s_gl16_clean_once)
  {
    s_gl16_clean_once = false;
    s_gray_pending = false;
    ui_board_epd_request_gl16_clean();
    wave = region_now ? "gl16_region" : "gl16_clean";
  }
  else if (s_gl16_once)
  {
    s_gl16_once = false;
    s_gray_pending = false;
    ui_board_epd_request_gl16();
    wave = "gl16";
  }
  else if (wipe_now)
  {
    wave = "wipe";   /* 只发水波纹清屏请求，见渲染器的 wipe 优先路径 */
  }
  else if (d.fast_page && d.gray)
  {
    if (d.gray_exact)
    {
      /* 含插图 / 照片的页面不能走极速黑白（会把整幅图量化成两级，之后 GL16 按驱动记住的
       * 灰阶旧状态做差分、驱动量为零，模糊补不回来）。改走清洁灰阶差分：它同样是官方
       * 灰阶差分表，不量化灰阶，但额外做白底 / 黑字对角维护，小控件重绘不再攒残影。 */
      s_gray_pending = false;
      ui_board_epd_request_gl16_clean();
      wave = "gl16_clean";
    }
    else if (ui_board_epd_fast_mode_active())
    {
      /* 极速模式只做一遍快速刷新，不再安排延迟补刷，避免每页先粗后细。 */
      s_gray_pending = false;
      ui_board_epd_request_fast_bw();
      wave = "fast_bw";
    }
    else
    {
      /* UI 内部重绘（开关/滑条/切分栏等）：用清洁灰阶差分（带白底对角维护 + 黑字维护），
       * 普通 GL16 差分不维护白底，点来点去残影越积越重。帧数与 GL16 接近，不增加等待。 */
      s_gray_pending = false;
      ui_board_epd_request_gl16_clean();
      wave = "gl16_clean";
    }
  }
  else if (d.fast_page)
  {
    /* 快速页（纯黑白 UI 页，无灰阶内容）：每次点击都把白底/黑字重新维护，
     * 与 gl16_clean 同表；此前走 request_partial()（white_boost 表）只给"变白的像素"推白，
     * 没变化的白底不驱动，点来点去残影越积越重。
     * 极速黑白档（g_fast_mode）只影响阅读页翻页的快翻表：界面文字带抗锯齿灰阶时
     * partial 分支根本选不到 bw10 快表，只会落到不带白底维护的官方差分表，所以
     * UI 控件点击不论档位一律走清洁灰阶差分。 */
    if (++s_fast_count >= 16)
    {
      /* 连续小改 16 次：做一次无黑闪的白场全刷彻底清一遍（reinforce 在驱动里其实是
       * 会黑闪的 GC16，用户明确不要；白场全刷同样是全刷，但只泛白不黑闪）。 */
      s_fast_count = 0;
      s_gray_pending = false;
      ui_board_epd_request_white_full();
      wave = "white_full";
    }
    else
    {
      ui_board_epd_request_gl16_clean();
      s_gray_pending = false;
      wave = "gl16_clean";
    }
  }
  else if (d.gray)
  {
    /* 画面里有灰阶（抗锯齿字缘、封面、插图、照片）就必须走灰阶差分。
     * 交给驱动自己选的话，它会按 1% 阈值把零星灰阶直接压成纯黑白：
     * 字缘被削成两级所以发虚，封面和插图被压平发灰白。
     * 以前这条规则散在渲染器的 needs_gray_flush 兜底里，现在收在这里。 */
    s_gray_pending = false;
    ui_board_epd_request_gl16();
    wave = "gl16";
  }
  note(wave);
  return wave;
}

void ui_refresh_note_flush(void) { s_last_tick = rt_tick_get(); }

void ui_refresh_flush_direct(Renderer *r, int what)
{
  if (!r) return;
  ui_refresh_request(what);
  UiFrame frame;
  frame.gray = r->has_gray() ? 1 : 0;
  frame.fast_page = 0;
  frame.gray_exact = 1;
  frame.wipe_dir = 0;
  frame.region_x0 = 0;
  frame.region_x1 = 0;
  ui_refresh_frame(r, &frame);
  r->flush_display();
  ui_refresh_note_flush();
}

void ui_refresh_polish(Renderer *r)
{
  if (!r) return;
  ui_board_epd_request_gl16();
  /* The polish frame is identical to what is on the panel, so every row looks unchanged
   * and the driver would skip all of them as clean rows. The diagonal maintenance pulses
   * (white on white, black on black) are the whole point of this refresh: without driving
 * every row the static page fades grey and nothing ever compacts it again. */
  ui_board_epd_request_all_rows();
  /* No gray re-landing here: on text pages it re-drove the anti-aliased stroke edges every
   * 30 s and made the text look smeared. Illustrations are off by default; a full refresh
   * ("立即刷新") restores gray content when needed. */
  if (s_polish_reland_black)
  {
    ui_board_epd_request_reland_black();
    s_polish_reland_black = 0;
  }
  r->flush_display();
  s_last_tick = rt_tick_get();
  note("polish");
}

int ui_refresh_idle(Renderer *r, int dirty, int top_is_reader)
{
  if (!r) return UI_IDLE_NONE;
  /* 界面被冻结（诊断图、测试图）时不做任何空闲补刷：
   * 补刷是拿当前帧缓冲再推一遍差分，测试图会被它冲淡。 */
  if (ui_freeze) return UI_IDLE_NONE;
  /* 全刷之后不能再补差分。
   *
   * GC16 / 白场全刷 / 隐形全刷已经把每一个像素都重新驱动到位了，紧接着再来一次
   * GL16 差分，面板记住的旧状态和实际不符，算出来的驱动量是错的，画面会被冲淡——
   * 16 级色块上表现为第 5 级比第 3、4 级还黑。这正是"过渡时有几帧正常、随后发浅"
   * 的来源。 */
  const bool after_full = !strcmp(s_last_wave, "full") || !strcmp(s_last_wave, "white_full") ||
                     !strcmp(s_last_wave, "reinforce");
  const rt_tick_t now = rt_tick_get();
  const bool idle = !ui_board_epd_scan_busy() && !r->flush_pending();
  const rt_tick_t since = now - s_last_tick;
  /* A second differential pass immediately after a full refresh mismatches the panel's
   * clean state and visibly blurs both antialiased text and cover dither. Mark the clean
   * frame settled without sending that extra waveform. The normal 30s antifade policy
   * remains available later if the page is left idle. */
  if (after_full)
  {
    if (dirty || !idle || since < rt_tick_from_millisecond(1200)) return UI_IDLE_NONE;
    s_switch_count = 0;
    s_switch_polish = false;
    note("full_settled");
    return UI_IDLE_NONE;
  }

  /* 快翻后的抗锯齿润色：停顿 0.8 秒且屏刷空闲时补一次 GL16。 */
  if (s_gray_pending)
  {
    if (idle && since >= rt_tick_from_millisecond(800))
    {
      s_gray_pending = false;
      ui_refresh_polish(r);
      return UI_IDLE_POLISH;
    }
    return UI_IDLE_NONE;
  }
  /* Page changes get one transition refresh. Repeated idle GL16 passes were visible
   * as gray halos on text, so residue cleanup is left to the switch-count full refresh
   * and the slower static-page antifade path below. */
  s_switch_polish = false;
  if (s_switch_count > 0 && since >= rt_tick_from_millisecond(s_switch_clean_idle_ms))
    s_switch_count = 0;
  /* 静置抗衰减：GL16 的对角项只有维护脉冲，白再推白、黑再推黑，画面不变也不闪，
   * 是唯一能把已经回弹发灰的画面重新压实、又不会打断阅读的手段。 */
  /* Dithered artwork is already landed by its page refresh. A later five-frame GL16
   * maintenance pass changes the perceived gray levels and blurs the picture. Leave it
   * untouched until the next natural page refresh or a manual full refresh. */
  if (!s_gray_content && s_antifade_idle_ms > 0 && !dirty && idle &&
      since >= rt_tick_from_millisecond(s_antifade_idle_ms))
  {
    ui_refresh_polish(r);
    return UI_IDLE_POLISH;
  }
  /* 局刷攒够次数且停手够久：做一次隐形全刷。 */
  if (dirty || s_fast_count < 6) return UI_IDLE_NONE;
  if (since < rt_tick_from_millisecond(6000)) return UI_IDLE_NONE;
  if (top_is_reader) return UI_IDLE_NONE;
  /* 停手 6 秒且期间点过 6 下：白场全刷清一次（不黑闪）。 */
  s_white_full_once = true;
  return UI_IDLE_REDRAW;
}

void ui_refresh_dump(void)
{
  rt_kprintf("[refresh] last=%s frames=%u fast=%d switch=%d polish=%d gray_pending=%d\n",
             s_last_wave, s_frames, s_fast_count, s_switch_count, (int)s_switch_polish,
             (int)s_gray_pending);
  rt_kprintf("[refresh] pending: full=%d white=%d gl16=%d reinforce=%d white_full=%d\n",
             (int)s_full_once, (int)s_white_once, (int)s_gl16_once,
             (int)s_reinforce_once, (int)s_white_full_once);
}

}  // extern "C"

/* ---- 运行期可调（msh） ---- */
static int antifade_cmd(int argc, char **argv)
{
  if (argc >= 2) s_antifade_idle_ms = atoi(argv[1]);
  rt_kprintf("[antifade] idle=%dms (0=off)\n", s_antifade_idle_ms);
  return 0;
}
MSH_CMD_EXPORT(antifade_cmd, antifade ms - idle anti-fade GL16 interval 0=off);

static int pagesw_cmd(int argc, char **argv)
{
  if (argc >= 5)
  {
    s_switch_polish_ms = atoi(argv[1]);
    s_switch_clean_idle_ms = atoi(argv[2]);
    s_switch_clean_idle_gray_ms = atoi(argv[3]);
    s_switch_clean_max = atoi(argv[4]);
    if (s_switch_polish_ms < 100) s_switch_polish_ms = 100;
    if (s_switch_clean_idle_ms < 300) s_switch_clean_idle_ms = 300;
    if (s_switch_clean_idle_gray_ms < 300) s_switch_clean_idle_gray_ms = 300;
    if (s_switch_clean_max < 2) s_switch_clean_max = 2;
  }
  rt_kprintf("[pagesw] polish=%dms clean_idle=%dms clean_idle_gray=%dms clean_max=%d\n",
             s_switch_polish_ms, s_switch_clean_idle_ms, s_switch_clean_idle_gray_ms,
             s_switch_clean_max);
  return 0;
}
MSH_CMD_EXPORT(pagesw_cmd, pagesw polish_ms clean_idle_ms clean_idle_gray_ms clean_max);

static int refreshdump_cmd(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  ui_refresh_dump();
  return 0;
}
MSH_CMD_EXPORT(refreshdump_cmd, refreshdump - current refresh policy state);
