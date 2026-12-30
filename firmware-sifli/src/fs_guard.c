#include "fs_guard.h"

#include <dfs_posix.h>
#include <stdio.h>
#include <sys/stat.h>

bool fs_guard_room_at(const char *mount, size_t need, size_t reserve)
{
    struct statfs s;
    if (!mount || statfs(mount, &s) != 0 || s.f_bsize == 0)
        return false;
    const unsigned long long free_bytes = (unsigned long long)s.f_bfree * (unsigned long long)s.f_bsize;
    return free_bytes >= (unsigned long long)need + (unsigned long long)reserve;
}

bool fs_guard_room(size_t need, size_t reserve)
{
    return fs_guard_room_at("/", need, reserve);
}

bool fs_atomic_write(const char *path, const void *buf, size_t len)
{
    char tmp[128];
    char bak[128];
    if (!path || !buf) return false;
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return false;
    if (snprintf(bak, sizeof(bak), "%s.bak", path) >= (int)sizeof(bak)) return false;

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return false;
    const char *p = (const char *)buf;
    size_t left = len;
    bool ok = true;
    while (left > 0)
    {
        int n = write(fd, p, left);
        if (n <= 0) { ok = false; break; }
        p += n;
        left -= (size_t)n;
    }
    if (close(fd) != 0) ok = false;
    if (!ok)
    {
        unlink(tmp);
        return false;
    }

    /* 这个 FAT 上 rename 不覆盖已存在的目标（仓库里其它 tmp+rename 都是先 unlink），
     * 所以先把旧文件挪到 bak，tmp 就位后再删 bak；就位失败则把 bak 挪回来。 */
    unlink(bak);
    const bool had_old = rename(path, bak) == 0;
    if (rename(tmp, path) != 0)
    {
        if (had_old) rename(bak, path);
        unlink(tmp);
        return false;
    }
    if (had_old) unlink(bak);
    return true;
}
