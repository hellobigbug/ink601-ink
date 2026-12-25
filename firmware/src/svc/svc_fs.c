/* svc_fs.c —— 文件系统服务
 *
 * 目标构建：薄封装 FatFs（外部符号，不引入其源码）。
 * 主机构建：内存文件表 —— 让 TLV / .inkmeta / 原子写这些逻辑能在主机上真实跑通，
 *           而不是靠「假装成功」的桩。
 */
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/hal/ink_hal.h"

#if defined(INK_HOST)

typedef struct {
    bool used;
    bool is_dir;
    uint8_t open_count;
    uint32_t size;
    uint32_t mtime;
    char path[INK_FS_PATH_MAX];
    uint8_t data[INK_FS_MAX_FILE_BYTES];
} host_file_t;

static host_file_t s_files[INK_FS_MAX_FILES];
static bool s_mounted;

static host_file_t *find_path(const char *path)
{
    uint16_t i;

    if (path == NULL) {
        return NULL;
    }
    for (i = 0; i < INK_FS_MAX_FILES; ++i) {
        if (s_files[i].used && ink_str_eq(s_files[i].path, path)) {
            return &s_files[i];
        }
    }
    return NULL;
}

static host_file_t *alloc_slot(void)
{
    uint16_t i;

    for (i = 0; i < INK_FS_MAX_FILES; ++i) {
        if (!s_files[i].used) {
            return &s_files[i];
        }
    }
    return NULL;
}

void ink_fs_host_reset(void)
{
    ink_mem_set(s_files, 0, sizeof(s_files));
    s_mounted = true;
}

ink_err_t ink_fs_mount(void)
{
    s_mounted = true;
    return INK_OK;
}

ink_err_t ink_fs_unmount_all(void)
{
    /* 主机侧内存文件表不需要真正卸载，但必须让后续 open 失败，
     * 这样「进入 HIBERNATE 前的收尾顺序」在主机上也能被验证。 */
    s_mounted = false;
    return INK_OK;
}

ink_err_t ink_fs_open(ink_file_t *f, const char *path, ink_fs_mode_t mode)
{
    host_file_t *h;

    if ((f == NULL) || (path == NULL)) {
        return INK_ERR_ARG;
    }
    if (!s_mounted) {
        return INK_ERR_STATE;
    }
    h = find_path(path);
    if (h == NULL) {
        if (mode == INK_FS_READ) {
            return INK_ERR_NOT_FOUND;
        }
        h = alloc_slot();
        if (h == NULL) {
            return INK_ERR_NOMEM;
        }
        ink_mem_set(h, 0, sizeof(*h));
        h->used = true;
        h->mtime = ink_hal_tick_ms();
        if (ink_str_copy(h->path, sizeof(h->path), path) != INK_OK) {
            h->used = false;
            return INK_ERR_OVERFLOW;
        }
    } else {
        if (mode == INK_FS_CREATE) {
            return INK_ERR_EXISTS;
        }
        if (mode == INK_FS_WRITE) {
            h->size = 0u; /* 截断 */
        }
    }
    h->open_count++;
    f->slot = (uint8_t)(h - s_files);
    f->mode = (uint8_t)mode;
    f->pos = (mode == INK_FS_APPEND) ? h->size : 0u;
    f->open = true;
    return INK_OK;
}

