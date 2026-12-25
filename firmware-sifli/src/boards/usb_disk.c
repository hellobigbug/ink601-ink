/*
 * USB MSC 代理块设备 "usbdisk"：只暴露 TF 卡（sd0，7.5GB，与官方固件一致）。
 * 机身内部存储不对电脑开放（不再回退 elmblk0）。
 * 注意：无 TF 检测脚，backend 在开机时固定；运行中物理拔卡只会让 PC 侧 IO 报错，
 * 不会中途换盘（如需热切换须加检测脚+重枚举）。
 */
#include <rtthread.h>
#include <rtdevice.h>
#include <string.h>

/* USB MSC 读路径诊断快照（单线环境下事后通过 msh usbdiag 读取） */
volatile unsigned int g_msc_seq, g_msc_done, g_msc_stage, g_msc_pos, g_msc_cnt;
/* 主机读盘失败的两类原因：没等到主循环卸载完成（并发保护生效）、
 * 或底层 sd0 读回来是 0（卡没上电/引脚被复用/卡本身读不动）。
 * U 盘模式期间串口被电脑占走，日志看不到，只能靠计数器事后查。 */
volatile unsigned int g_msc_notready, g_msc_readfail;
/* 主循环完成 / 与 /sdcard 卸载后才置 1；此前主机发来的扇区读写先等待，
 * 避免 PC 枚举后抢在卸载前读 sd0（与 FatFs 并发）。 */
volatile int g_usb_storage_ready;

static rt_device_t _backend_dev;
/* 返回 1 = 主循环已完成卸载可以访问；0 = 超时。
 * 超时绝不能放行：此时本地 FatFs 可能仍挂载，放行会与文件系统并发访问 sd0。 */
static int _wait_storage_ready(void)
{
    for (int i = 0; i < 500 && !g_usb_storage_ready; ++i)
        rt_thread_mdelay(10);
    return g_usb_storage_ready ? 1 : 0;
}
static rt_device_t _backend(void)
{
    rt_device_t d = _backend_dev;
    if (!d)
    {
        /* 只暴露 TF 卡；机身内部存储不对外 */
        d = rt_device_find("sd0");
        _backend_dev = d;
    }
    /* USB 模式进入时 main 会卸载 /sdcard，DFS 关闭 sd0 后 ref_count=0；
     * rt_device_read 在 ref_count==0 时直接返回 0（control 不检查），
     * 主机会收到 mstorage 缓冲里的陈旧堆数据。每次访问前确保后端已打开。 */
    if (d && !(d->open_flag & RT_DEVICE_OFLAG_OPEN))
        rt_device_open(d, RT_DEVICE_OFLAG_RDWR);
    return d;
}

static rt_err_t _usbdisk_control(rt_device_t dev, int cmd, void *args)
{
    rt_device_t b = _backend();
    (void)dev;
    if (!b) return -RT_ERROR;
    return rt_device_control(b, cmd, args);
}

static int _is_elm(rt_device_t b)
{
    return b && strcmp(b->parent.name, "elmblk0") == 0;
}

static void _put16(uint8_t *p, unsigned o, unsigned v) { p[o] = v & 0xFF; p[o + 1] = (v >> 8) & 0xFF; }
static unsigned _get16(const uint8_t *p, unsigned o) { return (unsigned)p[o] | ((unsigned)p[o + 1] << 8); }
static void _put32(uint8_t *p, unsigned o, uint32_t v)
{
    p[o] = v & 0xFF; p[o + 1] = (v >> 8) & 0xFF; p[o + 2] = (v >> 16) & 0xFF; p[o + 3] = (v >> 24) & 0xFF;
}
static uint32_t _get32(const uint8_t *p, unsigned o)
{
    return (uint32_t)p[o] | ((uint32_t)p[o + 1] << 8) | ((uint32_t)p[o + 2] << 16) | ((uint32_t)p[o + 3] << 24);
}

/* 内部 elm FAT 是 2048B/扇区，Windows U 盘只挂 512B/扇区。
 * 该卷是连续 FAT，簇不变，只需把 BPB 的扇区相关字段 ×4/÷4 即可让 Windows 正确挂载。 */
