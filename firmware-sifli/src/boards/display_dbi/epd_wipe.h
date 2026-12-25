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
/* 每列（物理 row）所属的竖条带序号（0 最先开始）：direction>0 右→左，
 * direction<0 左→右；与 epd_wipe_rows 的分段边界完全一致。 */
static inline unsigned epd_wipe_row_stage(uint32_t rows, uint32_t row, unsigned stages,
                                          int direction)
{
    if (stages < 1) stages = 1;
    if (row >= rows) return stages - 1;
    const uint32_t idx = direction > 0 ? row : (rows - 1 - row);
    const uint32_t stage = (uint32_t)(((uint64_t)(idx + 1) * stages - 1) / rows);
    return stage < stages ? (unsigned)stage : stages - 1;
}
