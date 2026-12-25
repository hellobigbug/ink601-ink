#include "image_nand_cache.h"

#include <rtthread.h>
#include <dfs_posix.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <dirent.h>

#include "nand_extra.h"
#include "fs_guard.h"
#include "epub_mem.h"
#include "lz4.h"

#define INC_DIR NAND_CACHE_DIR "/im"
#define INC_MAGIC0 'I'
#define INC_MAGIC1 'N'
#define INC_MAGIC2 'C'
/* 版本号：位图格式或抖动算法变了就加，旧文件全部作废。 */
#define INC_MAGIC3 '2'

/* 插图缓存按文件数封顶：整页图压缩后约 150~250KB，48 张约 10MB，
 * 占 /cache 卷（32MB）的三分之一以内，给整页缓存和字体留够位置。 */
#define INC_MAX_FILES 48

static uint64_t s_book_key = 0;
static int s_book_valid = 0;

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

static uint64_t fnv_u32(uint64_t h, uint32_t v);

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
  h = fnv_bytes(h, __DATE__, sizeof(__DATE__) - 1);
  h = fnv_bytes(h, __TIME__, sizeof(__TIME__) - 1);
  return h;
}

static uint64_t fnv_u32(uint64_t h, uint32_t v)
{
  return fnv_bytes(h, &v, sizeof(v));
}

/* 把缓存目录裁回预算。分摊到多次写盘里，每次最多删 budget 个，
 * 一次删干净会卡住主循环几百毫秒。 */
static void inc_trim(int budget)
{
  for (int pass = 0; pass < 64 && pass < budget; pass++)
  {
    DIR *d = opendir(INC_DIR);
    if (!d) break;
    char victim[160] = {0};
    int count = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
    {
      if (e->d_name[0] == '.') continue;
      ++count;
      if (!victim[0]) snprintf(victim, sizeof(victim), INC_DIR "/%s", e->d_name);
    }
    closedir(d);
    if (count <= INC_MAX_FILES && fs_guard_room_at(NAND_CACHE_DIR, 0, 1024u * 1024u)) break;
    if (!victim[0]) break;
    unlink(victim);
  }
}

void inc_set_book(const char *path)
{
  s_book_valid = 0;
  inc_trim(48);   /* 开书时先把别的书留下的旧缓存裁回预算 */
  if (!path || !path[0]) return;
  s_book_key = book_key(path);
  s_book_valid = 1;
}

void inc_clear_book(const char *path)
{
  if (!path || !path[0]) return;
  char prefix[32];
  snprintf(prefix, sizeof(prefix), "%016llx-", (unsigned long long)book_key(path));
  DIR *d = opendir(INC_DIR);
  if (d)
  {
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
    {
      if (strncmp(e->d_name, prefix, strlen(prefix)) != 0) continue;
      char victim[192];
      snprintf(victim, sizeof(victim), INC_DIR "/%s", e->d_name);
      unlink(victim);
    }
    closedir(d);
  }
  if (s_book_valid && s_book_key == book_key(path)) s_book_valid = 0;
}

static int build_path(char *out, size_t cap, int chapter, int image, int w, int h, uint32_t gen)
{
  int n = snprintf(out, cap, INC_DIR "/%016llx-%04x-%03x-%04x-%04x-%08x.lz4",
                   (unsigned long long)s_book_key, (unsigned)(chapter & 0xFFFF),
                   (unsigned)(image & 0xFFF), (unsigned)(w & 0xFFFF), (unsigned)(h & 0xFFFF),
                   (unsigned)gen);
  return n > 0 && (size_t)n < cap;
}

