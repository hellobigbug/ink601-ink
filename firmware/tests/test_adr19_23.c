/* test_adr19_23.c —— ADR-19 锁屏样式 + ADR-23 目录约定与配置备份的单元测试
 *
 * ADR-19：六种样式、野值吸附、装饰白名单、NVM 往返、
 *         透明书封白底处理（已有 alpha 不动 / 只去边缘连通的白）。
 * ADR-23：user 分区固定目录、设置与阅读记录索引编解码、导出/导入往返、
 *         魔数/版本/CRC 三种失败各自的错误码、绑定密钥必须是密文。
 */
#include "test_framework.h"
#include "ink601/app/ink_app_backup.h"
#include "ink601/app/ink_app_lockscreen.h"
#include "ink601/app/ink_app_settings.h"
#include "ink601/svc/ink_svc_ble.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_meta.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_sec.h"

/* ================= ADR-19 锁屏 ================= */

void ink_test_run_adr19(void)
{
    ink_lockscreen_cfg_t c;
    ink_lockscreen_cfg_t d;
    char path[INK_FS_PATH_MAX];
    uint8_t rgba[8 * 6 * 4];
    uint8_t visited[8 * 6];
    uint32_t stack[8 * 6];
    int16_t x;
    int16_t y;

    INK_TEST_BEGIN("adr19: 六种锁屏样式 + 野值吸附 + 装饰白名单");
    INK_CHECK_EQ(INK_STANDBY_STYLE_COUNT, 6);
    INK_CHECK(ink_standby_style_valid((uint8_t)INK_STANDBY_TICKET));
    INK_CHECK(ink_standby_style_valid((uint8_t)INK_STANDBY_WALLPAPER));
    INK_CHECK(!ink_standby_style_valid(6u));
    INK_CHECK(!ink_standby_style_valid(200u));
    /* 野值回落到票根，而不是钳到末位（否则会被伪装成「用户选了自选壁纸」）。 */
    INK_CHECK_EQ(ink_standby_style_snap(200u), INK_STANDBY_TICKET);
    INK_CHECK_EQ(ink_standby_style_snap(3u), INK_STANDBY_TRANSPARENT_COVER);
    /* 只有票根用齿孔与虚线。 */
    INK_CHECK(ink_standby_uses_ticket_deco(INK_STANDBY_TICKET));
    INK_CHECK(!ink_standby_uses_ticket_deco(INK_STANDBY_HALFTONE));
    INK_CHECK(!ink_standby_uses_ticket_deco(INK_STANDBY_RINGS));
    INK_CHECK(!ink_standby_uses_ticket_deco(INK_STANDBY_COLLAGE));
    INK_CHECK(!ink_standby_uses_ticket_deco(INK_STANDBY_WALLPAPER));
    INK_CHECK(ink_standby_needs_knockout(INK_STANDBY_TRANSPARENT_COVER));
    INK_CHECK(!ink_standby_needs_knockout(INK_STANDBY_TICKET));
    INK_CHECK(ink_str_len(ink_standby_style_name(INK_STANDBY_HALFTONE)) > 0u);
    INK_CHECK(ink_str_len(ink_standby_style_name(INK_STANDBY_STYLE_COUNT)) > 0u);
    INK_TEST_END();

    INK_TEST_BEGIN("adr19: 样式与壁纸存 NVM；壁纸路径走 ADR-23 固定目录");
    ink_lockscreen_default(&c);
    INK_CHECK_EQ(c.style, INK_STANDBY_TICKET);
    INK_CHECK_EQ(c.wallpaper[0], '\0');
    INK_CHECK(ink_lockscreen_wallpaper_ref_is_none(&c.ref));
    INK_CHECK_EQ(ink_lockscreen_wallpaper_path(&c, path, sizeof(path)), INK_ERR_EMPTY);
    c.style = INK_STANDBY_WALLPAPER;
    (void)ink_str_copy(c.wallpaper, sizeof(c.wallpaper), "a.png");
    INK_CHECK_EQ(ink_lockscreen_wallpaper_path(&c, path, sizeof(path)), INK_OK);
    INK_CHECK(ink_str_starts_with(path, INK_DIR_PICTURES));
    INK_CHECK(ink_str_eq(path, "user/pictures/a.png"));
    /* 壁纸名来自 NVM，必须过路径安全检查。 */
    (void)ink_str_copy(c.wallpaper, sizeof(c.wallpaper), "../../etc/passwd");
    INK_CHECK_EQ(ink_lockscreen_wallpaper_path(&c, path, sizeof(path)), INK_ERR_PATH);
    INK_CHECK_EQ(ink_lockscreen_wallpaper_path(NULL, path, sizeof(path)), INK_ERR_ARG);
    INK_CHECK_EQ(ink_lockscreen_wallpaper_path(&c, NULL, 8u), INK_ERR_ARG);

    /* NVM 里存的是「序号 + 文件名 CRC32」（6 B），不是路径：
     * KV 单值上限 32 B，而 "user/pictures/" 前缀自己就占 14 B。 */
    ink_fs_host_reset();
    INK_CHECK_EQ(ink_fs_mkdir("user"), INK_OK);
    INK_CHECK_EQ(ink_fs_mkdir(INK_DIR_PICTURES), INK_OK);
    INK_CHECK_EQ(ink_fs_write_file("user/pictures/z.png", "x", 1u), INK_OK);
    INK_CHECK_EQ(ink_fs_write_file("user/pictures/b.png", "x", 1u), INK_OK);
    ink_nvm_reset();
    ink_lockscreen_default(&c);
    c.style = INK_STANDBY_RINGS;
    (void)ink_str_copy(c.wallpaper, sizeof(c.wallpaper), "b.png");
    INK_CHECK_EQ(ink_lockscreen_save(&c), INK_OK);
    /* 存进 NVM 的值必须正好是 6 B —— 路径字符串已经存不下了。 */
    {
        uint8_t wire[INK_LOCKSCREEN_WALLPAPER_REF_BYTES];
        uint16_t wire_len = 0u;
        INK_CHECK_EQ(ink_nvm_get(INK_KV_STANDBY_WALLPAPER, wire, (uint16_t)sizeof(wire), &wire_len),
                     INK_OK);
        INK_CHECK_EQ(wire_len, INK_LOCKSCREEN_WALLPAPER_REF_BYTES);
        /* 排序后 b.png 在 z.png 前面 → 序号 0。 */
        INK_CHECK_EQ(wire[0], 0);
        INK_CHECK_EQ(wire[1], 0);
    }
    INK_CHECK_EQ(ink_lockscreen_load(&d), INK_OK);
    INK_CHECK_EQ(d.style, INK_STANDBY_RINGS);
    INK_CHECK(ink_str_eq(d.wallpaper, "b.png"));
    INK_CHECK_EQ(d.ref.index, 0);
    /* 目录里删掉一张图之后序号会漂移：CRC 对不上就必须判成「没选壁纸」，
     * 绝不能把 z.png 画到锁屏上。 */
    INK_CHECK_EQ(ink_fs_unlink("user/pictures/b.png"), INK_OK);
    INK_CHECK_EQ(ink_lockscreen_load(&d), INK_OK);
    INK_CHECK_EQ(d.wallpaper[0], '\0');
    INK_CHECK(!ink_lockscreen_wallpaper_ref_is_none(&d.ref)); /* 引用留着，等目录恢复 */
    INK_CHECK_EQ(ink_lockscreen_wallpaper_path(&d, path, sizeof(path)), INK_ERR_NOT_FOUND);
    /* NVM 里的野样式值不能变成「未知样式」。 */
    {
        uint8_t bad = 99u;
        INK_CHECK_EQ(ink_nvm_set(INK_KV_STANDBY_STYLE, &bad, 1u), INK_OK);
        INK_CHECK_EQ(ink_lockscreen_load(&d), INK_OK);
        INK_CHECK_EQ(d.style, INK_STANDBY_TICKET);
    }
    ink_nvm_reset();
    INK_CHECK_EQ(ink_lockscreen_load(&d), INK_ERR_EMPTY);
    INK_CHECK_EQ(ink_lockscreen_save(NULL), INK_ERR_ARG);
    INK_CHECK_EQ(ink_lockscreen_load(NULL), INK_ERR_ARG);
    /* 存一个目录里没有的名字：宁可报错，也不存一个指向别的图的序号。 */
    ink_lockscreen_default(&c);
    (void)ink_str_copy(c.wallpaper, sizeof(c.wallpaper), "nope.png");
    INK_CHECK_EQ(ink_lockscreen_save(&c), INK_ERR_NOT_FOUND);
    INK_TEST_END();

    INK_TEST_BEGIN("adr19: 壁纸引用（序号 + CRC32）的纯函数与漂移防护");
    {
        ink_lockscreen_wallpaper_ref_t ref;
        ink_lockscreen_wallpaper_ref_t back;
        uint8_t wire[8];
        uint16_t wire_len = 0u;
        ink_stat_t items[4];
        uint16_t n = 0u;
        uint16_t idx = 0u;
        char name[INK_LOCKSCREEN_WALLPAPER_MAX];

        /* none 哨兵不是 0：0 是合法的第一张图。 */
        ink_lockscreen_wallpaper_ref_none(&ref);
        INK_CHECK_EQ(ref.index, INK_LOCKSCREEN_WALLPAPER_NONE);
        INK_CHECK(ink_lockscreen_wallpaper_ref_is_none(&ref));
        INK_CHECK(ink_lockscreen_wallpaper_ref_is_none(NULL));
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_encode(&ref, wire, (uint16_t)sizeof(wire),
                                                         &wire_len),
                     INK_OK);
        INK_CHECK_EQ(wire_len, INK_LOCKSCREEN_WALLPAPER_REF_BYTES);
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_decode(wire, wire_len, &back), INK_OK);
        INK_CHECK(ink_lockscreen_wallpaper_ref_is_none(&back));
        /* 长度不是 6 B 一律拒绝：旧版本存的是文件名，猜着解析会把文件名当序号。 */
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_decode(wire, 5u, &back), INK_ERR_RANGE);
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_decode(wire, 7u, &back), INK_ERR_RANGE);
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_decode(NULL, 6u, &back), INK_ERR_ARG);
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_decode(wire, 6u, NULL), INK_ERR_ARG);
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_encode(&ref, wire, 3u, &wire_len), INK_ERR_NOMEM);
        INK_CHECK_EQ(ink_lockscreen_wallpaper_ref_encode(NULL, wire, 8u, &wire_len), INK_ERR_ARG);

        /* 序号按文件名字节序计数：不依赖目录枚举顺序（主机内存表是槽位序，
         * 目标 FatFs 是目录项序，两边必须给出同一个序号）。 */
        ink_mem_set(items, 0, sizeof(items));
        (void)ink_str_copy(items[0].name, sizeof(items[0].name), "c.png");
        (void)ink_str_copy(items[1].name, sizeof(items[1].name), "a.png");
        (void)ink_str_copy(items[2].name, sizeof(items[2].name), "b.png");
        n = 3u;
        ink_lockscreen_sort_entries(items, n);
        INK_CHECK(ink_str_eq(items[0].name, "a.png"));
        INK_CHECK(ink_str_eq(items[1].name, "b.png"));
        INK_CHECK(ink_str_eq(items[2].name, "c.png"));
        INK_CHECK_EQ(ink_lockscreen_index_of_name(items, n, "b.png", &idx), INK_OK);
        INK_CHECK_EQ(idx, 1);
        INK_CHECK_EQ(ink_lockscreen_index_of_name(items, n, "zzz.png", &idx), INK_ERR_NOT_FOUND);
        INK_CHECK_EQ(ink_lockscreen_index_of_name(NULL, n, "a.png", &idx), INK_ERR_ARG);
        /* 按引用取名：CRC 对得上才给名字。 */
        ref.index = 1u;
        ref.name_crc = ink_crc32("b.png", 5u);
        INK_CHECK_EQ(ink_lockscreen_pick_by_ref(items, n, &ref, name, sizeof(name)), INK_OK);
        INK_CHECK(ink_str_eq(name, "b.png"));
        /* 目录变了（b.png 被删，序号 1 现在是 c.png）→ CRC 不符 → 拒。 */
        ref.name_crc = ink_crc32("b.png", 5u);
        items[1].name[0] = 'c';
        INK_CHECK_EQ(ink_lockscreen_pick_by_ref(items, n, &ref, name, sizeof(name)),
                     INK_ERR_NOT_FOUND);
        /* 序号越界（目录变空）也拒。 */
        ref.index = 9u;
        INK_CHECK_EQ(ink_lockscreen_pick_by_ref(items, n, &ref, name, sizeof(name)),
                     INK_ERR_NOT_FOUND);
        /* none 引用解析成 EMPTY，不是 NOT_FOUND：调用方该画默认底。 */
        ink_lockscreen_wallpaper_ref_none(&ref);
        INK_CHECK_EQ(ink_lockscreen_pick_by_ref(items, n, &ref, name, sizeof(name)), INK_ERR_EMPTY);
        INK_CHECK_EQ(ink_lockscreen_pick_by_ref(NULL, n, &ref, name, sizeof(name)), INK_ERR_ARG);
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr19: 透明书封白底 —— 已有 alpha 用原透明度，一个字节都不改");
    for (y = 0; y < 6; ++y) {
        for (x = 0; x < 8; ++x) {
            uint32_t o = (uint32_t)(((int32_t)y * 8 + (int32_t)x) * 4);
            rgba[o + 0u] = 255u;
            rgba[o + 1u] = 255u;
            rgba[o + 2u] = 255u;
            rgba[o + 3u] = (uint8_t)(x * 20); /* 各种半透明 */
        }
    }
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 8, 6, 248u, true, visited, stack), INK_OK);
    for (y = 0; y < 6; ++y) {
        for (x = 0; x < 8; ++x) {
            uint32_t o = (uint32_t)(((int32_t)y * 8 + (int32_t)x) * 4);
            INK_CHECK_EQ(rgba[o + 3u], (uint8_t)(x * 20)); /* 原透明度保持 */
        }
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr19: 透明书封白底 —— 只去掉与画布边缘相连的白，封闭内部的白保留");
    /* 8×6 画布：外圈全白（与边缘连通），中间 2×2 是一个封闭的白色方块，
     * 两者之间隔着一圈黑。 */
    for (y = 0; y < 6; ++y) {
        for (x = 0; x < 8; ++x) {
            uint32_t o = (uint32_t)(((int32_t)y * 8 + (int32_t)x) * 4);
            bool inner_white = (x >= 3) && (x <= 4) && (y >= 2) && (y <= 3);
            bool ring_black = !inner_white && (x >= 2) && (x <= 5) && (y >= 1) && (y <= 4);
            uint8_t g = (inner_white || !ring_black) ? 255u : 0u;
            rgba[o + 0u] = g;
            rgba[o + 1u] = g;
            rgba[o + 2u] = g;
            rgba[o + 3u] = 255u;
        }
    }
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 8, 6, 248u, false, visited, stack), INK_OK);
    /* 外圈（与边缘连通）alpha 归零。 */
    INK_CHECK_EQ(rgba[(0 * 8 + 0) * 4 + 3], 0);
    INK_CHECK_EQ(rgba[(0 * 8 + 7) * 4 + 3], 0);
    INK_CHECK_EQ(rgba[(5 * 8 + 0) * 4 + 3], 0);
    INK_CHECK_EQ(rgba[(5 * 8 + 7) * 4 + 3], 0);
    INK_CHECK_EQ(rgba[(0 * 8 + 3) * 4 + 3], 0);
    /* 封闭的白色方块：alpha 必须还是 255（保留）。 */
    INK_CHECK_EQ(rgba[(2 * 8 + 3) * 4 + 3], 255);
    INK_CHECK_EQ(rgba[(2 * 8 + 4) * 4 + 3], 255);
    INK_CHECK_EQ(rgba[(3 * 8 + 3) * 4 + 3], 255);
    INK_CHECK_EQ(rgba[(3 * 8 + 4) * 4 + 3], 255);
    /* 黑色环不透明，也不该被动。 */
    INK_CHECK_EQ(rgba[(1 * 8 + 2) * 4 + 3], 255);
    INK_CHECK_EQ(rgba[(1 * 8 + 2) * 4 + 0], 0);
    /* 参数校验。 */
    INK_CHECK_EQ(ink_png_knockout_white_edge(NULL, 8, 6, 248u, false, visited, stack),
                 INK_ERR_ARG);
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 0, 6, 248u, false, visited, stack),
                 INK_ERR_ARG);
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 8, -1, 248u, false, visited, stack),
                 INK_ERR_ARG);
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 8, 6, 248u, false, NULL, stack), INK_ERR_ARG);
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 8, 6, 248u, false, visited, NULL),
                 INK_ERR_ARG);
    INK_TEST_END();

    INK_TEST_BEGIN("adr19: 白底判定带阈值 —— 差一点的白不算白底");
    for (y = 0; y < 6; ++y) {
        for (x = 0; x < 8; ++x) {
            uint32_t o = (uint32_t)(((int32_t)y * 8 + (int32_t)x) * 4);
            rgba[o + 0u] = 200u; /* 低于 248 阈值 */
            rgba[o + 1u] = 200u;
            rgba[o + 2u] = 200u;
            rgba[o + 3u] = 255u;
        }
    }
    INK_CHECK_EQ(ink_png_knockout_white_edge(rgba, 8, 6, 248u, false, visited, stack), INK_OK);
    INK_CHECK_EQ(rgba[(0 * 8 + 0) * 4 + 3], 255); /* 一个像素都没去 */
    INK_TEST_END();
}

