#include <rtthread.h>
#include <dfs_posix.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
#include "render_cache_stamp.h"
#include "page_nand_cache.h"
#include "nand_extra.h"
#include "reading_settings.h"
#include "epub_mem.h"
#include "lz4.h"
#include "fs_guard.h"
#include <dirent.h>

#define PNC_DIR NAND_CACHE_DIR "/pg"
#define PNC_MAGIC0 'P'
#define PNC_MAGIC1 'N'
#define PNC_MAGIC2 'C'
/* 版本号：字形缓存加大后，旧版本渲染出来的整页（可能含缺字空白）全部作废。 */
#define PNC_MAGIC3 '2'

static uint64_t s_book_key = 0;
static int s_book_valid = 0;
static int s_chapter = 0;
static char s_last_store_path[160];

/* 整页缓存在 /cache 卷上（独立 32 MB），按文件数封顶：
 * 每页压缩后约 30~60 KB，64 页约 2~4 MB，占卷的八分之一左右。 */
#define PNC_MAX_FILES 64

/* 把缓存目录裁回预算：文件数超过上限，或者根分区剩余空间不足，就继续删。
 * 只用 readdir 和 unlink，不依赖 stat（这个文件系统上 stat 拿不到大小）。
 * budget 是这一次最多删几个：一次删干净会卡住主循环几百毫秒，
 * 分摊到多次写盘里，每次只删一两个。 */
static void pnc_trim(int budget)
{
    int deleted = 0;
    for (int pass = 0; pass < 64 && pass < budget; pass++)
    {
        DIR *d = opendir(PNC_DIR);
        if (!d) break;
        char victim[160] = {0};
        int count = 0;
        struct dirent *e;
        while ((e = readdir(d)) != NULL)
        {
            if (e->d_name[0] == '.') continue;
            ++count;
            if (!victim[0])
                snprintf(victim, sizeof(victim), PNC_DIR "/%s", e->d_name);
        }
        closedir(d);
        if (count <= PNC_MAX_FILES && fs_guard_room_at(NAND_CACHE_DIR, 0, 512u * 1024u)) break;
        if (!victim[0]) break;
        unlink(victim);
        ++deleted;
    }
    /* 裁剪可能删掉刚写的文件：真的删过就把去重记录作废。 */
    if (deleted) s_last_store_path[0] = 0;
}

static uint64_t fnv_bytes(uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

static uint64_t fnv_str(uint64_t h, const char *s)
{
    if (!s) return h;
    return fnv_bytes(h, s, strlen(s));
}

static uint64_t fnv_u32(uint64_t h, uint32_t v)
{
    return fnv_bytes(h, &v, sizeof(v));
}

static uint64_t book_key(const char *path)
{
    uint64_t h = 14695981039346656037ull;
    h = fnv_str(h, path);
    struct stat st;
    if (stat(path, &st) == 0)
    {
        h = fnv_u32(h, (uint32_t)st.st_size);
        h = fnv_u32(h, (uint32_t)st.st_mtime);
    }
    h = fnv_bytes(h, RENDER_CACHE_STAMP, sizeof(RENDER_CACHE_STAMP) - 1);
    return h;
}

void pnc_set_book(const char *path)
{
    s_book_valid = 0;
    pnc_trim(64);   /* 开书时先把这本书之外留下的旧缓存裁回预算 */
    if (!path || !path[0]) return;
    s_book_key = book_key(path);
    s_book_valid = 1;
}

void pnc_clear_book(const char *path)
{
    if (!path || !path[0]) return;
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "%016llx-", (unsigned long long)book_key(path));
    DIR *d = opendir(PNC_DIR);
    if (d)
    {
        struct dirent *e;
        while ((e = readdir(d)) != NULL)
        {
            if (strncmp(e->d_name, prefix, strlen(prefix)) != 0) continue;
            char victim[192];
            snprintf(victim, sizeof(victim), PNC_DIR "/%s", e->d_name);
            unlink(victim);
        }
        closedir(d);
    }
    if (s_book_valid && s_book_key == book_key(path)) s_book_valid = 0;
    s_last_store_path[0] = 0;
}

/* 覆盖所有排版项的设置指纹。多哈希只会增加失效，不会复用错误版面。 */
static uint32_t settings_hash(void)
{
    uint64_t h = 14695981039346656037ull;
    h = fnv_u32(h, (uint32_t)reading_settings_get_margin_top());
    h = fnv_u32(h, (uint32_t)reading_settings_get_margin_bottom());
    h = fnv_u32(h, (uint32_t)reading_settings_get_margin_left());
    h = fnv_u32(h, (uint32_t)reading_settings_get_margin_right());
    h = fnv_u32(h, (uint32_t)reading_settings_get_size());
    h = fnv_u32(h, (uint32_t)reading_settings_get_spacing());
    h = fnv_u32(h, (uint32_t)reading_settings_get_bold());
    h = fnv_u32(h, (uint32_t)reading_settings_get_letter());
    h = fnv_u32(h, (uint32_t)reading_settings_get_para());
    h = fnv_u32(h, (uint32_t)reading_settings_get_book_images());
    h = fnv_u32(h, (uint32_t)reading_settings_get_immersive());
    h = fnv_u32(h, (uint32_t)reading_settings_get_antialias());
    h = fnv_u32(h, (uint32_t)reading_settings_get_edge());
    float g = reading_settings_get_edge_gamma();
    h = fnv_bytes(h, &g, sizeof(g));
    h = fnv_u32(h, (uint32_t)reading_settings_get_stroke_fine());
    h = fnv_u32(h, (uint32_t)reading_settings_get_reading_line());
    h = fnv_u32(h, (uint32_t)reading_settings_get_original_style());
    h = fnv_u32(h, (uint32_t)reading_settings_get_font_index());
    h = fnv_str(h, reading_settings_get_font_name());
    h = fnv_u32(h, (uint32_t)reading_settings_get_indent());
    h = fnv_u32(h, (uint32_t)reading_settings_get_heading_align());
    h = fnv_u32(h, (uint32_t)reading_settings_get_indent_adjust());
    h = fnv_u32(h, (uint32_t)reading_settings_get_equal_margins());
    return (uint32_t)(h ^ (h >> 32));
}

