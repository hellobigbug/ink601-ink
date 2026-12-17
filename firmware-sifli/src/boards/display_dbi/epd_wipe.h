#pragma once
#include <stdint.h>

/* 竖屏 UI 右侧对应物理 row 0。每段只对当前行执行旧->目标过渡。
 * 位宽沿用 epd_display 的 4 像素打包格式；纯函数便于主机验证。 */
static inline void epd_wipe_rows(uint32_t rows, unsigned stage, unsigned stages,
                                 int direction, uint32_t *begin, uint32_t *end)
{
    const uint32_t from = stage * rows / stages;
    const uint32_t to = (stage + 1) * rows / stages;
    *begin = direction > 0 ? from : rows - to;
    *end = direction > 0 ? to : rows - from;
}
static inline uint32_t epd_wipe_transition(uint32_t previous, uint32_t target, int active)
{
    const uint32_t old = previous & 0x0f0f0f0fu;
    return (old << 4) | (active ? target & 0x0f0f0f0fu : old);
}
