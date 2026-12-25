#include <rtthread.h>
#include <dfs_posix.h>
#include <sys/stat.h>
#include <string.h>
#include "ota_stage.h"
#include "nand_extra.h"

#define OTA_IMG  NAND_CACHE_DIR "/ota.bin"
#define OTA_META NAND_CACHE_DIR "/ota.meta"
#define OTA_PART NAND_CACHE_DIR "/ota.part"
#define OTA_MAX  (6u * 1024u * 1024u)

static int s_fd = -1;
static uint32_t s_crc = 0, s_rx = 0, s_total = 0;

/* CRC32（IEEE，半字节表，速度与体积折中）。 */
static const uint32_t crc_tab[16] = {
    0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
    0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
    0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C
};

static uint32_t crc32_upd(uint32_t crc, const uint8_t *p, int n)
{
    crc ^= 0xFFFFFFFFu;
    for (int i = 0; i < n; i++)
    {
        crc = crc_tab[(crc ^ p[i]) & 0x0F] ^ (crc >> 4);
        crc = crc_tab[(crc ^ (p[i] >> 4)) & 0x0F] ^ (crc >> 4);
    }
    return crc ^ 0xFFFFFFFFu;
}

static int read_meta(uint32_t *size, uint32_t *crc)
{
    int fd = open(OTA_META, O_RDONLY);
    if (fd < 0) return 0;
    uint8_t m[12];
    int ok = read(fd, m, 12) == 12 && m[0] == 'O' && m[1] == 'T' && m[2] == 'A' && m[3] == 'M';
    close(fd);
    if (!ok) return 0;
    if (size) *size = (uint32_t)m[4] | ((uint32_t)m[5] << 8) | ((uint32_t)m[6] << 16) | ((uint32_t)m[7] << 24);
    if (crc) *crc = (uint32_t)m[8] | ((uint32_t)m[9] << 8) | ((uint32_t)m[10] << 16) | ((uint32_t)m[11] << 24);
    return 1;
}

static int write_meta(uint32_t size, uint32_t crc)
{
    int fd = open(OTA_META, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    uint8_t m[12] = { 'O', 'T', 'A', 'M',
        (uint8_t)(size & 0xff), (uint8_t)((size >> 8) & 0xff), (uint8_t)((size >> 16) & 0xff), (uint8_t)((size >> 24) & 0xff),
        (uint8_t)(crc & 0xff), (uint8_t)((crc >> 8) & 0xff), (uint8_t)((crc >> 16) & 0xff), (uint8_t)((crc >> 24) & 0xff) };
    int ok = write(fd, m, 12) == 12;
    close(fd);
    return ok;
}

int ota_stage_open(uint32_t total)
{
    if (!nand_cache_ready() || total == 0 || total > OTA_MAX) return -1;
    if (s_fd >= 0) { close(s_fd); s_fd = -1; }
    s_fd = open(OTA_PART, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (s_fd < 0) return -1;
    s_crc = 0; s_rx = 0; s_total = total;
    return 0;
}

int ota_stage_write(const uint8_t *data, int n)
{
    if (s_fd < 0 || n <= 0) return -1;
    int w = write(s_fd, data, n);
    if (w > 0) { s_crc = crc32_upd(s_crc, data, w); s_rx += (uint32_t)w; }
    return w;
}

int ota_stage_verify(void)
{
    uint32_t size = 0, crc = 0;
    if (!read_meta(&size, &crc)) return 0;
    int fd = open(OTA_IMG, O_RDONLY);
    if (fd < 0) return 0;
    uint8_t buf[4096];
    uint32_t got = 0, c = 0;
    int n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) { c = crc32_upd(c, buf, n); got += (uint32_t)n; }
    close(fd);
    return got == size && c == crc;
}

int ota_stage_close(int *ok)
{
    if (ok) *ok = 0;
    if (s_fd < 0) return -1;
    close(s_fd); s_fd = -1;
    if (s_rx != s_total) { unlink(OTA_PART); return -1; }
    if (!write_meta(s_rx, s_crc)) { unlink(OTA_PART); return -1; }
    unlink(OTA_IMG);
    if (rename(OTA_PART, OTA_IMG) != 0) { unlink(OTA_PART); return -1; }
    int v = ota_stage_verify();
    if (ok) *ok = v;
    return v ? 0 : -1;
}

int ota_stage_present(void) { uint32_t s, c; return read_meta(&s, &c); }
uint32_t ota_stage_size(void) { uint32_t s = 0, c; read_meta(&s, &c); return s; }
uint32_t ota_stage_crc(void) { uint32_t s, c = 0; read_meta(&s, &c); return c; }

void ota_stage_clear(void)
{
    if (s_fd >= 0) { close(s_fd); s_fd = -1; }
    unlink(OTA_IMG); unlink(OTA_META); unlink(OTA_PART);
}

static void otastage(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "clear") == 0)
    {
        ota_stage_clear();
        rt_kprintf("ota stage cleared\n");
        return;
    }
    if (argc >= 2 && strcmp(argv[1], "verify") == 0)
    {
        rt_kprintf("ota verify: %s\n", ota_stage_verify() ? "PASS" : "FAIL");
        return;
    }
    if (!ota_stage_present()) { rt_kprintf("no staged firmware\n"); return; }
    rt_kprintf("staged: %u bytes crc=%08x verify=%s\n",
               (unsigned)ota_stage_size(), (unsigned)ota_stage_crc(),
               ota_stage_verify() ? "PASS" : "FAIL");
    rt_kprintf("note: slot switch/rollback is on-device bring-up (see docs)\n");
}
MSH_CMD_EXPORT(otastage, wireless OTA staging [verify|clear]);