/* ================= ADR-23 目录约定 + 配置备份 ================= */

void ink_test_run_adr23(void)
{
    static uint8_t buf[INK_BACKUP_MAX_BYTES];
    ink_settings_t set;
    ink_settings_t back;
    ink_backup_index_t idx;
    ink_backup_index_t idx_back;
    uint8_t bond[INK_KV_MAX_VAL];
    static const uint8_t k_plain[8] = {0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u};
    size_t n = 0u;
    size_t bond_len = 0u;
    bool has_bond = false;
    size_t i;
    size_t hits;

    INK_TEST_BEGIN("adr23: user 分区固定目录（约定优于配置）");
    INK_CHECK(ink_str_eq(INK_DIR_BOOKS, "user/books"));
    INK_CHECK(ink_str_eq(INK_DIR_FONTS, "user/fonts"));
    INK_CHECK(ink_str_eq(INK_DIR_PICTURES, "user/pictures"));
    INK_CHECK(ink_str_eq(INK_DIR_BACKUPS, "user/backups"));
    INK_CHECK(ink_str_eq(INK_DIR_OTA, "user/ota"));
    /* ADR-23 的目录表只列了 5 个，但 ADR-14 把封面载体定在 user/covers ——
     * 常量补齐之后，ink_lib_cover_path() 不再需要硬编码字符串。 */
    INK_CHECK(ink_str_eq(INK_DIR_COVERS, "user/covers"));
    INK_CHECK(ink_str_eq(INK_BACKUP_FILE_NAME, "ink601-settings.backup"));
    /* 六个目录都必须过路径安全检查：它们会被直接拼进文件操作。 */
    INK_CHECK(ink_path_is_safe(INK_DIR_BOOKS));
    INK_CHECK(ink_path_is_safe(INK_DIR_FONTS));
    INK_CHECK(ink_path_is_safe(INK_DIR_PICTURES));
    INK_CHECK(ink_path_is_safe(INK_DIR_BACKUPS));
    INK_CHECK(ink_path_is_safe(INK_DIR_OTA));
    INK_CHECK(ink_path_is_safe(INK_DIR_COVERS));
    /* 封面路径必须落在常量上，而不是某处硬编码的 "user/covers"。 */
    {
        char cover[INK_FS_PATH_MAX];
        INK_CHECK_EQ(ink_lib_cover_path("user/books/a.txt", cover, sizeof(cover)), INK_OK);
        INK_CHECK(ink_str_starts_with(cover, INK_DIR_COVERS));
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr23: 设置 / 阅读记录索引编解码往返");
    ink_settings_default(&set);
    set.font_size = 30u;
    set.line_height = 48u;
    set.margin = 40u;
    set.justify = 0u;
    set.night_mode = 1u;
    set.auto_page_ms = 45000u;
    set.language = 1u;
    set.bl.bright = 70u;
    set.bl.ct = 30u;
    set.bl.gamma_tenths = 9u;
    set.bl.cold = 123u;
    set.bl.warm = 45u;
    set.touch_wake = 1u;
    set.pm_light_ms = 5000u;
    set.pm_deep_ms = 60000u;
    set.pm_standby_ms = 300000u;
    INK_CHECK_EQ(ink_backup_settings_encode(&set, buf, sizeof(buf), &n), INK_OK);
    INK_CHECK_EQ(n, 36);
    INK_CHECK_EQ(ink_backup_settings_decode(buf, n, &back), INK_OK);
    INK_CHECK_EQ(back.font_size, 30);
    INK_CHECK_EQ(back.line_height, 48);
    INK_CHECK_EQ(back.margin, 40);
    INK_CHECK_EQ(back.justify, 0);
    INK_CHECK_EQ(back.night_mode, 1);
    INK_CHECK_EQ(back.auto_page_ms, 45000u);
    INK_CHECK_EQ(back.language, 1);
    INK_CHECK_EQ(back.bl.bright, 70);
    INK_CHECK_EQ(back.bl.ct, 30);
    INK_CHECK_EQ(back.bl.gamma_tenths, 9);
    INK_CHECK_EQ(back.bl.cold, 123);
    INK_CHECK_EQ(back.bl.warm, 45);
    INK_CHECK_EQ(back.touch_wake, 1);
    INK_CHECK_EQ(back.pm_light_ms, 5000u);
    INK_CHECK_EQ(back.pm_deep_ms, 60000u);
    INK_CHECK_EQ(back.pm_standby_ms, 300000u);
    INK_CHECK_EQ(ink_backup_settings_encode(&set, buf, 8u, &n), INK_ERR_NOMEM);
    INK_CHECK_EQ(ink_backup_settings_decode(buf, 8u, &back), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_backup_settings_encode(NULL, buf, sizeof(buf), &n), INK_ERR_ARG);
    INK_CHECK_EQ(ink_backup_settings_decode(NULL, 32u, &back), INK_ERR_ARG);

    ink_mem_set(&idx, 0, sizeof(idx));
    idx.count = 2u;
    (void)ink_str_copy(idx.items[0].path, sizeof(idx.items[0].path), "user/books/a.txt");
    idx.items[0].percent_x10 = 250u;
    idx.items[0].mtime = 111u;
    (void)ink_str_copy(idx.items[1].path, sizeof(idx.items[1].path), "user/books/b.epub");
    idx.items[1].percent_x10 = 1000u;
    idx.items[1].mtime = 222u;
    INK_CHECK_EQ(ink_backup_index_encode(&idx, buf, sizeof(buf), &n), INK_OK);
    INK_CHECK_EQ(ink_backup_index_decode(buf, n, &idx_back), INK_OK);
    INK_CHECK_EQ(idx_back.count, 2);
    INK_CHECK(ink_str_eq(idx_back.items[0].path, "user/books/a.txt"));
    INK_CHECK_EQ(idx_back.items[0].percent_x10, 250);
    INK_CHECK_EQ(idx_back.items[0].mtime, 111);
    INK_CHECK(ink_str_eq(idx_back.items[1].path, "user/books/b.epub"));
    INK_CHECK_EQ(idx_back.items[1].percent_x10, 1000);
    /* 长度自洽：越界整体拒绝，绝不「尽力解析」。 */
    INK_CHECK_EQ(ink_backup_index_decode(buf, 2u, &idx_back), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_backup_index_decode(buf, n - 1u, &idx_back), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_backup_index_encode(&idx, buf, 4u, &n), INK_ERR_NOMEM);
    INK_CHECK_EQ(ink_backup_index_encode(NULL, buf, sizeof(buf), &n), INK_ERR_ARG);
    INK_CHECK_EQ(ink_backup_index_decode(NULL, 4u, &idx_back), INK_ERR_ARG);
    INK_TEST_END();

    INK_TEST_BEGIN("adr23: 导出 / 导入往返（魔数 + 版本 + TLV + CRC32）");
    ink_fs_host_reset();
    INK_CHECK_EQ(ink_fs_mount(), INK_OK);
    ink_nvm_reset();
    ink_settings_default(&set);
    set.font_size = 28u;
    set.night_mode = 1u;
    INK_CHECK_EQ(ink_settings_save(&set), INK_OK);
    INK_CHECK_EQ(ink_settings_export("user/backups/ink601-settings.backup"), INK_OK);
    /* 改坏设置再导入：应当被备份里的值覆盖回来。 */
    set.font_size = 99u;
    set.night_mode = 0u;
    INK_CHECK_EQ(ink_settings_save(&set), INK_OK);
    INK_CHECK_EQ(ink_settings_import("user/backups/ink601-settings.backup"), INK_OK);
    INK_CHECK_EQ(ink_settings_load(&back), INK_OK);
    INK_CHECK_EQ(back.font_size, 28);
    INK_CHECK_EQ(back.night_mode, 1);
    /* 路径安全：不安全路径直接拒绝。 */
    INK_CHECK_EQ(ink_settings_export("user/../etc/x"), INK_ERR_PATH);
    INK_CHECK_EQ(ink_settings_import("user/../etc/x"), INK_ERR_PATH);
    INK_CHECK_EQ(ink_settings_export(NULL), INK_ERR_PATH);
    INK_CHECK_EQ(ink_settings_import(NULL), INK_ERR_PATH);
    INK_CHECK_EQ(ink_settings_import("user/backups/nope.backup"), INK_ERR_NOT_FOUND);
    INK_TEST_END();

    INK_TEST_BEGIN("adr23: 导入校验 —— 魔数 / 版本 / CRC 各自返回对应错误码");
    ink_fs_host_reset();
    INK_CHECK_EQ(ink_fs_mount(), INK_OK);
    ink_nvm_reset();
    /* 先落一份设置：否则 NVM 为空，导入失败后「设置没被动过」无从断言。 */
    ink_settings_default(&set);
    set.font_size = 26u;
    INK_CHECK_EQ(ink_settings_save(&set), INK_OK);
    INK_CHECK_EQ(ink_settings_export("user/backups/ok.backup"), INK_OK);
    INK_CHECK_EQ(ink_fs_read_file("user/backups/ok.backup", buf, sizeof(buf), &n), INK_OK);
    INK_CHECK(n > INK_NVM_HEADER_BYTES);
    /* 魔数不对 → INK_ERR_FORMAT。 */
    buf[0] = 'X';
    INK_CHECK_EQ(ink_backup_parse(buf, n, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_ERR_FORMAT);
    /* 版本不对 → INK_ERR_VERSION。 */
    INK_CHECK_EQ(ink_fs_read_file("user/backups/ok.backup", buf, sizeof(buf), &n), INK_OK);
    buf[4] = 0x7Fu;
    INK_CHECK_EQ(ink_backup_parse(buf, n, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_ERR_VERSION);
    /* CRC 不对 → INK_ERR_CRC。 */
    INK_CHECK_EQ(ink_fs_read_file("user/backups/ok.backup", buf, sizeof(buf), &n), INK_OK);
    buf[n - 1u] = (uint8_t)(buf[n - 1u] ^ 0xFFu);
    INK_CHECK_EQ(ink_backup_parse(buf, n, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_ERR_CRC);
    /* 坏备份不该覆盖好设置：把坏文件写回磁盘再导入，NVM 必须原样。 */
    INK_CHECK_EQ(ink_fs_write_file("user/backups/bad.backup", buf, n), INK_OK);
    {
        ink_settings_t before;
        INK_CHECK_EQ(ink_settings_load(&before), INK_OK);
        INK_CHECK_EQ(ink_settings_import("user/backups/bad.backup"), INK_ERR_CRC);
        INK_CHECK_EQ(ink_settings_load(&back), INK_OK);
        INK_CHECK_EQ(back.font_size, before.font_size);
    }
    /* 截断到连头部都不够 → FORMAT。 */
    INK_CHECK_EQ(ink_backup_parse(buf, 4u, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_backup_parse(NULL, 32u, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_ERR_ARG);
    INK_TEST_END();

    INK_TEST_BEGIN("adr23: 备份不含书签与笔记 —— 导出不写这两段，导入见到就整份拒绝");
    /* 边界算式：64 本 × 64 书签 × 60 B = 245 KB > INK_FS_MAX_FILE_BYTES(64 KB)。
     * 真要备份只能砍成「一半书签」，而「一半书签」比没有书签更糟。 */
    INK_CHECK(((uint32_t)INK_LIB_MAX_BOOKS * (uint32_t)INK_META_MAX_BOOKMARKS * 60u) >
              INK_FS_MAX_FILE_BYTES);
    INK_CHECK(ink_backup_tlv_forbidden(INK_BACKUP_TLV_BOOKMARK));
    INK_CHECK(ink_backup_tlv_forbidden(INK_BACKUP_TLV_NOTE));
    INK_CHECK(!ink_backup_tlv_forbidden(INK_BACKUP_TLV_SETTINGS));
    INK_CHECK(!ink_backup_tlv_forbidden(INK_BACKUP_TLV_READ_INDEX));
    INK_CHECK(!ink_backup_tlv_forbidden(INK_BACKUP_TLV_BLE_BOND));

    /* 导出容器里只可能出现 设置 / 索引 / 绑定密钥 三段。 */
    ink_fs_host_reset();
    INK_CHECK_EQ(ink_fs_mount(), INK_OK);
    ink_nvm_reset();
    ink_settings_default(&set);
    set.font_size = 22u;
    INK_CHECK_EQ(ink_settings_save(&set), INK_OK);
    INK_CHECK_EQ(ink_settings_export("user/backups/nobm.backup"), INK_OK);
    INK_CHECK_EQ(ink_fs_read_file("user/backups/nobm.backup", buf, sizeof(buf), &n), INK_OK);
    {
        ink_tlv_t items[8];
        uint16_t cnt = 0u;
        uint16_t k;
        uint16_t forbidden = 0u;
        INK_CHECK_EQ(ink_nvm_tlv_parse(buf, n, items, 8u, &cnt), INK_OK);
        INK_CHECK(cnt > 0u);
        for (k = 0u; k < cnt; ++k) {
            if (ink_backup_tlv_forbidden(items[k].type)) {
                ++forbidden;
            }
        }
        INK_CHECK_EQ(forbidden, 0);
        INK_CHECK(ink_nvm_tlv_find(items, cnt, INK_BACKUP_TLV_SETTINGS) != NULL);
        INK_CHECK(ink_nvm_tlv_find(items, cnt, INK_BACKUP_TLV_BOOKMARK) == NULL);
        INK_CHECK(ink_nvm_tlv_find(items, cnt, INK_BACKUP_TLV_NOTE) == NULL);
    }
    INK_CHECK_EQ(ink_backup_parse(buf, n, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_OK);

    /* 手工造一份带书签段的容器：导入必须整份拒绝（INK_ERR_DENIED），
     * 而不是「忽略这一段继续导入」——后者会让人以为书签被恢复了。 */
    {
        uint8_t set_wire[40];
        uint8_t bm_wire[8];
        ink_tlv_t items[2];
        size_t set_len = 0u;
        size_t total = 0u;
        static uint8_t forged[512];

        ink_mem_set(bm_wire, 0x5Au, sizeof(bm_wire));
        INK_CHECK_EQ(ink_backup_settings_encode(&set, set_wire, sizeof(set_wire), &set_len), INK_OK);
        items[0].type = INK_BACKUP_TLV_SETTINGS;
        items[0].len = (uint16_t)set_len;
        items[0].val = set_wire;
        items[1].type = INK_BACKUP_TLV_BOOKMARK;
        items[1].len = (uint16_t)sizeof(bm_wire);
        items[1].val = bm_wire;
        INK_CHECK_EQ(ink_nvm_tlv_build(items, 2u, forged, sizeof(forged), &total), INK_OK);
        INK_CHECK_EQ(ink_backup_parse(forged, total, &back, &idx_back, &has_bond, bond,
                                      sizeof(bond), &bond_len),
                     INK_ERR_DENIED);
        /* 落到文件再走一遍导入路径：NVM 里的好设置不能被这份容器覆盖。 */
        INK_CHECK_EQ(ink_fs_write_file("user/backups/forged.backup", forged, total), INK_OK);
        {
            ink_settings_t before;
            INK_CHECK_EQ(ink_settings_load(&before), INK_OK);
            INK_CHECK_EQ(ink_settings_import("user/backups/forged.backup"), INK_ERR_DENIED);
            INK_CHECK_EQ(ink_settings_load(&back), INK_OK);
            INK_CHECK_EQ(back.font_size, before.font_size);
        }
        /* 笔记段同理。 */
        items[1].type = INK_BACKUP_TLV_NOTE;
        INK_CHECK_EQ(ink_nvm_tlv_build(items, 2u, forged, sizeof(forged), &total), INK_OK);
        INK_CHECK_EQ(ink_backup_parse(forged, total, &back, &idx_back, &has_bond, bond,
                                      sizeof(bond), &bond_len),
                     INK_ERR_DENIED);
    }
    INK_TEST_END();

    INK_TEST_BEGIN("adr23: 备份里的蓝牙绑定密钥是密文，绝不出现明文");
    ink_fs_host_reset();
    INK_CHECK_EQ(ink_fs_mount(), INK_OK);
    ink_nvm_reset();
    /* 先让 BLE 模块把明文密钥加密落进 NVM（走 svc_ble 的既有能力）。 */
    INK_CHECK_EQ(ink_ble_init(), INK_OK);
    INK_CHECK_EQ(ink_ble_store_bond_key(k_plain, sizeof(k_plain)), INK_OK);
    INK_CHECK_EQ(ink_settings_export("user/backups/bond.backup"), INK_OK);
    INK_CHECK_EQ(ink_fs_read_file("user/backups/bond.backup", buf, sizeof(buf), &n), INK_OK);
    INK_CHECK(n > INK_NVM_HEADER_BYTES);
    /* 明文 8 字节序列在备份里出现次数必须是 0。 */
    hits = 0u;
    for (i = 0u; (i + sizeof(k_plain)) <= n; ++i) {
        if (ink_mem_cmp(buf + i, k_plain, sizeof(k_plain)) == 0) {
            ++hits;
        }
    }
    INK_CHECK_EQ(hits, 0);
    /* 备份里确实带了绑定段（密文），不是「压根没存」。 */
    INK_CHECK_EQ(ink_backup_parse(buf, n, &back, &idx_back, &has_bond, bond, sizeof(bond),
                                  &bond_len),
                 INK_OK);
    INK_CHECK(has_bond);
    INK_CHECK(bond_len > 4u); /* nonce(4) + 密文 */
    /* 导入后仍能解回明文：证明存的是可用的密文而不是垃圾。 */
    INK_CHECK_EQ(ink_settings_import("user/backups/bond.backup"), INK_OK);
    {
        uint8_t plain[32];
        size_t plen = 0u;
        INK_CHECK_EQ(ink_ble_load_bond_key(plain, sizeof(plain), &plen), INK_OK);
        INK_CHECK_EQ(plen, sizeof(k_plain));
        INK_CHECK_EQ(ink_mem_cmp(plain, k_plain, sizeof(k_plain)), 0);
    }
    INK_TEST_END();
}
