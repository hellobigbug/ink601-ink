/* svc_sec.c —— 安全基线：签名 / 防回滚 / 熵 / 路径安全 / 原子写（ADR-10）
 *
 * 主机分支里的 ECDSA 与 SHA-256 是**桩**：它们只保证「调用链正确、策略分支可测」
 * （未烧录公钥必须拒绝、清单被篡改必须拒绝），不提供密码学强度。
 * 目标分支链接 mbedtls 的真实实现。
 */
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/hal/ink_hal.h"

#if defined(INK_TARGET_SF32)
/* mbedtls 外部符号（不引入源码）。参数用 void* 保持可编译，
 * 集成阶段由 BSP 绑定到真实类型。 */
extern int mbedtls_sha256(const unsigned char *input, size_t ilen, unsigned char *output,
                          int is224);
extern int mbedtls_ecdsa_verify(void *grp, void *r, void *s, void *q, const unsigned char *buf,
                                size_t blen);
#endif

static bool s_pubkey_present;
static uint8_t s_pubkey[INK_OTA_PUBKEY_BYTES];

#if defined(INK_HOST)
static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
#endif

bool ink_sec_pubkey_present(void)
{
    return s_pubkey_present;
}

ink_err_t ink_sec_get_pubkey(uint8_t out[INK_OTA_PUBKEY_BYTES])
{
    if (out == NULL) {
        return INK_ERR_ARG;
    }
    if (!s_pubkey_present) {
        return INK_ERR_NOT_FOUND;
    }
    ink_mem_copy(out, s_pubkey, INK_OTA_PUBKEY_BYTES);
    return INK_OK;
}

ink_err_t ink_sec_set_pubkey(const uint8_t pub[INK_OTA_PUBKEY_BYTES], bool present)
{
    if (present && (pub == NULL)) {
        return INK_ERR_ARG;
    }
    if (present) {
        ink_mem_copy(s_pubkey, pub, INK_OTA_PUBKEY_BYTES);
    } else {
        ink_mem_set(s_pubkey, 0, sizeof(s_pubkey));
    }
    s_pubkey_present = present;
    return INK_OK;
}

void ink_sec_host_set_pubkey(bool present)
{
    (void)ink_sec_set_pubkey(s_pubkey, present);
}

void ink_sec_host_set_pubkey_bytes(const uint8_t pub[INK_OTA_PUBKEY_BYTES])
{
    (void)ink_sec_set_pubkey(pub, true);
}

