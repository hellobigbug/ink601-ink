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
void ui_board_epd_request_gl16(void);     /* GL16 灰阶差分（不闪） */
void ui_board_epd_request_partial(void);  /* 快速局刷（纯黑白） */
void ui_board_epd_request_reinforce(void); /* 隐形全刷：清残影但不黑屏 */
/* 空闲下电（唤醒刷新时重新上电） */
void ui_board_epd_power_down(void);
/* 墨水屏扫描进行中（true 时不要做耗 CPU 的预绘，避免拖慢正在刷新的画面） */
bool ui_board_epd_scan_busy(void);
/* 全刷周期 → 驱动局刷计数：N>0 每 N 次局刷插一次全刷；0 每次全刷；-1 极速黑白 */
void ui_board_epd_set_full_refresh_period(int period);
/* 「全局官方刷新」：1 = 禁用自造快速表，所有刷新走官方波形 */
void ui_board_epd_set_official_only(int on);

/* ---- 硬件信息 ---- */
/* 面板温度（℃）：FP9931 初始化时读取，供设置页硬件信息展示 */
int ui_board_panel_temperature(void);

#ifdef __cplusplus
}
#endif