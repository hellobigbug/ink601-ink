/* test_store.c —— 存储格式的单元测试：NVM TLV / KV 与 <book>.inkmeta（ADR-14）
 *
 * 两个容器都带 CRC：NAND 上一个翻转位如果不校验，会被当成「合法设置」读进来，
 * 表现为「亮度突然变成 0」「字号变成 65535」这类无法复现的怪现象。
 */
#include "test_framework.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_meta.h"
#include "ink601/svc/ink_svc_nvm.h"
/* ---- NVM ---- */

void ink_test_run_nvm(void)
{
    static uint8_t buf[512];
    ink_tlv_t items[3];
    ink_tlv_t out[8];
    ink_kv_t kvs[2];
    ink_kv_t kout[8];
    uint8_t v0[4] = {1u, 2u, 3u, 4u};
    uint8_t v1[2] = {0xAAu, 0x55u};
    uint8_t v2[8] = {9u, 8u, 7u, 6u, 5u, 4u, 3u, 2u};
    size_t n = 0u;
    uint16_t cnt = 0u;

    items[0].type = 0x0101u;
    items[0].len = 4u;
    items[0].val = v0;
    items[1].type = 0x0201u;
    items[1].len = 2u;
    items[1].val = v1;
    items[2].type = 0x0301u;
    items[2].len = 8u;
    items[2].val = v2;

    INK_TEST_BEGIN("nvm: TLV build/parse 往返 + CRC 损坏被拒");
    INK_CHECK_EQ(ink_nvm_tlv_build(items, 3u, buf, sizeof(buf), &n), INK_OK);
    INK_CHECK_EQ(n, INK_NVM_HEADER_BYTES + 4u + 4u + 4u + 2u + 4u + 8u);
    INK_CHECK_EQ(ink_nvm_tlv_parse(buf, n, out, 8u, &cnt), INK_OK);
    INK_CHECK_EQ(cnt, 3);
    INK_CHECK_EQ(out[1].type, 0x0201);
    INK_CHECK_EQ(out[1].len, 2);
    INK_CHECK_EQ(ink_mem_cmp(out[1].val, v1, 2u), 0);
    INK_CHECK(ink_nvm_tlv_find(out, cnt, 0x0301u) != NULL);
    INK_CHECK(ink_nvm_tlv_find(out, cnt, 0x9999u) == NULL);
    INK_CHECK_EQ(ink_nvm_tlv_build(items, 3u, buf, 20u, &n), INK_ERR_NOMEM);
    buf[20] ^= 0x01u;
    INK_CHECK_EQ(ink_nvm_tlv_parse(buf, n, out, 8u, &cnt), INK_ERR_CRC);
    buf[20] ^= 0x01u;
    buf[0] = 'X';
    INK_CHECK_EQ(ink_nvm_tlv_parse(buf, n, out, 8u, &cnt), INK_ERR_FORMAT);
    INK_TEST_END();

    INK_TEST_BEGIN("nvm: KV pack/unpack 往返 + 运行期镜像");
    kvs[0].key = INK_KV_FONT_SIZE;
    kvs[0].len = 2u;
    kvs[0].val[0] = 24u;
    kvs[0].val[1] = 0u;
    kvs[1].key = INK_KV_LANGUAGE;
    kvs[1].len = 1u;
    kvs[1].val[0] = 1u;
    INK_CHECK_EQ(ink_kv_pack(kvs, 2u, buf, sizeof(buf), &n), INK_OK);
    INK_CHECK_EQ(ink_kv_unpack(buf, n, kout, 8u, &cnt), INK_OK);
    INK_CHECK_EQ(cnt, 2);
    INK_CHECK_EQ(kout[0].key, INK_KV_FONT_SIZE);
    INK_CHECK_EQ(kout[0].val[0], 24);
    INK_CHECK_EQ(kout[1].key, INK_KV_LANGUAGE);
    INK_CHECK_EQ(kout[1].val[0], 1);

    ink_nvm_reset();
    INK_CHECK_EQ(ink_nvm_count(), 0);
    INK_CHECK_EQ(ink_nvm_set(INK_KV_FONT_SIZE, v0, 4u), INK_OK);
    INK_CHECK_EQ(ink_nvm_count(), 1);
    INK_CHECK_EQ(ink_nvm_get(INK_KV_FONT_SIZE, kout[0].val, INK_KV_MAX_VAL, NULL), INK_OK);
    INK_CHECK_EQ(ink_nvm_get(INK_KV_LANGUAGE, kout[0].val, INK_KV_MAX_VAL, NULL),
                 INK_ERR_NOT_FOUND);
    INK_CHECK_EQ(ink_nvm_set(INK_KV_FONT_SIZE, v1, 2u), INK_OK);
    INK_CHECK_EQ(ink_nvm_count(), 1); /* 同键覆盖，不新增 */
    INK_CHECK_EQ(ink_nvm_set(INK_KV_FONT_SIZE, v0, 0u), INK_ERR_ARG);
    ink_nvm_reset();
    INK_TEST_END();

    INK_TEST_BEGIN("nvm: 128 槽容量 + 落盘缓冲装得下满载 KV");
    /* 23 个已定义键 + ADR-17~23 的 27 个新键 = 50；64 槽只剩 14 个余量，
     * 而「加一个设置键」是最频繁的改动，写满之后 ink_nvm_set() 会 OVERFLOW，
     * 表现是「新设置存不上」——所以上限提到 128。 */
    INK_CHECK_EQ(INK_NVM_MAX_ITEMS, 128);
    INK_CHECK(INK_NVM_MAX_ITEMS >= 50u);
    ink_fs_host_reset();
    ink_nvm_reset();
    {
        uint8_t big[INK_KV_MAX_VAL];
        uint16_t i;

        ink_mem_set(big, 0xA5, sizeof(big));
        for (i = 0u; i < (uint16_t)INK_NVM_MAX_ITEMS; ++i) {
            big[0] = (uint8_t)i;
            INK_CHECK_EQ(ink_nvm_set((uint16_t)(0x1000u + i), big, (uint16_t)sizeof(big)), INK_OK);
        }
        INK_CHECK_EQ(ink_nvm_count(), INK_NVM_MAX_ITEMS);
        /* 第 129 个键必须显式 OVERFLOW，而不是静默丢一条设置。 */
        INK_CHECK_EQ(ink_nvm_set(0x9000u, big, (uint16_t)sizeof(big)), INK_ERR_OVERFLOW);
        INK_CHECK_EQ(ink_nvm_count(), INK_NVM_MAX_ITEMS);
        /* 满载落盘：128 × (4 + 32) + 16 = 4624 B > 一个 NAND 页（4096 B）。
         * 落盘缓冲如果还是 4096，这里会静默返回 INK_ERR_NOMEM ——
         * 设置看起来存上了，一掉电就没了。 */
        INK_CHECK_EQ(ink_nvm_flush(), INK_OK);
        ink_nvm_reset();
        INK_CHECK_EQ(ink_nvm_count(), 0);
        INK_CHECK_EQ(ink_nvm_load(), INK_OK);
        INK_CHECK_EQ(ink_nvm_count(), INK_NVM_MAX_ITEMS);
        INK_CHECK_EQ(ink_nvm_get(0x1000u, kout[0].val, INK_KV_MAX_VAL, NULL), INK_OK);
        INK_CHECK_EQ(kout[0].val[0], 0);
        INK_CHECK_EQ(ink_nvm_get((uint16_t)(0x1000u + 127u), kout[0].val, INK_KV_MAX_VAL, NULL),
                     INK_OK);
        INK_CHECK_EQ(kout[0].val[0], 127);
    }
    ink_nvm_reset();
    INK_TEST_END();
}

