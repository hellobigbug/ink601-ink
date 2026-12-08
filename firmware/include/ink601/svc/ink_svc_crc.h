/* ink_svc_crc.h —— 自定 CRC32（ADR-15）
 *
 * 算法：MSB-first，多项式 0x04C11DB7，初值 0xFFFFFFFF，**无终值异或**。
 * 这组参数等价 CRC-32/MPEG-2，与原厂 OTA 一致。
 *
 * 明确不是 zlib CRC-32：zlib 是反射（LSB-first）+ 终值异或 0xFFFFFFFF，
 * 两者对同一段数据的值完全不同。原厂两套 CRC 混用是历史坑（ADR-15），
 * 这里只保留一套，并在测试里同时断言「等于 MPEG-2 校验值」和「不等于 zlib 值」。
 */
#ifndef INK601_SVC_INK_SVC_CRC_H
#define INK601_SVC_INK_SVC_CRC_H

#include "ink601/ink_types.h"

#define INK_CRC32_POLY 0x04C11DB7u
#define INK_CRC32_INIT 0xFFFFFFFFu

/* 一次性计算。 */
uint32_t ink_crc32(const void *data, size_t len);

/* 续算：把上一段的结果作为 seed 传进来，用于分块流式计算 OTA 包 CRC。 */
uint32_t ink_crc32_update(uint32_t crc, const void *data, size_t len);

/* 逐位参考实现：不查表，用于在测试里交叉验证查表实现的正确性。 */
uint32_t ink_crc32_bitwise(const void *data, size_t len);

/* 硬件加速入口：内部优先用 CRC 外设（0x50048000），失败回退软件。
 * 主机侧直接走软件，保证两条路径的数值一致可测。 */
uint32_t ink_crc32_fast(const void *data, size_t len);

#endif /* INK601_SVC_INK_SVC_CRC_H */
