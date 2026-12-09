



#define GPIO_PIN_RESET(pin) (((pin) < 32) ? (((GPIO1_TypeDef *)hwp_gpio1)->DOCR0 = 1 << (pin)) : (((GPIO1_TypeDef *)hwp_gpio1)->DOCR1 = 1 << ((pin) - 32)))
#define GPIO_PIN_SET(pin)   (((pin) < 32) ? (((GPIO1_TypeDef *)hwp_gpio1)->DOSR0 = 1 << (pin)) : (((GPIO1_TypeDef *)hwp_gpio1)->DOSR1 = 1 << ((pin) - 32)))



#include <rtconfig.h>

#ifdef BSP_USING_BOARD_SF32_OED_EPD_BC601
/* EPD 时序脚由 sf32-oed-epd_base/Kconfig.board 提供
 * （EPD_CLK=4 / LE=9 / OE=5 / SPH=6 / STV=0 / CPV=1 / GMODE=3，
 * 数据线 D0..D7 = 7/8/37/39/40/41/42/43）。
 * 之前这里按反汇编猜过一组 18/20/21/22/51/53/54，与官方定义完全不符，
 * 已删除——猜的值会让面板收到错误的时序信号。 */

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