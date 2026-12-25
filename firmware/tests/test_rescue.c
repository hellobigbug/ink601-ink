/* test_rescue.c —— 救砖通道 INKF 容器与强制验签（ADR-23 / ADR-10）
 *
 * 三条裁定各自对应一组断言：
 *   1. 网页刷机与 SD 整片镜像都必须验签 —— 未烧录公钥一律拒绝；
 *   2. 整片镜像不走 INKP 的 part_count ≤ 8 与「拒绝 user/nvm/reserved」白名单；
 *   3. 不要把应用包当完整镜像写到地址 0 —— INKP 魔数被拒 + 清单地址必须等于分区表地址。
 */
#include "test_framework.h"
#include "ink601/app/ink_app_rescue.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_ota.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/ink_version.h"

#define RESCUE_TEST_PARTS 3u
#define RESCUE_TEST_MANIFEST ((uint32_t)RESCUE_TEST_PARTS * INK_RESCUE_PART_ENTRY_BYTES)

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* 清单区被改过之后必须重算清单 CRC，否则解析会先在 CRC 这一步挂掉，
 * 测不到后面的「地址/长度校验」与「验签」分支。 */
static void rescue_fix_manifest_crc(uint8_t *img)
{
    put_u32(img + 12u, ink_crc32(img + INK_RESCUE_HEADER_BYTES, (size_t)RESCUE_TEST_MANIFEST));
}

/* 签名覆盖头部 0..23 + 清单区（与 INKP 一致），**不含**签名字段自身。
 * 主机桩的判据是 sig[0..31] == sha256 桩摘要。 */
static void rescue_sign(uint8_t *img)
{
    uint8_t msg[24u + (INK_RESCUE_MAX_PARTS * INK_RESCUE_PART_ENTRY_BYTES)];
    uint8_t digest[32];

    ink_mem_copy(msg, img, 24u);
    ink_mem_copy(msg + 24u, img + INK_RESCUE_HEADER_BYTES, (size_t)RESCUE_TEST_MANIFEST);
    (void)ink_sec_sha256(msg, 24u + (size_t)RESCUE_TEST_MANIFEST, digest);
    ink_mem_copy(img + 24u, digest, 32u);
}

/* 造一份 INKF：ids/addrs/datas/lens 逐项给出，返回镜像总长（放不下返回 0）。 */
static size_t rescue_build(uint8_t *out, size_t cap, const uint32_t *ids, const uint32_t *addrs,
                           const uint8_t *const *datas, const uint32_t *lens, uint16_t n,
                           bool sign)
{
    size_t data_off = INK_RESCUE_HEADER_BYTES + (size_t)RESCUE_TEST_MANIFEST;
    size_t total = data_off;
    size_t pos;
    uint16_t i;

    for (i = 0u; i < n; ++i) {
        total += (size_t)lens[i];
    }
    if (total > cap) {
        return 0u;
    }
    ink_mem_set(out, 0, cap);
    put_u32(out + 0u, INK_RESCUE_MAGIC_LE);
    put_u16(out + 4u, (uint16_t)INK_FMT_VERSION);
    put_u16(out + 6u, n);
    put_u32(out + 8u, RESCUE_TEST_MANIFEST);
    put_u32(out + 12u, 0u);
    put_u32(out + 16u, (uint32_t)total);
    put_u32(out + 20u, sign ? 1u : 0u);

    for (i = 0u; i < n; ++i) {
        uint8_t *e = out + INK_RESCUE_HEADER_BYTES + ((size_t)i * INK_RESCUE_PART_ENTRY_BYTES);
        put_u32(e + 0u, ids[i]);
        put_u32(e + 4u, addrs[i]);
        put_u32(e + 8u, lens[i]);
        put_u32(e + 12u, ink_crc32(datas[i], (size_t)lens[i]));
        put_u32(e + 16u, 0u);
        put_u32(e + 20u, 0u);
    }
    rescue_fix_manifest_crc(out);

    pos = data_off;
    for (i = 0u; i < n; ++i) {
        ink_mem_copy(out + pos, datas[i], (size_t)lens[i]);
        pos += (size_t)lens[i];
    }
    if (sign) {
        rescue_sign(out);
    }
    return total;
}