/* ---- .inkmeta ---- */

void ink_test_run_meta(void)
{
    static uint8_t buf[INK_META_MAX_BYTES];
    static ink_meta_t m;
    static ink_meta_t back;
    ink_meta_bookmark_t bm;
    size_t n = 0u;
    uint16_t i;

    INK_TEST_BEGIN("inkmeta: encode/decode 往返 + CRC 损坏被拒");
    ink_meta_init(&m);
    m.has_layout = true;
    m.layout.style_hash = 0xDEADBEEFu;
    m.layout.chapter = 3u;
    m.layout.page_count = 120u;
    m.layout.page_index_off = 4096u;
    m.layout.chapter_off = 8192u;
    m.layout.payload_len = 65536u;
    ink_meta_set_progress(&m, 3u, 42u, 100u, 0u, 1700000000u, 350u);
    m.bm_count = 2u;
    m.bm[0].chapter = 3u;
    m.bm[0].page = 10u;
    m.bm[0].anchor_line = 220u;
    m.bm[0].anchor_off = 0u;
    m.bm[0].timestamp = 1u;
    ink_mem_copy(m.bm[0].note, "first", 6u);
    m.bm[1].chapter = 3u;
    m.bm[1].page = 20u;
    m.bm[1].anchor_line = 440u;
    m.bm[1].anchor_off = 5u;
    m.bm[1].timestamp = 2u;

    INK_CHECK_EQ(ink_meta_encode(&m, buf, sizeof(buf), &n), INK_OK);
    INK_CHECK_EQ(ink_meta_decode(buf, n, &back), INK_OK);
    INK_CHECK(back.has_layout);
    INK_CHECK(back.has_progress);
    INK_CHECK_EQ(back.layout.style_hash, (int64_t)0xDEADBEEFu);
    INK_CHECK_EQ(back.layout.payload_len, 65536);
    INK_CHECK_EQ(back.progress.page, 42);
    INK_CHECK_EQ(back.progress.anchor_line, 100); /* 双锚点一起回来 */
    INK_CHECK_EQ(back.progress.percent_x10, 350);
    INK_CHECK_EQ(back.bm_count, 2);
    INK_CHECK_EQ(back.bm[1].page, 20);
    INK_CHECK_EQ(back.bm[1].anchor_off, 5);
    INK_CHECK(ink_str_eq(back.bm[0].note, "first"));

    buf[n - 1u] ^= 0xFFu;
    INK_CHECK_EQ(ink_meta_decode(buf, n, &back), INK_ERR_CRC);
    buf[n - 1u] ^= 0xFFu;
    buf[0] = 'Z';
    INK_CHECK_EQ(ink_meta_decode(buf, n, &back), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_meta_encode(&m, buf, 20u, &n), INK_ERR_NOMEM);
    INK_TEST_END();

    INK_TEST_BEGIN("inkmeta: 书签增删与 64 条上限");
    ink_meta_init(&m);
    ink_mem_set(&bm, 0, sizeof(bm));
    for (i = 0; i < INK_META_MAX_BOOKMARKS; ++i) {
        bm.page = i;
        INK_CHECK_EQ(ink_meta_bm_add(&m, &bm), INK_OK);
    }
    INK_CHECK_EQ(m.bm_count, INK_META_MAX_BOOKMARKS);
    INK_CHECK_EQ(ink_meta_bm_add(&m, &bm), INK_ERR_OVERFLOW);
    INK_CHECK_EQ(ink_meta_bm_del(&m, 0u), INK_OK);
    INK_CHECK_EQ(m.bm_count, INK_META_MAX_BOOKMARKS - 1u);
    INK_CHECK_EQ(m.bm[0].page, 1); /* 后续条目前移 */
    INK_CHECK_EQ(ink_meta_bm_del(&m, 200u), INK_ERR_RANGE);
    INK_TEST_END();

    INK_TEST_BEGIN("layout 缓存：.inkmeta type=1 是唯一权威，旧 .inkl 只读迁移");
    {
        ink_meta_layout_t lay;
        ink_meta_layout_t lay_back;
        uint8_t lbuf[INK_LAYOUT_LEGACY_TOTAL_BYTES];
        uint8_t lbuf2[INK_LAYOUT_LEGACY_TOTAL_BYTES];
        size_t ln = 0u;
        size_t got = 0u;
        bool migrated = true;

        /* ---- 纯函数：旧格式往返（只在测试里造夹具，固件运行期不写 .inkl） ---- */
        lay.style_hash = 0x12345678u;
        lay.chapter = 2u;
        lay.page_count = 77u;
        lay.page_index_off = 4096u;
        lay.chapter_off = 8192u;
        lay.payload_len = 65536u;
        INK_CHECK_EQ(ink_layout_legacy_encode(&lay, lbuf, sizeof(lbuf), &ln), INK_OK);
        INK_CHECK_EQ(ln, INK_LAYOUT_LEGACY_TOTAL_BYTES);
        INK_CHECK_EQ(ink_layout_legacy_decode(lbuf, ln, &lay_back), INK_OK);
        INK_CHECK_EQ(lay_back.style_hash, (int64_t)0x12345678u);
        INK_CHECK_EQ(lay_back.chapter, 2);
        INK_CHECK_EQ(lay_back.page_count, 77);
        INK_CHECK_EQ(lay_back.page_index_off, 4096);
        INK_CHECK_EQ(lay_back.chapter_off, 8192);
        INK_CHECK_EQ(lay_back.payload_len, 65536);
        /* 魔数 / 版本 / CRC 三种失败各有对应错误码。 */
        ink_mem_copy(lbuf2, lbuf, ln);
        lbuf2[0] = 'X';
        INK_CHECK_EQ(ink_layout_legacy_decode(lbuf2, ln, &lay_back), INK_ERR_FORMAT);
        ink_mem_copy(lbuf2, lbuf, ln);
        lbuf2[4] = 0x7Fu;
        INK_CHECK_EQ(ink_layout_legacy_decode(lbuf2, ln, &lay_back), INK_ERR_VERSION);
        ink_mem_copy(lbuf2, lbuf, ln);
        lbuf2[ln - 1u] ^= 0xFFu;
        INK_CHECK_EQ(ink_layout_legacy_decode(lbuf2, ln, &lay_back), INK_ERR_CRC);
        INK_CHECK_EQ(ink_layout_legacy_decode(lbuf, 8u, &lay_back), INK_ERR_FORMAT);
        INK_CHECK_EQ(ink_layout_legacy_decode(NULL, ln, &lay_back), INK_ERR_ARG);
        INK_CHECK_EQ(ink_layout_legacy_decode(lbuf, ln, NULL), INK_ERR_ARG);
        INK_CHECK_EQ(ink_layout_legacy_encode(&lay, lbuf2, 8u, &ln), INK_ERR_NOMEM);
        INK_CHECK_EQ(ink_layout_legacy_encode(NULL, lbuf2, sizeof(lbuf2), &ln), INK_ERR_ARG);

        /* ---- 迁移：.inkmeta 没有 type=1 段 → 回退读 .inkl → 迁进 .inkmeta ---- */
        ink_fs_host_reset();
        ink_meta_init(&m);
        ink_meta_set_progress(&m, 2u, 42u, 100u, 0u, 1700000000u, 350u);
        INK_CHECK(!m.has_layout);
        INK_CHECK_EQ(ink_meta_save("user/books/a.epub.inkmeta", &m), INK_OK);
        INK_CHECK_EQ(ink_fs_write_file("user/books/a.epub.inkl", lbuf, (size_t)ln), INK_OK);

        migrated = true;
        ink_meta_init(&back);
        INK_CHECK_EQ(ink_meta_layout_load("user/books/a.epub.inkmeta", "user/books/a.epub.inkl", &back,
                                          &migrated),
                     INK_OK);
        INK_CHECK(migrated);
        INK_CHECK(back.has_layout);
        INK_CHECK_EQ(back.layout.style_hash, (int64_t)0x12345678u);
        INK_CHECK_EQ(back.layout.page_count, 77);
        /* 迁移不能丢进度：.inkmeta 里原有的段必须原样保留。 */
        INK_CHECK(back.has_progress);
        INK_CHECK_EQ(back.progress.page, 42);
        INK_CHECK_EQ(back.progress.anchor_line, 100);

        /* 权威源里现在真的有 type=1 段了。 */
        ink_meta_init(&m);
        INK_CHECK_EQ(ink_meta_load("user/books/a.epub.inkmeta", &m), INK_OK);
        INK_CHECK(m.has_layout);
        INK_CHECK_EQ(m.layout.style_hash, (int64_t)0x12345678u);

        /* 第二次载入走权威源，不再迁移。 */
        migrated = true;
        ink_meta_init(&back);
        INK_CHECK_EQ(ink_meta_layout_load("user/books/a.epub.inkmeta", "user/books/a.epub.inkl", &back,
                                          &migrated),
                     INK_OK);
        INK_CHECK(!migrated);
        INK_CHECK(back.has_layout);

        /* .inkl 一个字节都没被写：内容与迁移前逐字节一致。 */
        INK_CHECK_EQ(ink_fs_read_file("user/books/a.epub.inkl", lbuf2, sizeof(lbuf2), &got), INK_OK);
        INK_CHECK_EQ(got, ln);
        INK_CHECK_EQ(ink_mem_cmp(lbuf, lbuf2, (size_t)ln), 0);

        /* 两边都没有排版缓存 → NOT_FOUND（调用方该重排）。 */
        ink_fs_host_reset();
        INK_CHECK_EQ(ink_meta_layout_load("user/books/none.inkmeta", "user/books/none.inkl", &back,
                                          &migrated),
                     INK_ERR_NOT_FOUND);
        INK_CHECK(!migrated);
        INK_CHECK_EQ(ink_meta_layout_load(NULL, "x", &back, &migrated), INK_ERR_ARG);
        INK_CHECK_EQ(ink_meta_layout_load("x", NULL, &back, &migrated), INK_ERR_NOT_FOUND);

        /* .inkmeta 损坏而 .inkl 还在：拒绝迁移 —— 坏文件里可能有进度与书签，
         * 覆盖它等于丢数据。 */
        ink_fs_host_reset();
        ink_meta_init(&m);
        ink_meta_set_progress(&m, 2u, 7u, 8u, 0u, 1u, 10u);
        INK_CHECK_EQ(ink_meta_save("user/books/b.epub.inkmeta", &m), INK_OK);
        INK_CHECK_EQ(ink_fs_write_file("user/books/b.epub.inkl", lbuf, (size_t)ln), INK_OK);
        {
            uint8_t tmp[64];
            size_t tn = 0u;
            INK_CHECK_EQ(ink_fs_read_file("user/books/b.epub.inkmeta", tmp, sizeof(tmp), &tn),
                         INK_OK);
            tmp[tn - 1u] ^= 0xFFu; /* 破坏 CRC */
            INK_CHECK_EQ(ink_fs_write_file("user/books/b.epub.inkmeta", tmp, tn), INK_OK);
        }
        migrated = true;
        ink_meta_init(&back);
        INK_CHECK_EQ(ink_meta_layout_load("user/books/b.epub.inkmeta", "user/books/b.epub.inkl", &back,
                                          &migrated),
                     INK_ERR_CRC);
        INK_CHECK(!migrated);
        INK_CHECK(!back.has_layout);
    }
    INK_TEST_END();
}

