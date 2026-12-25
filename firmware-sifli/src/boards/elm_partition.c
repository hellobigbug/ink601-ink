#include "ff.h"

/* FatFs FF_MULTI_PARTITION 卷映射：
 * drive 0 = flash0（裸 FAT，无 MBR）→ 分区 0
 * drive 1 = sd0（TF 卡 MBR + FAT32@LBA2048）→ 分区 1，由 FatFs 从 MBR 解析起始 LBA
 * drive 2 = flash1（NAND cache 卷，裸 FAT 无 MBR）→ 分区 0
 * 注意：FF_VOLUMES 增大时必须补对应项，否则零初始化成 {0,0} 会别名到根盘。
 */
PARTITION VolToPart[FF_VOLUMES] = {
    {0, 0},
    {1, 1},
    {2, 0},
};
