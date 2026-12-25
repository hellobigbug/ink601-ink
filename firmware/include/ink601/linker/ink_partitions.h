/* ink_partitions.h —— ADR-02 分区表
 *
 * 两处使用：
 *   1. 链接脚本 sf32lb52x_nand.ld 用它生成 MEMORY / 分区校验表；
 *   2. OTA 服务用它判断「这个分区能不能进升级包」（user / nvm 永不）。
 * 做成头文件而不是 .ld 里的魔法数字，是为了让 C 侧与链接侧共用同一份真源。
 */
#ifndef INK601_LINKER_INK_PARTITIONS_H
#define INK601_LINKER_INK_PARTITIONS_H

#include "ink601/ink_types.h"

#define INK_PART_ALIGN (128u * 1024u) /* 所有分区起始按 128 KB 对齐 */

typedef enum {
    INK_PART_NONE = 0,
    INK_PART_FTABLE = 1,
    INK_PART_FTABLE_B = 2,
    INK_PART_BOOTLOADER = 3,
    INK_PART_SYS = 4,
    INK_PART_APP_A = 5,
    INK_PART_APP_B = 6,
    INK_PART_SYSRES_A = 7,
    INK_PART_SYSRES_B = 8,
    INK_PART_USER = 9,
    INK_PART_NVM = 10,
    INK_PART_RESERVED = 11,
    INK_PART_COUNT
} ink_part_id_t;

#define INK_PART_ADDR_FTABLE 0x62000000u
#define INK_PART_SIZE_FTABLE 0x00004000u /* 16 KB */
#define INK_PART_ADDR_FTABLE_B 0x62020000u
#define INK_PART_SIZE_FTABLE_B 0x00020000u /* 128 KB */
#define INK_PART_ADDR_BOOTLOADER 0x62060000u
#define INK_PART_SIZE_BOOTLOADER 0x00010000u /* 64 KB */
#define INK_PART_ADDR_SYS 0x62080000u
#define INK_PART_SIZE_SYS 0x00080000u /* 512 KB */
#define INK_PART_ADDR_APP_A 0x62100000u
#define INK_PART_SIZE_APP 0x00600000u /* 6 MB */
#define INK_PART_ADDR_APP_B 0x62700000u
#define INK_PART_ADDR_SYSRES_A 0x62D00000u
#define INK_PART_SIZE_SYSRES 0x00C00000u /* 12 MB */
#define INK_PART_ADDR_SYSRES_B 0x63900000u
#define INK_PART_ADDR_USER 0x64500000u
#define INK_PART_SIZE_USER 0x04000000u /* 64 MB */
#define INK_PART_ADDR_NVM 0x68500000u
#define INK_PART_SIZE_NVM 0x00200000u /* 2 MB */
#define INK_PART_ADDR_RESERVED 0x68700000u
#define INK_PART_SIZE_RESERVED 0x01900000u /* 25 MB */

typedef struct {
    ink_part_id_t id;
    const char *name;
    uint32_t addr;
    uint32_t size;
    bool ota_writable; /* false = 永不进升级包（P3） */
} ink_part_info_t;

/* 编译期静态表，避免运行时构造带来的 RAM 占用与初始化顺序问题。 */
extern const ink_part_info_t g_ink_part_table[INK_PART_COUNT];

const ink_part_info_t *ink_part_get(ink_part_id_t id);
const ink_part_info_t *ink_part_by_name(const char *name);
bool ink_part_is_ota_writable(ink_part_id_t id);

#endif /* INK601_LINKER_INK_PARTITIONS_H */