void ink_test_run_rescue(void)
{
    static uint8_t img[512];
    static uint8_t bad[512];
    ink_rescue_img_t parsed;
    const uint8_t *data = NULL;
    uint32_t len = 0u;
    size_t total;
    size_t total2;
    /* user / app_a / nvm —— 整片镜像必须能写用户区，这正是 INKP 拒绝的那几个。 */
    static const uint8_t d_user[4] = {1u, 2u, 3u, 4u};
    static const uint8_t d_app[3] = {9u, 8u, 7u};
    static const uint8_t d_nvm[2] = {5u, 6u};
    const uint8_t *datas[RESCUE_TEST_PARTS];
    uint32_t ids[RESCUE_TEST_PARTS];
    uint32_t addrs[RESCUE_TEST_PARTS];
    uint32_t lens[RESCUE_TEST_PARTS];

    datas[0] = d_user;
    datas[1] = d_app;
    datas[2] = d_nvm;
    ids[0] = (uint32_t)INK_PART_USER;
    ids[1] = (uint32_t)INK_PART_APP_A;
    ids[2] = (uint32_t)INK_PART_NVM;
    addrs[0] = INK_PART_ADDR_USER;
    addrs[1] = INK_PART_ADDR_APP_A;
    addrs[2] = INK_PART_ADDR_NVM;
    lens[0] = (uint32_t)sizeof(d_user);
    lens[1] = (uint32_t)sizeof(d_app);
    lens[2] = (uint32_t)sizeof(d_nvm);

    INK_TEST_BEGIN("rescue: INKF 解析 + 分区数据 CRC");
    total = rescue_build(img, sizeof(img), ids, addrs, datas, lens, RESCUE_TEST_PARTS, true);
    INK_CHECK(total > INK_RESCUE_HEADER_BYTES);
    INK_CHECK(ink_rescue_is_full_image(img, total));
    INK_CHECK_EQ(ink_rescue_parse(img, total, &parsed), INK_OK);
    INK_CHECK_EQ(parsed.hdr.part_count, RESCUE_TEST_PARTS);
    INK_CHECK_EQ(parsed.parts[0].part_id, (uint32_t)INK_PART_USER);
    INK_CHECK_EQ(parsed.parts[0].addr, INK_PART_ADDR_USER);
    /* 分区数据按清单顺序紧密排列，逐个校验 crc_raw。 */
    INK_CHECK_EQ(ink_rescue_part_data(&parsed, 0u, &data, &len), INK_OK);
    INK_CHECK_EQ(len, 4);
    INK_CHECK_EQ(ink_mem_cmp(data, d_user, 4u), 0);
    INK_CHECK_EQ(ink_rescue_part_data(&parsed, 2u, &data, &len), INK_OK);
    INK_CHECK_EQ(len, 2);
    INK_CHECK_EQ(ink_mem_cmp(data, d_nvm, 2u), 0);
    INK_CHECK_EQ(ink_rescue_part_data(&parsed, 9u, &data, &len), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_rescue_part_data(NULL, 0u, &data, &len), INK_ERR_ARG);
    /* 数据被改一个字节 → 该分区 CRC 不过。 */
    ink_mem_copy(bad, img, total);
    bad[total - 1u] ^= 0xFFu;
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_OK);
    INK_CHECK_EQ(ink_rescue_part_data(&parsed, 2u, &data, &len), INK_ERR_CRC);
    INK_TEST_END();

    INK_TEST_BEGIN("rescue: 整片镜像不走 INKP 的白名单与 part_count ≤ 8");
    /* 白名单：user / nvm / reserved 在 INKP 里被拒，在 INKF 里必须放行。 */
    INK_CHECK(!ink_ota_part_allowed((uint32_t)INK_PART_USER));
    INK_CHECK(!ink_ota_part_allowed((uint32_t)INK_PART_NVM));
    INK_CHECK(!ink_ota_part_allowed((uint32_t)INK_PART_RESERVED));
    INK_CHECK(ink_rescue_part_allowed((uint32_t)INK_PART_USER));
    INK_CHECK(ink_rescue_part_allowed((uint32_t)INK_PART_NVM));
    INK_CHECK(ink_rescue_part_allowed((uint32_t)INK_PART_RESERVED));
    INK_CHECK(ink_rescue_part_allowed((uint32_t)INK_PART_BOOTLOADER));
    /* 不存在的分区号仍然拒绝：0（NONE）不是分区。 */
    INK_CHECK(!ink_rescue_part_allowed(0u));
    INK_CHECK(!ink_rescue_part_allowed((uint32_t)INK_PART_COUNT));
    INK_CHECK(!ink_rescue_part_allowed(0xFFFFFFFFu));
    /* 分区数上限：INKP 是 8，整片镜像更宽（要覆盖 ADR-02 的全部 11 个分区）。 */
    INK_CHECK(INK_RESCUE_MAX_PARTS > INK_OTA_MAX_PARTS);
    INK_CHECK(INK_RESCUE_MAX_PARTS >= (uint32_t)INK_PART_COUNT);
    /* 解析端同样不做白名单：user 在清单里是合法的。 */
    INK_CHECK_EQ(ink_rescue_parse(img, total, &parsed), INK_OK);
    INK_CHECK_EQ(parsed.parts[0].part_id, (uint32_t)INK_PART_USER);
    INK_TEST_END();

    INK_TEST_BEGIN("rescue: 不要把应用包当完整镜像写到地址 0");
    /* INKP 的魔数在这里必须被拒：魔数不同是第一道关。 */
    INK_CHECK_EQ(INK_OTA_MAGIC, 0x504B4E49u);
    INK_CHECK(INK_OTA_MAGIC != INK_RESCUE_MAGIC_LE);
    ink_mem_copy(bad, img, total);
    put_u32(bad + 0u, INK_OTA_MAGIC);
    INK_CHECK(!ink_rescue_is_full_image(bad, total));
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_FORMAT);
    /* 第二道关：清单里的 addr 必须等于分区表里该分区的起始地址。
     * 分区表里没有任何分区的地址是 0，所以「写到地址 0」在这里被拒。 */
    ink_mem_copy(bad, img, total);
    put_u32(bad + INK_RESCUE_HEADER_BYTES + 4u, 0u); /* 第 0 项 addr = 0 */
    rescue_fix_manifest_crc(bad);
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_RANGE);
    /* 长度越过分区大小同样拒绝：不能让一份镜像把 user 写爆。 */
    ink_mem_copy(bad, img, total);
    put_u32(bad + INK_RESCUE_HEADER_BYTES + 8u, 0x7FFFFFFFu); /* 第 0 项 raw_len 巨大 */
    rescue_fix_manifest_crc(bad);
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_RANGE);
    /* 不存在的分区号。 */
    ink_mem_copy(bad, img, total);
    put_u32(bad + INK_RESCUE_HEADER_BYTES + 0u, 0x1234u);
    rescue_fix_manifest_crc(bad);
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_RANGE);
    /* 头部被截断 / 参数 / 版本不符 / 清单 CRC 被改 / part_count = 0：各自错误码。 */
    INK_CHECK_EQ(ink_rescue_parse(img, 10u, &parsed), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_rescue_parse(NULL, total, &parsed), INK_ERR_ARG);
    INK_CHECK_EQ(ink_rescue_parse(img, total, NULL), INK_ERR_ARG);
    ink_mem_copy(bad, img, total);
    put_u16(bad + 4u, 0x7Fu);
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_VERSION);
    ink_mem_copy(bad, img, total);
    bad[INK_RESCUE_HEADER_BYTES + 5u] ^= 0x01u; /* 清单区被改，CRC 不重算 */
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_CRC);
    ink_mem_copy(bad, img, total);
    put_u16(bad + 6u, 0u);
    INK_CHECK_EQ(ink_rescue_parse(bad, total, &parsed), INK_ERR_RANGE);
    INK_TEST_END();

    INK_TEST_BEGIN("rescue: 网页刷机与 SD 整片镜像都必须验签");
    total2 = rescue_build(img, sizeof(img), ids, addrs, datas, lens, RESCUE_TEST_PARTS, true);
    INK_CHECK_EQ(total2, total);
    INK_CHECK_EQ(ink_rescue_parse(img, total2, &parsed), INK_OK);
    /* 未烧录公钥 → 拒绝升级，不做假密钥回落（ADR-10）。救砖通道尤其不能放松。 */
    ink_sec_host_set_pubkey(false);
    INK_CHECK_EQ(ink_rescue_verify(&parsed), INK_ERR_SIGNATURE);
    INK_CHECK_EQ(ink_rescue_verify(NULL), INK_ERR_ARG);
    /* 烧录公钥 + 签名正确 → 通过。 */
    {
        uint8_t pub[INK_OTA_PUBKEY_BYTES];
        ink_mem_set(pub, 0x5Au, sizeof(pub));
        ink_sec_host_set_pubkey_bytes(pub);
        INK_CHECK_EQ(ink_rescue_verify(&parsed), INK_OK);
    }
    /* 清单被改一个字节（清单 CRC 重算过，解析合法）→ 签名覆盖范围变了 → 验签失败。 */
    ink_mem_copy(bad, img, total2);
    bad[INK_RESCUE_HEADER_BYTES + 9u] ^= 0x01u;
    rescue_fix_manifest_crc(bad);
    INK_CHECK_EQ(ink_rescue_parse(bad, total2, &parsed), INK_OK);
    INK_CHECK_EQ(ink_rescue_verify(&parsed), INK_ERR_SIGNATURE);
    /* 没签名的镜像（flags=0）同样必须过验签关：签名位只是自描述，不是开关。 */
    total2 = rescue_build(bad, sizeof(bad), ids, addrs, datas, lens, RESCUE_TEST_PARTS, false);
    INK_CHECK_EQ(ink_rescue_parse(bad, total2, &parsed), INK_OK);
    INK_CHECK_EQ(ink_rescue_verify(&parsed), INK_ERR_SIGNATURE);
    ink_sec_host_set_pubkey(false);
    INK_TEST_END();
}
