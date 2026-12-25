#ifndef NAND_EXTRA_H
#define NAND_EXTRA_H

/* NAND 空闲区扩展卷（2026-12-21）。
 * 单个 elm+dhara 数据卷（pagecache 区）注册成 flash1，挂 /cache。
 * 字体放 /cache/fonts，预渲染页/缓存/黑匣子/OTA 暂存都在 /cache。
 * 合并成一卷是为省 SRAM 堆（dhara 缓冲已改走 PSRAM）。现有分区与代码区不动。
 * 注意：FF_VOLUMES 增大须同步补 elm_partition.c 的 VolToPart 项。 */

#ifdef __cplusplus
extern "C" {
#endif

#define NAND_ASSETS_DIR "/cache/fonts"
#define NAND_CACHE_DIR  "/cache"

/* 在根文件系统挂载之后调用一次。注册 mtd 设备并挂载，空盘自动格式化。 */
void nand_extra_init(void);

/* 卷是否挂载可用（1 可用，0 不可用）。不可用时调用方应回退到 TF 卡。 */
int nand_assets_ready(void);
int nand_cache_ready(void);

#ifdef __cplusplus
}
#endif

#endif /* NAND_EXTRA_H */