int inc_load(int chapter, int image, int width, int height, uint32_t cal_gen,
             uint8_t *bits, size_t bytes, int *has_gray)
{
  if (!s_book_valid || !nand_cache_ready() || !bits || bytes == 0) return 0;
  char path[128];
  if (!build_path(path, sizeof(path), chapter, image, width, height, cal_gen)) return 0;
  int fd = open(path, O_RDONLY);
  if (fd < 0) return 0;
  uint8_t hdr[16];
  if (read(fd, hdr, 16) != 16 ||
      hdr[0] != INC_MAGIC0 || hdr[1] != INC_MAGIC1 || hdr[2] != INC_MAGIC2 || hdr[3] != INC_MAGIC3)
  { close(fd); return 0; }
  uint32_t raw = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
  uint32_t comp = (uint32_t)hdr[8] | ((uint32_t)hdr[9] << 8) | ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
  if (raw != bytes || comp == 0 || comp > bytes + 1024) { close(fd); return 0; }
  uint8_t *cbuf = (uint8_t *)epub_mem_malloc(comp);
  if (!cbuf) { close(fd); return 0; }
  int ok = 0;
  if (read(fd, cbuf, (int)comp) == (int)comp)
  {
    int dec = LZ4_decompress_safe((const char *)cbuf, (char *)bits, (int)comp, (int)bytes);
    ok = (dec == (int)bytes);
  }
  epub_mem_free(cbuf);
  close(fd);
  if (ok && has_gray) *has_gray = hdr[12] ? 1 : 0;
  return ok;
}

static void inc_store(int chapter, int image, int width, int height, uint32_t cal_gen,
                      const uint8_t *bits, size_t bytes, int has_gray)
{
  if (!s_book_valid || !nand_cache_ready() || !bits || bytes == 0) return;
  if (!fs_guard_room_at(NAND_CACHE_DIR, bytes, 1024u * 1024u)) return;
  char path[128];
  if (!build_path(path, sizeof(path), chapter, image, width, height, cal_gen)) return;
  int fd = open(path, O_RDONLY);
  if (fd >= 0) { close(fd); return; }   /* 已经有一份了 */
  const int bound = LZ4_compressBound((int)bytes);
  if (bound <= 0) return;
  uint8_t *cbuf = (uint8_t *)epub_mem_malloc((size_t)bound);
  if (!cbuf) return;
  const int comp = LZ4_compress_default((const char *)bits, (char *)cbuf, (int)bytes, bound);
  if (comp <= 0 || (size_t)comp >= bytes) { epub_mem_free(cbuf); return; }
  mkdir(INC_DIR, 0777);
  inc_trim(1);
  fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) { epub_mem_free(cbuf); return; }
  uint8_t hdr[16] = { INC_MAGIC0, INC_MAGIC1, INC_MAGIC2, INC_MAGIC3,
      (uint8_t)(bytes & 0xff), (uint8_t)((bytes >> 8) & 0xff),
      (uint8_t)((bytes >> 16) & 0xff), (uint8_t)((bytes >> 24) & 0xff),
      (uint8_t)(comp & 0xff), (uint8_t)((comp >> 8) & 0xff),
      (uint8_t)((comp >> 16) & 0xff), (uint8_t)((comp >> 24) & 0xff),
      (uint8_t)(has_gray ? 1 : 0), 0, 0, 0 };
  const int ok = (write(fd, hdr, 16) == 16) && (write(fd, cbuf, comp) == comp);
  close(fd);
  if (!ok) unlink(path);
  epub_mem_free(cbuf);
}

/* ---- 延迟写盘 ---- */
static struct
{
  uint8_t *bits;
  size_t bytes;
  int chapter, image, width, height, has_gray;
  uint32_t cal_gen;
} s_pending;

void inc_defer_store(int chapter, int image, int width, int height, uint32_t cal_gen,
                     const uint8_t *bits, size_t bytes, int has_gray)
{
  if (!s_book_valid || !nand_cache_ready() || !bits || bytes == 0) return;
  if (s_pending.bits && s_pending.bytes != bytes)
  {
    epub_mem_free(s_pending.bits);
    s_pending.bits = nullptr;
  }
  if (!s_pending.bits)
  {
    s_pending.bits = (uint8_t *)epub_mem_malloc(bytes);
    if (!s_pending.bits) return;
    s_pending.bytes = bytes;
  }
  memcpy(s_pending.bits, bits, bytes);
  s_pending.chapter = chapter;
  s_pending.image = image;
  s_pending.width = width;
  s_pending.height = height;
  s_pending.has_gray = has_gray;
  s_pending.cal_gen = cal_gen;
}

void inc_flush_pending(void)
{
  if (!s_pending.bits) return;
  inc_store(s_pending.chapter, s_pending.image, s_pending.width, s_pending.height,
            s_pending.cal_gen, s_pending.bits, s_pending.bytes, s_pending.has_gray);
  epub_mem_free(s_pending.bits);
  s_pending.bits = nullptr;
  s_pending.bytes = 0;
}
