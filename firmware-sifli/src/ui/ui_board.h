#pragma once
/**
 * ui_board.h — UI 前端 → 板级能力的统一接口
 *
 * 前端（src/ui 各页面与 main.cpp 的应用编排）只 include 本头文件，
 * 不再散落 extern 板级私有函数（bc601_frontlight_* / epd_display_request_* /
 * set_part_disp_times / epd_panel_temperature 等）。
 *
 * 板级实现见 src/boards/ui_board.cpp：
 *   - EPD 刷新/下电/全刷周期 → src/boards/display_dbi/epd_display.c
 *   - 前光/面板温度         → sf32-oed-epd_bc601/bc601_epd_power.c（仅 bc601）
 *
 * 其余跨层能力的既有约定：
 *   - 电池快照：UiServices::battery()/batteryPercent()/batteryCharging()（ui_core.h，
 *     由 main.cpp 注入 Battery*，页面只读）
 *   - 休眠/关机/重绘请求：ui_request_sleep / ui_request_shutdown / ui_request_redraw
 *     （ui_core.h 声明、ui_core.cpp 定义；按键驱动与页面置位，main 循环消费）
 *   - USB 存储状态：main.cpp 的 usb_msc_configured()（应用编排层，UI 不直接访问）
 */

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 前光（冷/暖双通道，0-100 百分比） ---- */
void ui_board_frontlight_apply(int cold_pct, int warm_pct);
/* 空闲休眠：关前光（记住当前亮度） */
void ui_board_frontlight_sleep(void);
/* 唤醒：恢复休眠前的前光亮度 */
void ui_board_frontlight_resume(void);

/* ---- EPD 刷新波形请求（置标志，下一次 flush_display 生效） ---- */
void ui_board_epd_request_full(void);     /* GC16 全刷（清残影，会闪） */
void ui_board_epd_request_white_full(void); /* 白场全刷：先推白再落位，不黑闪 */
void ui_board_epd_request_gl16(void);     /* GL16 灰阶差分（不闪） */
void ui_board_epd_request_gl16_clean(void);  /* GL16 + 白底对角维护(默认 1 推黑+5 推白) + 黑字维护（翻页/UI 控件清残影） */
void ui_board_epd_request_partial(void);  /* 快速局刷（纯黑白） */
void ui_board_epd_request_fast_bw(void);  /* 抗锯齿快翻：量化黑白 10 帧，停顿后再 GL16 补灰阶 */
bool ui_board_epd_fast_mode_active(void); /* 当前是否启用快速黑白表（极速模式且非官方全局） */
void ui_board_epd_request_reinforce(void); /* 隐形全刷：清残影但不黑屏 */
void ui_board_epd_request_all_rows(void);
/* 小控件局部刷新：下一次 GL16 clean 只驱动 UI x 区间 [x0,x1) 对应的栅极行，
 * 区间外不驱动。调用方保证本帧变化全在区间内（见 epd_display.c 说明）；
 * 与整页意图同帧出现时自动作废。clear 用于撤销尚未消费的脏区。 */
void ui_board_epd_request_region(int x0, int x1);
void ui_board_epd_clear_region(void);
void ui_board_epd_request_gray_reland(void);
void ui_board_epd_request_reland_black(void);  /* 全刷之后：黑字按“从白落位”重新驱动 */  /* 空闲补刷：只把灰色像素重新落位 */  /* 整页全行刷新：消除页边竖向侧痕 */
/* 空闲下电（唤醒刷新时重新上电） */
void ui_board_epd_power_down(void);
/* 墨水屏扫描进行中（true 时不要做耗 CPU 的预绘，避免拖慢正在刷新的画面） */
bool ui_board_epd_scan_busy(void);
/* 全刷周期 → 驱动局刷计数：N>0 每 N 次局刷插一次全刷；0 每次全刷；-1 极速黑白 */
void ui_board_epd_set_full_refresh_period(int period);
/* 「全局官方刷新」：1 = 禁用自造快速表，所有刷新走官方波形 */
void ui_board_epd_set_official_only(int on);
/* 刷屏电源常驻（实验项）：连续刷新之间不上下电，省约 60ms/次。
 * 电源轨持续带电可能干扰触摸感应，默认关闭，开启后需实测触摸。 */
void ui_board_epd_set_power_hold(int on);
int ui_board_epd_get_power_hold(void);
/* 水波纹全刷错相揭示（实验）：1=周期清屏白闪沿翻页方向分带扫过。 */
void ui_board_epd_set_ripple_wipe(int on);
void ui_board_epd_set_ripple_steps(int steps);   /* 水波纹拆步数 1-32（读页面翻页扫过细度） */
/* 灰阶差分表方向性推白增强相位数（实验，0=关）。 */
void ui_board_epd_set_white_boost(int n);

/* ---- 硬件信息 ---- */
/* 面板温度（℃）：FP9931 初始化时读取，供设置页硬件信息展示 */
int ui_board_panel_temperature(void);

#ifdef __cplusplus
}
#endif
