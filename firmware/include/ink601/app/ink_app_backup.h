/* ink_app_backup.h —— 配置备份（ADR-23）
 *
 * 单文件容器 `user/backups/ink601-settings.backup`，内容 =
 *   设置 + 阅读记录索引 + 蓝牙绑定密钥（**加密后**）。
 *
 * 容器格式直接复用 NVM 的 TLV 容器（魔数 INKV + 版本 + TLV + CRC32）：
 * 魔数 / 版本 / CRC 三种失败各自有既定错误码（INK_ERR_FORMAT / INK_ERR_VERSION /
 * INK_ERR_CRC），不需要再造一套，也不需要第二份解析器。
 *
 * **边界：备份不含书签与笔记。** ADR-23 没有明确这一条，而算式很直白：
 * 64 本 × 64 书签 × 60 B = 245 KB，已经超过 INK_FS_MAX_FILE_BYTES(64 KB)；
 * 真要备份就只能砍成「一半书签」，那比不备份更糟（用户会以为书签都在）。
 * 书签/笔记属于**书籍元数据**，随 `<book>.inkmeta` 走，导入后自然重新关联。
 * 因此 INK_BACKUP_TLV_BOOKMARK / INK_BACKUP_TLV_NOTE 两个段类型被列为**禁写**：
 * 导出路径绝不产生它们，导入路径见到它们整份拒绝（INK_ERR_DENIED）。 */
#ifndef INK601_APP_INK_APP_BACKUP_H
#define INK601_APP_INK_APP_BACKUP_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/app/ink_app_settings.h"
#include "ink601/app/ink_app_library.h"

/* 阅读记录索引里的一条：只存「哪本书 + 读到哪」，不存书签与笔记全文 ——
 * 备份要小到能在几十秒内写完，而书签可以在导入后从 .inkmeta 重新关联。 */
typedef struct {
    char path[INK_FS_PATH_MAX];
    uint16_t percent_x10;
    uint32_t mtime;
} ink_backup_index_entry_t;

typedef struct {
    ink_backup_index_entry_t items[INK_BACKUP_INDEX_MAX];
    uint16_t count;
} ink_backup_index_t;

/* 纯函数：设置 ↔ 字节序列（显式逐字段，不用结构体 memcpy：
 * 结构体有 padding，且字节序在跨设备导入时会变成静默的数据损坏）。 */
ink_err_t ink_backup_settings_encode(const ink_settings_t *s, uint8_t *out, size_t cap,
                                     size_t *out_len);
ink_err_t ink_backup_settings_decode(const uint8_t *buf, size_t len, ink_settings_t *out);

/* 纯函数：阅读记录索引 ↔ 字节序列。 */
ink_err_t ink_backup_index_encode(const ink_backup_index_t *idx, uint8_t *out, size_t cap,
                                  size_t *out_len);
ink_err_t ink_backup_index_decode(const uint8_t *buf, size_t len, ink_backup_index_t *out);

/* 导出到 path。走 ink_fs_write_atomic（tmp + fsync + rename），掉电不留半个备份。
 * 绑定密钥段写的是 NVM 里那份「nonce + 密文」原样 —— 全程不出现明文。 */
ink_err_t ink_settings_export(const char *path);

/* 导入。校验魔数 / 版本 / CRC，失败分别返回
 * INK_ERR_FORMAT / INK_ERR_VERSION / INK_ERR_CRC。
 * 校验通过后才写 NVM：一份坏备份不该把好设置覆盖掉。 */
ink_err_t ink_settings_import(const char *path);

/* 纯函数：整份容器解析（不写 NVM），供导入与单测共用。
 * 容器里出现书签段 / 笔记段（禁写类型）时返回 INK_ERR_DENIED。 */
ink_err_t ink_backup_parse(const uint8_t *buf, size_t len, ink_settings_t *out_set,
                           ink_backup_index_t *out_idx, bool *out_has_bond,
                           uint8_t *out_bond, size_t bond_cap, size_t *out_bond_len);

/* 纯函数：这个 TLV 类型是否被备份容器禁止（书签 / 笔记）。
 * 导出端用它做「写之前再确认一次」，导入端用它拒绝外来容器。 */
bool ink_backup_tlv_forbidden(uint16_t type);

#endif /* INK601_APP_INK_APP_BACKUP_H */
