



#define GPIO_PIN_RESET(pin) (((pin) < 32) ? (((GPIO1_TypeDef *)hwp_gpio1)->DOCR0 = 1 << (pin)) : (((GPIO1_TypeDef *)hwp_gpio1)->DOCR1 = 1 << ((pin) - 32)))
#define GPIO_PIN_SET(pin)   (((pin) < 32) ? (((GPIO1_TypeDef *)hwp_gpio1)->DOSR0 = 1 << (pin)) : (((GPIO1_TypeDef *)hwp_gpio1)->DOSR1 = 1 << ((pin) - 32)))



#include <rtconfig.h>

#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
/* bc_601 的 EPD 时序脚。
 *
 * 来源：bc-601_v10 原厂固件 bsp_lcd_tp.c 的 BSP_LCD_PowerDown 反汇编，
 * 其中出现的一组 GPIO 编号按 BR 名字对应如下：
 *   CLK 18 / LE 20 / OE 21 / SPH 22 / STV 51 / CPV 53 / GMODE 54
 * ✗ 未核实：这组映射是从反汇编的 movs 立即数推出来的，
 *   首次上电请改 boards/display_dbi/epd_pin_defs.h 里的数字核对波形输出。
 */
#define EPD_CLK    18
#define EPD_LE     20
#define EPD_OE     21
#define EPD_SPH    22
#define EPD_STV    51
#define EPD_CPV    53
#define EPD_GMODE  54

/* bc_601: TPS_* 焊盘被复用为 AW9523B I2C3(PA38/PA20) 等，不能按 GPIO 驱动 */
#define TPS_WAKEUP_H_hs() do {} while (0)
#define TPS_WAKEUP_L_hs() do {} while (0)
#define TPS_PWRCOM_H_hs() do {} while (0)
#define TPS_PWRCOM_L_hs() do {} while (0)
#define TPS_PWRUP_H_hs()  do {} while (0)
#define TPS_PWRUP_L_hs()  do {} while (0)
#else
#define TPS_WAKEUP_H_hs() GPIO_PIN_SET(TPS_WAKEUP)
#define TPS_WAKEUP_L_hs() GPIO_PIN_RESET(TPS_WAKEUP)

#define TPS_PWRCOM_H_hs() GPIO_PIN_SET(TPS_PWRCOM)
#define TPS_PWRCOM_L_hs() GPIO_PIN_RESET(TPS_PWRCOM)

#define TPS_PWRUP_H_hs() GPIO_PIN_SET(TPS_PWRUP)
#define TPS_PWRUP_L_hs() GPIO_PIN_RESET(TPS_PWRUP)
#endif

#define EPD_CLK_H_hs() GPIO_PIN_SET(EPD_CLK)
#define EPD_CLK_L_hs() GPIO_PIN_RESET(EPD_CLK)

#define EPD_LE_H_hs() GPIO_PIN_SET(EPD_LE)
#define EPD_LE_L_hs() GPIO_PIN_RESET(EPD_LE)

#define EPD_OE_H_hs() GPIO_PIN_SET(EPD_OE)
#define EPD_OE_L_hs() GPIO_PIN_RESET(EPD_OE)

#define EPD_SPH_H_hs() GPIO_PIN_SET(EPD_SPH)
#define EPD_SPH_L_hs() GPIO_PIN_RESET(EPD_SPH)

#define EPD_STV_H_hs() GPIO_PIN_SET(EPD_STV)
#define EPD_STV_L_hs() GPIO_PIN_RESET(EPD_STV)

#define EPD_CPV_H_hs() GPIO_PIN_SET(EPD_CPV)
#define EPD_CPV_L_hs() GPIO_PIN_RESET(EPD_CPV)

#define EPD_GMODE_H_hs() GPIO_PIN_SET(EPD_GMODE)
#define EPD_GMODE_L_hs() GPIO_PIN_RESET(EPD_GMODE)