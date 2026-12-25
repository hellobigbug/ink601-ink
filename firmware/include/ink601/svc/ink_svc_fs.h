/* ink_svc_fs.h —— 文件系统服务（FatFs 之上的一层薄封装）
 *
 * 目标构建通过外部符号调用 FatFs（不引入其源码）；主机构建用内存文件表实现，
 * 让 TLV / .inkmeta / 原子写这些逻辑能在主机上真实跑通。
 */
#ifndef INK601_SVC_INK_SVC_FS_H
#define INK601_SVC_INK_SVC_FS_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

#define INK_FS_PATH_MAX 96u
#define INK_FS_MAX_FILES 16u
#define INK_FS_MAX_FILE_BYTES 65536u

typedef enum {
    INK_FS_READ = 0,
    INK_FS_WRITE = 1,     /* 截断创建 */
    INK_FS_APPEND = 2,
    INK_FS_CREATE = 3     /* 存在则失败 */
} ink_fs_mode_t;

typedef struct {
    char name[INK_FS_PATH_MAX];
    uint32_t size;
    uint32_t mtime;
    bool is_dir;
} ink_stat_t;

typedef struct {
    uint8_t slot;
    uint8_t mode;
    uint32_t pos;
    bool open;
} ink_file_t;

ink_err_t ink_fs_mount(void);
ink_err_t ink_fs_unmount_all(void);

ink_err_t ink_fs_open(ink_file_t *f, const char *path, ink_fs_mode_t mode);
ink_err_t ink_fs_read(ink_file_t *f, void *buf, size_t len, size_t *out_read);
ink_err_t ink_fs_write(ink_file_t *f, const void *buf, size_t len, size_t *out_written);
ink_err_t ink_fs_seek(ink_file_t *f, uint32_t pos);
ink_err_t ink_fs_sync(ink_file_t *f);
ink_err_t ink_fs_close(ink_file_t *f);
ink_err_t ink_fs_unlink(const char *path);
ink_err_t ink_fs_rename(const char *from, const char *to);
ink_err_t ink_fs_stat(const char *path, ink_stat_t *out);
ink_err_t ink_fs_mkdir(const char *path);

/* 一次性读写（读整个文件到 buf / 把 buf 整体写成一个文件）。
 * .inkmeta 这类小文件全部走它，省掉调用方的 open/seek/close 样板。 */
ink_err_t ink_fs_read_file(const char *path, void *buf, size_t cap, size_t *out_len);
ink_err_t ink_fs_write_file(const char *path, const void *buf, size_t len);

/* 目录列举：书架扫描、导入服务、封面缓存清理都依赖它。
 * 只返回**直接子项**（不含 . 与 ..，不含孙子项）；out[].name 是文件名而不是全路径。
 * 目录不存在返回 INK_ERR_NOT_FOUND —— 必须与「目录存在但为空」区分开，
 * 否则空书架会被误报成存储故障。cap 不足返回 INK_ERR_OVERFLOW 且不静默截断。 */
ink_err_t ink_fs_list_dir(const char *dir, ink_stat_t *out, uint16_t cap, uint16_t *out_count);

/* 主机测试钩子：清空内存文件表。 */
void ink_fs_host_reset(void);

#endif /* INK601_SVC_INK_SVC_FS_H */
