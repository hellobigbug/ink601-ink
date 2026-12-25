/* svc_crc.c —— 自定 CRC32（MSB-first，非 zlib）
 *
 * 查表版用于热路径（OTA 整分区校验），逐位版只作为测试用的参考实现：
 * 两个实现必须给出同一个值，否则说明查表生成有错。
 */
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/hal/ink_hal.h"

static uint32_t s_crc_table[256];
static volatile uint8_t s_crc_ready;

static void crc_build_table(void)
{
    uint32_t i;
    uint32_t j;

    for (i = 0; i < 256u; ++i) {
        uint32_t c = i << 24;
        for (j = 0; j < 8u; ++j) {
            /* MSB-first：最高位为 1 才异或多项式，且多项式不反射。 */
            c = (c & 0x80000000u) ? ((c << 1) ^ INK_CRC32_POLY) : (c << 1);
        }
        s_crc_table[i] = c;
    }
    s_crc_ready = 1u;
}

uint32_t ink_crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;

    if (s_crc_ready == 0u) {
        crc_build_table();
    }
    if (p == NULL) {
        return crc;
    }
    for (i = 0; i < len; ++i) {
        crc = (crc << 8) ^ s_crc_table[((crc >> 24) ^ (uint32_t)p[i]) & 0xFFu];
    }
    return crc;
}

uint32_t ink_crc32(const void *data, size_t len)
{
    /* 初值 0xFFFFFFFF，**不做终值异或** —— 这是与 zlib 最容易搞混的地方。 */
    return ink_crc32_update(INK_CRC32_INIT, data, len);
}

uint32_t ink_crc32_bitwise(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = INK_CRC32_INIT;
    size_t i;
    uint32_t j;

    if (p == NULL) {
        return crc;
    }
    for (i = 0; i < len; ++i) {
        crc ^= (uint32_t)p[i] << 24;
        for (j = 0; j < 8u; ++j) {
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ INK_CRC32_POLY) : (crc << 1);
        }
    }
    return crc;
}

uint32_t ink_crc32_fast(const void *data, size_t len)
{
#if defined(INK_HOST)
    /* 主机没有 CRC 外设，直接走软件实现，保证与目标上硬件加速的结果一致可测。 */
    return ink_crc32(data, len);
#else
    /* 目标：CRC 外设基址 0x50048000。大块用它，小块走软件（外设有启动开销）。 */
    if (len >= 4096u) {
        return ink_hal_crc32(data, len, INK_CRC32_INIT);
    }
    return ink_crc32(data, len);
#endif
}
