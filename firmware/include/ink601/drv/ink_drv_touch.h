/* ink_drv_touch.h —— GT6972 触摸（I2C1 0x5D，IRQ = PA26）
 *
 * 触摸是墨水屏上唯一的高频输入源：GT6972 自带手势引擎，固件只需读点。
 * 注意 PA26 不在 AON 唤醒源里，standby 下触摸不可唤醒（见 ink_svc_power.h）。
 */
#ifndef INK601_DRV_INK_DRV_TOUCH_H
#define INK601_DRV_INK_DRV_TOUCH_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef struct {
    uint8_t id;
    int16_t x;
    int16_t y;
    uint8_t pressure;
    bool down;
} ink_touch_point_t;

typedef struct {
    uint8_t count;
    ink_touch_point_t pts[INK_TOUCH_MAX_POINTS];
} ink_touch_frame_t;

ink_err_t ink_touch_init(void);
ink_err_t ink_touch_reset(void);
/* 读一帧。count==0 表示无触摸。 */
ink_err_t ink_touch_read(ink_touch_frame_t *out);
/* 触摸是否处于「有手指」状态（用于在 LIGHT/DEEP 下保持唤醒）。 */
bool ink_touch_is_down(void);

/* 主机测试钩子：注入一帧触摸点。 */
void ink_touch_host_inject(const ink_touch_frame_t *frame);

#endif /* INK601_DRV_INK_DRV_TOUCH_H */
