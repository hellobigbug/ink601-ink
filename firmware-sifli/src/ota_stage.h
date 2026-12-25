#ifndef OTA_STAGE_H
#define OTA_STAGE_H

#include <stdint.h>

/* 无线 OTA 暂存（2026-12-21）。浏览器 POST /ota 把固件二进制流式写到
 * /cache/ota.bin（dhara 文件，坏块由 FTL 处理），边写边算 CRC32，收完
 * 落元数据并回读校验。真正的“切槽 + 回滚”涉及原厂 SBL 的 sec_configuration
 * 加密镜像表，盲改有变砖风险，留待上机逐步 bring-up；ota_b 分区已为其预留。
 * msh: otastage [verify|clear]。 */

#ifdef __cplusplus
extern "C" {
#endif

int  ota_stage_open(uint32_t total);          /* 0 成功 */
int  ota_stage_write(const uint8_t *data, int n);
int  ota_stage_close(int *ok);                /* 收尾+校验，*ok=1 表示完整且 CRC 正确 */

int  ota_stage_present(void);
uint32_t ota_stage_size(void);
uint32_t ota_stage_crc(void);
int  ota_stage_verify(void);                  /* 回读重算 CRC，1 通过 */
void ota_stage_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* OTA_STAGE_H */