static void _vbr_scale(uint8_t *p, int mul)
{
    if (_get16(p, 11) != 2048 && mul > 1) return;   /* 已是 512 或非 2048 不改 */
    if (mul > 1)
    {
        _put16(p, 11, 512);
        p[13] = (uint8_t)(p[13] * 4);
        _put16(p, 14, _get16(p, 14) * 4);            /* RsvdSecCnt */
        if (_get16(p, 19)) _put16(p, 19, _get16(p, 19) * 4); /* TotSec16 */
        if (_get16(p, 22)) _put16(p, 22, _get16(p, 22) * 4); /* FATSz16 */
        if (_get32(p, 32)) _put32(p, 32, _get32(p, 32) * 4); /* TotSec32 */
        if (_get32(p, 36)) _put32(p, 36, _get32(p, 36) * 4); /* FATSz32 */
    }
    else
    {
        if (_get16(p, 11) != 512) return;
        _put16(p, 11, 2048);
        p[13] = (uint8_t)(p[13] / 4);
        _put16(p, 14, _get16(p, 14) / 4);
        if (_get16(p, 19)) _put16(p, 19, _get16(p, 19) / 4);
        if (_get16(p, 22)) _put16(p, 22, _get16(p, 22) / 4);
        if (_get32(p, 32)) _put32(p, 32, _get32(p, 32) / 4);
        if (_get32(p, 36)) _put32(p, 36, _get32(p, 36) / 4);
    }
}

static rt_size_t _usbdisk_read(rt_device_t dev, rt_off_t pos, void *buffer, rt_size_t count)
{
    if (!_wait_storage_ready()) { g_msc_notready++; return 0; }
    rt_device_t b = _backend();
    (void)dev;
    if (!b) return 0;
    g_msc_pos = (unsigned)pos; g_msc_cnt = (unsigned)count;
    g_msc_stage = 1; g_msc_seq++;
    rt_kprintf("[msc] rd %s pos=%u cnt=%u\n", b->parent.name, (unsigned)pos, (unsigned)count);
    /* SPI DMA 要求缓冲对齐；MSC 缓冲来自 rt_malloc 未必 32B 对齐 → 对齐 bounce */
    void *ab = rt_malloc_align(count * 512, 32);
    if (!ab) { g_msc_stage = 2; return rt_device_read(b, pos, buffer, count); }
    g_msc_stage = 2;
    rt_size_t n = rt_device_read(b, pos, ab, count);
    g_msc_stage = 3; g_msc_done++;
    if (!n) g_msc_readfail++;
    if (n) rt_memcpy(buffer, ab, n * 512);
    if (n && pos == 0 && _is_elm(b)) _vbr_scale((uint8_t *)buffer, 4);
    rt_free_align(ab);
    return n;
}

static rt_size_t _usbdisk_write(rt_device_t dev, rt_off_t pos, const void *buffer, rt_size_t count)
{
    if (!_wait_storage_ready()) return 0;
    rt_device_t b = _backend();
    (void)dev;
    if (!b) return 0;
    rt_kprintf("[msc] wr %s pos=%u cnt=%u\n", b->parent.name, (unsigned)pos, (unsigned)count);
    void *ab = rt_malloc_align(count * 512, 32);
    if (!ab) return rt_device_write(b, pos, buffer, count);
    rt_memcpy(ab, buffer, count * 512);
    if (pos == 0 && _is_elm(b)) _vbr_scale((uint8_t *)ab, 1);
    rt_size_t n = rt_device_write(b, pos, ab, count);
    rt_free_align(ab);
    return n;
}

static struct rt_device _usbdisk_dev;

static int usbdisk_register(void)
{
    rt_memset(&_usbdisk_dev, 0, sizeof(_usbdisk_dev));
    _usbdisk_dev.type = RT_Device_Class_Block;
    _usbdisk_dev.read = _usbdisk_read;
    _usbdisk_dev.write = _usbdisk_write;
    _usbdisk_dev.control = _usbdisk_control;
    return rt_device_register(&_usbdisk_dev, "usbdisk",
                              RT_DEVICE_FLAG_RDWR | RT_DEVICE_FLAG_REMOVABLE);
}
INIT_COMPONENT_EXPORT(usbdisk_register);