static int build_path(char *out, size_t cap, size_t index, int bw, uint32_t sh)
{
    int n = snprintf(out, cap, PNC_DIR "/%016llx-%08x-%d-%04x-%06x.lz4",
                     (unsigned long long)s_book_key, (unsigned)sh, bw,
                     (unsigned)(s_chapter & 0xFFFF), (unsigned)index);
    return n > 0 && (size_t)n < cap;
}

void pnc_set_chapter(int chapter)
{
    s_chapter = chapter < 0 ? 0 : chapter;
}

int pnc_load(size_t index, int bw, uint8_t *fb, size_t fb_size)
{
    if (!s_book_valid || !nand_cache_ready() || !fb || fb_size == 0) return 0;
    char path[128];
    if (!build_path(path, sizeof(path), index, bw, settings_hash())) return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    uint8_t hdr[12];
    if (read(fd, hdr, 12) != 12 ||
        hdr[0] != PNC_MAGIC0 || hdr[1] != PNC_MAGIC1 || hdr[2] != PNC_MAGIC2 || hdr[3] != PNC_MAGIC3)
    { close(fd); return 0; }
    uint32_t raw = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    uint32_t comp = (uint32_t)hdr[8] | ((uint32_t)hdr[9] << 8) | ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
    if (raw != fb_size || comp == 0 || comp > fb_size + 1024) { close(fd); return 0; }
    uint8_t *cbuf = (uint8_t *)epub_mem_malloc(comp);
    if (!cbuf) { close(fd); return 0; }
    int ok = 0;
    if (read(fd, cbuf, (int)comp) == (int)comp)
    {
        int dec = LZ4_decompress_safe((const char *)cbuf, (char *)fb, (int)comp, (int)fb_size);
        ok = (dec == (int)fb_size);
    }
    epub_mem_free(cbuf);
    close(fd);
    return ok;
}

void pnc_store(size_t index, int bw, const uint8_t *fb, size_t fb_size)
{
    if (!s_book_valid || !nand_cache_ready() || !fb || fb_size == 0) return;
    const rt_tick_t t_all = rt_tick_get_millisecond();
    /* 写完还要给进度、书签、设置这些文件留 384 KB；查不到空间就一律不写。 */
    if (!fs_guard_room_at(NAND_CACHE_DIR, fb_size, 512u * 1024u)) return;
    char path[128];
    if (!build_path(path, sizeof(path), index, bw, settings_hash())) return;
    /* 同一页已经被现画或预绘存过：再压一遍、再写一遍盘纯属浪费（30~60ms）。 */
    if (s_last_store_path[0] && !strcmp(path, s_last_store_path)) return;
    int bound = LZ4_compressBound((int)fb_size);
    if (bound <= 0) return;
    uint8_t *cbuf = (uint8_t *)epub_mem_malloc((size_t)bound);
    if (!cbuf) return;
    int comp = LZ4_compress_default((const char *)fb, (char *)cbuf, (int)fb_size, bound);
    if (comp <= 0 || (size_t)comp >= fb_size) { epub_mem_free(cbuf); return; }
    const rt_tick_t t_comp = rt_tick_get_millisecond();
    mkdir(PNC_DIR, 0777);
    /* 每次写盘前裁一次，但一次只删一个：目录在上限附近进一个出一个，
     * 不会攒到几百毫秒才一起删。 */
    pnc_trim(1);
    const rt_tick_t t_trim = rt_tick_get_millisecond();
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { epub_mem_free(cbuf); return; }
    uint8_t hdr[12] = { PNC_MAGIC0, PNC_MAGIC1, PNC_MAGIC2, PNC_MAGIC3,
        (uint8_t)(fb_size & 0xff), (uint8_t)((fb_size >> 8) & 0xff),
        (uint8_t)((fb_size >> 16) & 0xff), (uint8_t)((fb_size >> 24) & 0xff),
        (uint8_t)(comp & 0xff), (uint8_t)((comp >> 8) & 0xff),
        (uint8_t)((comp >> 16) & 0xff), (uint8_t)((comp >> 24) & 0xff) };
    int ok = (write(fd, hdr, 12) == 12) && (write(fd, cbuf, comp) == comp);
    close(fd);
    if (!ok) unlink(path);
    else
    {
        strncpy(s_last_store_path, path, sizeof(s_last_store_path) - 1);
        s_last_store_path[sizeof(s_last_store_path) - 1] = 0;
    }
    epub_mem_free(cbuf);
    const rt_tick_t t_end = rt_tick_get_millisecond();
    if ((int)(t_end - t_all) > 60)
        rt_kprintf("[pnc] store comp=%u trim=%u write=%u total=%u ms\n",
                   (unsigned)(t_comp - t_all), (unsigned)(t_trim - t_comp),
                   (unsigned)(t_end - t_trim), (unsigned)(t_end - t_all));
}