ink_err_t ink_fs_read(ink_file_t *f, void *buf, size_t len, size_t *out_read)
{
    host_file_t *h;
    size_t avail;

    if ((f == NULL) || (buf == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    h = &s_files[f->slot];
    if (f->pos >= h->size) {
        if (out_read != NULL) {
            *out_read = 0u;
        }
        return INK_OK;
    }
    avail = (size_t)(h->size - f->pos);
    if (len > avail) {
        len = avail;
    }
    ink_mem_copy(buf, h->data + f->pos, len);
    f->pos += (uint32_t)len;
    if (out_read != NULL) {
        *out_read = len;
    }
    return INK_OK;
}

ink_err_t ink_fs_write(ink_file_t *f, const void *buf, size_t len, size_t *out_written)
{
    host_file_t *h;

    if ((f == NULL) || (buf == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    h = &s_files[f->slot];
    if (((size_t)f->pos + len) > INK_FS_MAX_FILE_BYTES) {
        return INK_ERR_NOMEM;
    }
    ink_mem_copy(h->data + f->pos, buf, len);
    f->pos += (uint32_t)len;
    if (f->pos > h->size) {
        h->size = f->pos;
    }
    h->mtime = ink_hal_tick_ms();
    if (out_written != NULL) {
        *out_written = len;
    }
    return INK_OK;
}

ink_err_t ink_fs_seek(ink_file_t *f, uint32_t pos)
{
    if ((f == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    f->pos = pos;
    return INK_OK;
}

ink_err_t ink_fs_sync(ink_file_t *f)
{
    if ((f == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    return INK_OK;
}

ink_err_t ink_fs_close(ink_file_t *f)
{
    host_file_t *h;

    if ((f == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    h = &s_files[f->slot];
    if (h->open_count > 0u) {
        h->open_count--;
    }
    f->open = false;
    return INK_OK;
}

ink_err_t ink_fs_unlink(const char *path)
{
    host_file_t *h = find_path(path);

    if (h == NULL) {
        return INK_ERR_NOT_FOUND;
    }
    if (h->open_count > 0u) {
        return INK_ERR_BUSY;
    }
    ink_mem_set(h, 0, sizeof(*h));
    return INK_OK;
}

ink_err_t ink_fs_rename(const char *from, const char *to)
{
    host_file_t *src = find_path(from);
    host_file_t *dst = find_path(to);

    if ((src == NULL) || (to == NULL)) {
        return INK_ERR_NOT_FOUND;
    }
    if (dst != NULL) {
        return INK_ERR_EXISTS;
    }
    return ink_str_copy(src->path, sizeof(src->path), to);
}

ink_err_t ink_fs_stat(const char *path, ink_stat_t *out)
{
    host_file_t *h = find_path(path);

    if ((h == NULL) || (out == NULL)) {
        return INK_ERR_NOT_FOUND;
    }
    (void)ink_str_copy(out->name, sizeof(out->name), h->path);
    out->size = h->size;
    out->mtime = h->mtime;
    out->is_dir = h->is_dir;
    return INK_OK;
}

ink_err_t ink_fs_mkdir(const char *path)
{
    host_file_t *h;

    if (path == NULL) {
        return INK_ERR_ARG;
    }
    if (find_path(path) != NULL) {
        return INK_ERR_EXISTS;
    }
    h = alloc_slot();
    if (h == NULL) {
        return INK_ERR_NOMEM;
    }
    ink_mem_set(h, 0, sizeof(*h));
    h->used = true;
    h->is_dir = true;
    h->mtime = ink_hal_tick_ms();
    return ink_str_copy(h->path, sizeof(h->path), path);
}

ink_err_t ink_fs_list_dir(const char *dir, ink_stat_t *out, uint16_t cap, uint16_t *out_count)
{
    host_file_t *d;
    size_t dlen;
    bool dir_has_slash;
    uint16_t i;
    uint16_t n = 0u;

    if ((dir == NULL) || (out == NULL) || (out_count == NULL)) {
        return INK_ERR_ARG;
    }
    if (!s_mounted) {
        return INK_ERR_STATE;
    }
    *out_count = 0u;
    /* 目录必须存在：否则「空书架」和「路径写错」分不开，UI 会误报存储故障。 */
    d = find_path(dir);
    if ((d == NULL) || (!d->is_dir)) {
        return INK_ERR_NOT_FOUND;
    }
    dlen = ink_str_len(dir);
    dir_has_slash = (dlen > 0u) && (dir[dlen - 1u] == '/');

    for (i = 0u; i < INK_FS_MAX_FILES; ++i) {
        const char *p = s_files[i].path;
        const char *rest;
        size_t j;
        bool direct = true;

        if (!s_files[i].used) {
            continue;
        }
        if (ink_str_len(p) <= dlen) {
            continue; /* 目录自身或更短的路径 */
        }
        if (!ink_str_starts_with(p, dir)) {
            continue;
        }
        /* 前缀相同不等于同一目录：user/books 与 user/books2 必须区分。 */
        if ((!dir_has_slash) && (p[dlen] != '/')) {
            continue;
        }
        rest = p + dlen;
        if (*rest == '/') {
            ++rest;
        }
        for (j = 0u; rest[j] != '\0'; ++j) {
            if (rest[j] == '/') {
                direct = false; /* 孙子项不属于本目录 */
                break;
            }
        }
        if (!direct) {
            continue;
        }
        if (n >= cap) {
            return INK_ERR_OVERFLOW; /* 不静默截断：调用方要知道书架没扫完 */
        }
        (void)ink_str_copy(out[n].name, sizeof(out[n].name), rest);
        out[n].size = s_files[i].size;
        out[n].mtime = s_files[i].mtime;
        out[n].is_dir = s_files[i].is_dir;
        ++n;
    }
    *out_count = n;
    return INK_OK;
}

#else /* INK_TARGET_SF32 */

/* ---- 目标：FatFs 外部符号（不引入源码） ---- */
#define FA_READ 0x01u
#define FA_WRITE 0x02u
#define FA_OPEN_EXISTING 0x00u
#define FA_CREATE_NEW 0x04u
#define FA_CREATE_ALWAYS 0x08u
#define FA_OPEN_APPEND 0x30u
#define FR_OK 0

extern int f_mount(void *fs, const char *path, int opt);
extern int f_open(void *fp, const char *path, uint8_t mode);
extern int f_close(void *fp);
extern int f_read(void *fp, void *buf, unsigned int btr, unsigned int *br);
extern int f_write(void *fp, const void *buf, unsigned int btw, unsigned int *bw);
extern int f_lseek(void *fp, unsigned long ofs);
extern int f_sync(void *fp);
extern int f_unlink(const char *path);
extern int f_rename(const char *from, const char *to);
extern int f_stat(const char *path, void *finfo);
extern int f_mkdir(const char *path);

/* FatFs 的 FIL 结构体大小随 FF_MAX_SS / FF_USE_LFN 配置变化；
 * 这里按 64 字节预留句柄槽位，集成阶段由 BSP 用静态断言对齐真实大小。 */
static uint8_t s_fil_pool[INK_FS_MAX_FILES][64];
static bool s_mounted;

void ink_fs_host_reset(void)
{
    s_mounted = true;
}

ink_err_t ink_fs_mount(void)
{
    int rc = f_mount(NULL, "", 1);

    s_mounted = (rc == FR_OK);
    return (rc == FR_OK) ? INK_OK : INK_ERR_IO;
}

ink_err_t ink_fs_unmount_all(void)
{
    s_mounted = false;
    return (f_mount(NULL, "", 0) == FR_OK) ? INK_OK : INK_ERR_IO;
}

static uint8_t mode_to_fatfs(ink_fs_mode_t mode)
{
    switch (mode) {
    case INK_FS_WRITE:
        return (uint8_t)(FA_WRITE | FA_CREATE_ALWAYS);
    case INK_FS_APPEND:
        return (uint8_t)(FA_WRITE | FA_OPEN_APPEND);
    case INK_FS_CREATE:
        return (uint8_t)(FA_WRITE | FA_CREATE_NEW);
    case INK_FS_READ:
    default:
        return (uint8_t)(FA_READ | FA_OPEN_EXISTING);
    }
}

ink_err_t ink_fs_open(ink_file_t *f, const char *path, ink_fs_mode_t mode)
{
    uint8_t i;

    if ((f == NULL) || (path == NULL)) {
        return INK_ERR_ARG;
    }
    if (!s_mounted) {
        return INK_ERR_STATE;
    }
    for (i = 0; i < INK_FS_MAX_FILES; ++i) {
        /* 句柄槽位由 slot 索引；这里只挑一个未被占用的（FatFs 自己不跟踪）。 */
        if (s_fil_pool[i][0] == 0u) {
            break;
        }
    }
    if (i >= INK_FS_MAX_FILES) {
        return INK_ERR_NOMEM;
    }
    if (f_open(s_fil_pool[i], path, mode_to_fatfs(mode)) != FR_OK) {
        return (mode == INK_FS_READ) ? INK_ERR_NOT_FOUND : INK_ERR_IO;
    }
    f->slot = i;
    f->mode = (uint8_t)mode;
    f->pos = 0u;
    f->open = true;
    return INK_OK;
}

ink_err_t ink_fs_read(ink_file_t *f, void *buf, size_t len, size_t *out_read)
{
    unsigned int br = 0;

    if ((f == NULL) || (buf == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    if (f_read(s_fil_pool[f->slot], buf, (unsigned int)len, &br) != FR_OK) {
        return INK_ERR_IO;
    }
    f->pos += (uint32_t)br;
    if (out_read != NULL) {
        *out_read = (size_t)br;
    }
    return INK_OK;
}

ink_err_t ink_fs_write(ink_file_t *f, const void *buf, size_t len, size_t *out_written)
{
    unsigned int bw = 0;

    if ((f == NULL) || (buf == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    if (f_write(s_fil_pool[f->slot], buf, (unsigned int)len, &bw) != FR_OK) {
        return INK_ERR_IO;
    }
    f->pos += (uint32_t)bw;
    if (out_written != NULL) {
        *out_written = (size_t)bw;
    }
    return INK_OK;
}

ink_err_t ink_fs_seek(ink_file_t *f, uint32_t pos)
{
    if ((f == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    if (f_lseek(s_fil_pool[f->slot], (unsigned long)pos) != FR_OK) {
        return INK_ERR_IO;
    }
    f->pos = pos;
    return INK_OK;
}

ink_err_t ink_fs_sync(ink_file_t *f)
{
    if ((f == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    return (f_sync(s_fil_pool[f->slot]) == FR_OK) ? INK_OK : INK_ERR_IO;
}

ink_err_t ink_fs_close(ink_file_t *f)
{
    if ((f == NULL) || !f->open) {
        return INK_ERR_ARG;
    }
    f->open = false;
    s_fil_pool[f->slot][0] = 0u;
    return (f_close(s_fil_pool[f->slot]) == FR_OK) ? INK_OK : INK_ERR_IO;
}

ink_err_t ink_fs_unlink(const char *path)
{
    if (path == NULL) {
        return INK_ERR_ARG;
    }
    return (f_unlink(path) == FR_OK) ? INK_OK : INK_ERR_IO;
}

ink_err_t ink_fs_rename(const char *from, const char *to)
{
    if ((from == NULL) || (to == NULL)) {
        return INK_ERR_ARG;
    }
    return (f_rename(from, to) == FR_OK) ? INK_OK : INK_ERR_IO;
}

ink_err_t ink_fs_stat(const char *path, ink_stat_t *out)
{
    if ((path == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    /* FatFs 的 FILINFO 布局随配置变化，这里只填调用方一定用得到的字段，
     * 其余由 BSP 在集成阶段补齐。 */
    if (f_stat(path, NULL) != FR_OK) {
        return INK_ERR_NOT_FOUND;
    }
    (void)ink_str_copy(out->name, sizeof(out->name), path);
    out->size = 0u;
    out->mtime = 0u;
    out->is_dir = false;
    return INK_OK;
}

ink_err_t ink_fs_mkdir(const char *path)
{
    if (path == NULL) {
        return INK_ERR_ARG;
    }
    return (f_mkdir(path) == FR_OK) ? INK_OK : INK_ERR_IO;
}

/* FatFs FILINFO 的布局随 FF_USE_LFN / FF_MAX_LFN 变化。这里按 FF_MAX_LFN=64 预留，
 * 集成阶段用 _Static_assert 对齐 BSP 的真实定义（与 s_fil_pool 同理）。 */
typedef struct {
    uint32_t fsize;
    uint16_t fdate;
    uint16_t ftime;
    uint8_t fattrib;
    char altname[13];
    char fname[65];
} ink_fatfs_filinfo_t;

#define INK_FS_DIR_SLOTS 4u
#define INK_FATFS_AM_DIR 0x10u

extern int f_opendir(void *dp, const char *path);
extern int f_readdir(void *dp, void *fno);
extern int f_closedir(void *dp);

static uint8_t s_dir_pool[INK_FS_DIR_SLOTS][64];

ink_err_t ink_fs_list_dir(const char *dir, ink_stat_t *out, uint16_t cap, uint16_t *out_count)
{
    ink_fatfs_filinfo_t info;
    /* 槽位要按字节读写占位标记，所以用 uint8_t* 而不是 void*（void* 不能下标）。 */
    uint8_t *dp = NULL;
    uint16_t n = 0u;
    uint8_t i;

    if ((dir == NULL) || (out == NULL) || (out_count == NULL)) {
        return INK_ERR_ARG;
    }
    if (!s_mounted) {
        return INK_ERR_STATE;
    }
    *out_count = 0u;
    for (i = 0u; i < INK_FS_DIR_SLOTS; ++i) {
        if (s_dir_pool[i][0] == 0u) {
            dp = &s_dir_pool[i][0];
            break;
        }
    }
    if (dp == NULL) {
        return INK_ERR_BUSY;
    }
    if (f_opendir(dp, dir) != FR_OK) {
        return INK_ERR_NOT_FOUND;
    }
    dp[0] = 1u; /* 占位，避免并发调用抢同一个槽 */
    for (;;) {
        ink_mem_set(&info, 0, sizeof(info));
        if (f_readdir(dp, &info) != FR_OK) {
            break;
        }
        if (info.fname[0] == '\0') {
            break; /* FatFs 用空文件名表示枚举结束 */
        }
        if (ink_str_eq(info.fname, ".") || ink_str_eq(info.fname, "..")) {
            continue;
        }
        if (n >= cap) {
            dp[0] = 0u;
            (void)f_closedir(dp);
            return INK_ERR_OVERFLOW;
        }
        (void)ink_str_copy(out[n].name, sizeof(out[n].name), info.fname);
        out[n].size = info.fsize;
        out[n].mtime = 0u; /* fdate/ftime 是 FAT 编码，换算成 UTC 留给上层 */
        out[n].is_dir = ((info.fattrib & INK_FATFS_AM_DIR) != 0u);
        ++n;
    }
    dp[0] = 0u;
    (void)f_closedir(dp);
    *out_count = n;
    return INK_OK;
}

#endif /* INK_HOST / INK_TARGET_SF32 */

ink_err_t ink_fs_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    ink_file_t f;
    size_t got = 0;
    ink_err_t err;

    err = ink_fs_open(&f, path, INK_FS_READ);
    if (err != INK_OK) {
        return err;
    }
    err = ink_fs_read(&f, buf, cap, &got);
    (void)ink_fs_close(&f);
    if (err != INK_OK) {
        return err;
    }
    if (out_len != NULL) {
        *out_len = got;
    }
    return INK_OK;
}

ink_err_t ink_fs_write_file(const char *path, const void *buf, size_t len)
{
    ink_file_t f;
    size_t put = 0;
    ink_err_t err;

    err = ink_fs_open(&f, path, INK_FS_WRITE);
    if (err != INK_OK) {
        return err;
    }
    err = ink_fs_write(&f, buf, len, &put);
    if (err == INK_OK) {
        err = ink_fs_sync(&f);
    }
    (void)ink_fs_close(&f);
    if ((err == INK_OK) && (put != len)) {
        return INK_ERR_IO;
    }
    return err;
}
