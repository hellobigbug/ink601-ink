#include "fs_guard.h"

#include <dfs_posix.h>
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
