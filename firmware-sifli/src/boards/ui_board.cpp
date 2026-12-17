/**
 * ui_board.cpp — src/ui/ui_board.h 的板级实现
 *
 * 这是 UI 前端与板级驱动之间唯一的函数级桥接点：
 * UI 只认识 ui_board_* 接口；具体芯片/板级细节收敛在这里。
 * 换板子时只需替换本文件的转发目标（或按板级宏分支）。
 */
#include "ui/ui_board.h"
#include <rtconfig.h>

extern "C"
{
  /* src/boards/display_dbi/epd_display.c */
  void epd_display_request_full(void);
  void epd_display_request_gl16(void);
  void epd_display_request_partial(void);
  void epd_display_request_reinforce(void);
  void epd_display_power_down(void);
  int epd_display_scan_busy(void);
  void set_part_disp_times(int val);
  void epd_display_set_official_only(int on);
}

#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
extern "C"
{
  /* sf32-oed-epd_bc601/bc601_epd_power.c */
  void bc601_frontlight_apply(int cold_pct, int warm_pct);
  void bc601_frontlight_sleep(void);
  void bc601_frontlight_resume(void);
  extern int epd_panel_temperature;
}
#endif

extern "C"
{
  void ui_board_frontlight_apply(int cold_pct, int warm_pct)
  {
#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
    bc601_frontlight_apply(cold_pct, warm_pct);
#else
    (void)cold_pct;
    (void)warm_pct;
#endif
  }

  void ui_board_frontlight_sleep(void)
  {
#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
    bc601_frontlight_sleep();
#endif
  }

  void ui_board_frontlight_resume(void)
  {
#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
    bc601_frontlight_resume();
#endif
  }

  void ui_board_epd_request_full(void)    { epd_display_request_full(); }
  void ui_board_epd_request_gl16(void)    { epd_display_request_gl16(); }
  void ui_board_epd_request_partial(void) { epd_display_request_partial(); }
  void ui_board_epd_request_reinforce(void) { epd_display_request_reinforce(); }
  void ui_board_epd_power_down(void)      { epd_display_power_down(); }
  bool ui_board_epd_scan_busy(void)       { return epd_display_scan_busy() != 0; }

  void ui_board_epd_set_full_refresh_period(int period)
  {
    set_part_disp_times(period);
  }

  void ui_board_epd_set_official_only(int on)
  {
    epd_display_set_official_only(on);
  }

  int ui_board_panel_temperature(void)
  {
#if defined(BSP_USING_BOARD_SF32_OED_EPD_BC601)
    return epd_panel_temperature;
#else
    return 26;   /* 无温度传感器的板子：返回默认波形温区 */
#endif
  }
}