/* ---- 目录列举 ---- */

void ink_test_run_fs(void)
{
    static const char k_payload[] = "x";
    ink_stat_t items[8];
    uint16_t n = 0u;
    uint16_t i;
    bool saw_book = false;
    bool saw_sub = false;
    bool saw_grandchild = false;
    bool saw_sibling = false;

    INK_TEST_BEGIN("fs: 目录列举只返回直接子项，且区分空目录与不存在");
    ink_fs_host_reset();
    INK_CHECK_EQ(ink_fs_mkdir("user"), INK_OK);
    INK_CHECK_EQ(ink_fs_mkdir("user/books"), INK_OK);
    INK_CHECK_EQ(ink_fs_mkdir("user/books2"), INK_OK);
    INK_CHECK_EQ(ink_fs_mkdir("user/books/sub"), INK_OK);
    INK_CHECK_EQ(ink_fs_write_file("user/books/a.epub", k_payload, 1u), INK_OK);
    INK_CHECK_EQ(ink_fs_write_file("user/books/b.txt", k_payload, 1u), INK_OK);
    INK_CHECK_EQ(ink_fs_write_file("user/books/sub/c.epub", k_payload, 1u), INK_OK);
    INK_CHECK_EQ(ink_fs_write_file("user/books2/d.epub", k_payload, 1u), INK_OK);

    INK_CHECK_EQ(ink_fs_list_dir("user/books", items, 8u, &n), INK_OK);
    INK_CHECK_EQ(n, 3); /* a.epub + b.txt + sub */
    for (i = 0u; i < n; ++i) {
        if (ink_str_eq(items[i].name, "a.epub")) {
            saw_book = true;
            INK_CHECK(!items[i].is_dir);
        } else if (ink_str_eq(items[i].name, "sub")) {
            saw_sub = true;
            INK_CHECK(items[i].is_dir);
        } else if (ink_str_eq(items[i].name, "c.epub")) {
            saw_grandchild = true; /* 不应出现 */
        } else if (ink_str_eq(items[i].name, "d.epub")) {
            saw_sibling = true; /* 前缀相同但不同目录，不应出现 */
        }
    }
    INK_CHECK(saw_book);
    INK_CHECK(saw_sub);
    INK_CHECK(!saw_grandchild);
    INK_CHECK(!saw_sibling);

    /* 空目录必须返回 OK + 0 条；不存在的目录返回 NOT_FOUND —— 两者不能混。 */
    INK_CHECK_EQ(ink_fs_mkdir("user/empty"), INK_OK);
    INK_CHECK_EQ(ink_fs_list_dir("user/empty", items, 8u, &n), INK_OK);
    INK_CHECK_EQ(n, 0);
    INK_CHECK_EQ(ink_fs_list_dir("user/nope", items, 8u, &n), INK_ERR_NOT_FOUND);

    /* cap 不足要报错，不能静默截断 —— 否则书架会「少几本书」而用户不知道。 */
    INK_CHECK_EQ(ink_fs_list_dir("user/books", items, 2u, &n), INK_ERR_OVERFLOW);
    INK_CHECK_EQ(ink_fs_list_dir(NULL, items, 8u, &n), INK_ERR_ARG);
    INK_TEST_END();
}

