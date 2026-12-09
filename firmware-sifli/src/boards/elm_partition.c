#include "ff.h"

/* FatFs 开了 FF_MULTI_PARTITION 才需要 VolToPart；
 * 上层 Kconfig 没打开时这文件不应参与编译，用守卫包住。 */
#if FF_MULTI_PARTITION

/* FatFs FF_MULTI_PARTITION 卷映射：
 * drive 0 = flash0（裸 FAT，无 MBR）→ 分区 0
 * drive 1 = sd0（TF 卡 MBR + FAT32@LBA2048）→ 分区 1，由 FatFs 从 MBR 解析起始 LBA
 */
PARTITION VolToPart[FF_VOLUMES] = {
    {0, 0},
    {1, 1},
};
#endif /* FF_MULTI_PARTITION */
