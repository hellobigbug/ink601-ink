#include <rtthread.h>
#include <dfs_fs.h>
#include <dfs_file.h>
#include <dfs_posix.h>
#include "nand_extra.h"
#include "kiiko_board_config.h"

#ifndef _WIN32
#include "mem_map.h"
#include "drv_flash.h"
#endif

/* Single merged NAND data volume (pagecache region) mounted at /cache.
 * Fonts live under /cache/fonts. Merging assets+cache into one dhara volume
 * saves ~8KB SRAM heap (one fewer page_buffer/meta_buf pair), which the
 * touch-init 4KB-stack thread needs. ptab.h macro with computed fallback. */
#ifndef PAGECACHE_START_ADDR
#define PAGECACHE_START_ADDR 0x64000000u
#endif
#ifndef PAGECACHE_SIZE
#define PAGECACHE_SIZE       0x02000000u
#endif

static int s_cache_ready = 0;

static void font_stage_install(void)
{
    if (!s_cache_ready)
        return;
    mkdir(NAND_ASSETS_DIR, 0777);
    struct stat st;
    if (stat(KIIKO_SANS_ASSET_PATH, &st) == 0 && st.st_size > 0)
        return;
    uint8_t hdr[8];
    if (rt_nand_read(KIIKO_FONTSTAGE_ADDR, hdr, 8) != 8)
        return;
    if (hdr[0] != 'F' || hdr[1] != 'S' || hdr[2] != 'T' || hdr[3] != '1')
        return;
    uint32_t sz = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
                  ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    if (sz == 0 || sz > 3u * 1024u * 1024u)
        return;
    int fd = open(KIIKO_SANS_ASSET_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    uint8_t *buf = (uint8_t *)rt_malloc(4096);
    if (!buf) { close(fd); return; }
    uint32_t off = 0;
    int ok = 1;
    while (off < sz)
    {
        uint32_t n = sz - off;
        if (n > 4096) n = 4096;
        if (rt_nand_read(KIIKO_FONTSTAGE_ADDR + 8 + off, buf, (int)n) != (int)n) { ok = 0; break; }
        if (write(fd, buf, (int)n) != (int)n) { ok = 0; break; }
        off += n;
    }
    rt_free(buf);
    close(fd);
    if (!ok)
    {
        unlink(KIIKO_SANS_ASSET_PATH);
        rt_kprintf("[nand] font stage copy fail\n");
    }
    else
    {
        rt_kprintf("[nand] font installed %u bytes\n", (unsigned)sz);
    }
}

static int mount_or_format(const char *dev, const char *path)
{
    if (dfs_mount(dev, path, "elm", 0, 0) == 0)
        return 0;
    rt_kprintf("[nand] %s empty, mkfs\n", dev);
    if (dfs_mkfs("elm", dev) != 0)
    {
        rt_kprintf("[nand] %s mkfs fail\n", dev);
        return -1;
    }
    return dfs_mount(dev, path, "elm", 0, 0);
}

/* 旧固件把黑体放在根分区 /sans.ttf（2.28 MB）。字体迁到 /cache 之后这个文件没人再读，
 * 却把只有 3 MB 的根分区占满，写满后任何写入都会触发 FAT 断言把整机搞崩。
 * 确认新位置已经有字体就把它删掉。 */
static void legacy_font_cleanup(void)
{
    struct stat st;
    if (stat(KIIKO_SANS_ASSET_PATH, &st) != 0 || st.st_size <= 0)
        return;   /* 新位置还没有字体，保留旧文件兜底 */
    if (stat("/sans.ttf", &st) != 0 || st.st_size <= 0)
        return;
    if (unlink("/sans.ttf") == 0)
        rt_kprintf("[nand] removed legacy /sans.ttf (%u bytes freed)\n", (unsigned)st.st_size);
}

void nand_extra_init(void)
{
#ifndef _WIN32
    register_mtd_device(PAGECACHE_START_ADDR, PAGECACHE_SIZE, "flash1");
    mkdir(NAND_CACHE_DIR, 0777);
    s_cache_ready = (mount_or_format("flash1", NAND_CACHE_DIR) == 0);
    font_stage_install();
    legacy_font_cleanup();
    rt_kprintf("[nand] cache=%d\n", s_cache_ready);
#endif
}

int nand_assets_ready(void) { return s_cache_ready; }
int nand_cache_ready(void)  { return s_cache_ready; }