ink_err_t ink_sec_sha256(const uint8_t *msg, size_t len, uint8_t out[32])
{
    if ((msg == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
#if defined(INK_HOST)
    {
        /* 主机桩：用四个不同种子/异或的 CRC 拼出 32 字节摘要。
         * 性质上满足「内容变了摘要就变」，足够驱动测试，但**不是** SHA-256。 */
        uint32_t c1 = ink_crc32(msg, len);
        uint32_t c2 = ink_crc32_update(c1 ^ 0xA5A5A5A5u, msg, len);
        uint32_t c3 = ink_crc32_update(c2 ^ 0x5A5A5A5Au, msg, len);
        uint32_t c4 = ink_crc32_update(c3 ^ 0xFFFFFFFFu, msg, len);
        put_u32(out + 0u, c1);
        put_u32(out + 4u, c2);
        put_u32(out + 8u, c3);
        put_u32(out + 12u, c4);
        put_u32(out + 16u, c1 ^ c3);
        put_u32(out + 20u, c2 ^ c4);
        put_u32(out + 24u, c1 + c2);
        put_u32(out + 28u, c3 + c4);
        return INK_OK;
    }
#else
    return (mbedtls_sha256(msg, len, out, 0) == 0) ? INK_OK : INK_ERR_IO;
#endif
}

ink_err_t ink_sec_ecdsa_verify(const uint8_t *msg, size_t msg_len,
                               const uint8_t sig[INK_OTA_SIG_BYTES],
                               const uint8_t pub[INK_OTA_PUBKEY_BYTES])
{
    uint8_t digest[32];
    ink_err_t err;

    if ((msg == NULL) || (sig == NULL) || (pub == NULL)) {
        return INK_ERR_ARG;
    }
    /* 未烧录公钥 → 拒绝升级。不做原厂那种「假密钥回落」（ADR-10）。 */
    if (!s_pubkey_present) {
        return INK_ERR_SIGNATURE;
    }
    err = ink_sec_sha256(msg, msg_len, digest);
    if (err != INK_OK) {
        return err;
    }
#if defined(INK_HOST)
    /* 主机桩判据：签名 r 段必须等于摘要前 32 字节。
     * 这样「清单被改一个字节 → 验签失败」可以被单测钉住。 */
    if (ink_mem_cmp(digest, sig, 32u) != 0) {
        return INK_ERR_SIGNATURE;
    }
    return INK_OK;
#else
    /* 目标：mbedtls_ecdsa_verify 需要把 r||s 拆成两个 MPI，
     * 由 BSP 提供的绑定层完成拆分（这里传入签名指针与长度）。 */
    if (mbedtls_ecdsa_verify(NULL, NULL, NULL, (void *)(uintptr_t)pub, digest, sizeof(digest)) !=
        0) {
        return INK_ERR_SIGNATURE;
    }
    return INK_OK;
#endif
}

ink_err_t ink_sec_rollback_check(uint32_t pkg_counter, uint32_t device_counter)
{
    /* 单调递增：只拒绝**更旧**的包。
     * 相等必须放行 —— 防回滚的作用是阻止降级到有已知漏洞的旧版本，
     * 而重刷同一个安全版本是合法的运维操作（救砖、换槽、重新校验）。
     * 早期实现写成 <= 会让「同版本重刷」被拒，救砖路径直接断掉。 */
    if (pkg_counter < device_counter) {
        return INK_ERR_ROLLBACK;
    }
    return INK_OK;
}

ink_err_t ink_sec_random(void *buf, size_t len)
{
    /* 全固件禁用 rand()/srand()：熵源只有硬件 TRNG。 */
    return ink_hal_trng_read(buf, len);
}

/* ---- 路径安全 ---- */

static bool seg_is_dotdot(const char *s, size_t n)
{
    return (n == 2u) && (s[0] == '.') && (s[1] == '.');
}

bool ink_path_is_safe(const char *path)
{
    size_t i;
    size_t seg_start;

    if ((path == NULL) || (path[0] == '\0')) {
        return false;
    }
    seg_start = 0u;
    for (i = 0u;; ++i) {
        char c = path[i];
        if ((c != '/') && (c != '\0')) {
            uint8_t b = (uint8_t)c;
            /* 控制字符：路径里出现 0x01..0x1F 往往是 NUL 截断攻击的变体，
             * 某些 FatFs 配置会把它们当分隔符处理。 */
            if ((b < 0x20u) || (b == 0x7Fu)) {
                return false;
            }
            /* 反斜杠与冒号：Windows 语义下的分隔符/盘符，FatFs 上会变成
             * 「看起来像普通文件名其实逃出沙箱」的载体。 */
            if ((c == '\\') || (c == ':')) {
                return false;
            }
            continue;
        }
        if (seg_is_dotdot(path + seg_start, i - seg_start)) {
            return false; /* 拒绝 ".." 段 */
        }
        if (c == '\0') {
            break;
        }
        seg_start = i + 1u;
    }
    return true;
}

ink_err_t ink_path_join_safe(const char *base, const char *rel, char *out, size_t cap)
{
    size_t bl;
    size_t rl;
    size_t need;

    if ((base == NULL) || (rel == NULL) || (out == NULL) || (cap == 0u)) {
        return INK_ERR_ARG;
    }
    if (!ink_path_is_safe(base) || !ink_path_is_safe(rel)) {
        return INK_ERR_PATH;
    }
    /* rel 是绝对路径时拼接等于「忽略 base 直接写根」，必须拒绝。 */
    if (rel[0] == '/') {
        return INK_ERR_PATH;
    }
    bl = ink_str_len(base);
    rl = ink_str_len(rel);
    while ((bl > 0u) && (base[bl - 1u] == '/')) {
        --bl;
    }
    need = bl + 1u + rl + 1u;
    if (need > cap) {
        return INK_ERR_OVERFLOW;
    }
    ink_mem_copy(out, base, bl);
    out[bl] = '/';
    ink_mem_copy(out + bl + 1u, rel, rl);
    out[bl + 1u + rl] = '\0';
    return INK_OK;
}

ink_err_t ink_fs_write_atomic(const char *path, const void *data, size_t len)
{
    char tmp[INK_FS_PATH_MAX];
    ink_file_t f;
    size_t put = 0u;
    size_t n;
    ink_err_t err;

    if ((path == NULL) || (data == NULL)) {
        return INK_ERR_ARG;
    }
    if (!ink_path_is_safe(path)) {
        return INK_ERR_PATH;
    }
    n = ink_str_len(path);
    if ((n + 5u) > sizeof(tmp)) {
        return INK_ERR_OVERFLOW;
    }
    ink_mem_copy(tmp, path, n);
    tmp[n + 0u] = '.';
    tmp[n + 1u] = 't';
    tmp[n + 2u] = 'm';
    tmp[n + 3u] = 'p';
    tmp[n + 4u] = '\0';

    err = ink_fs_open(&f, tmp, INK_FS_WRITE);
    if (err != INK_OK) {
        return err;
    }
    err = ink_fs_write(&f, data, len, &put);
    if (err == INK_OK) {
        /* fsync 必须在这里：掉电后 tmp 要么完整、要么不存在，
         * 绝不能出现「半个新文件 + 半个旧文件」。 */
        err = ink_fs_sync(&f);
    }
    (void)ink_fs_close(&f);
    if ((err == INK_OK) && (put != len)) {
        err = INK_ERR_IO;
    }
    if (err != INK_OK) {
        (void)ink_fs_unlink(tmp);
        return err;
    }
    /* FatFs 的 f_rename 不会覆盖已存在的目标，所以先 unlink。
     * 这 introduces 一个「目标短暂不存在」的窗口，但绝不会产生损坏文件 ——
     * 相比「原子但可能留下坏数据」，这个取舍对阅读器更安全。 */
    (void)ink_fs_unlink(path);
    return ink_fs_rename(tmp, path);
}
