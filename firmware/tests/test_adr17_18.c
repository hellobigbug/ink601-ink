/* test_adr17_18.c —— ADR-17 首页组件桌面 + ADR-18 书架的单元测试
 *
 * ADR-17：默认配置 / 槽位 / 左右交换 / 同族样式循环 / 天气三态 / 底色 /
 *         状态栏签名 / NVM 往返与野值回落。
 * ADR-18：材质主题四档 / 收藏排序靠前 / 来源筛选 / 跨页多选 /
 *         四个清勾选入口 / 批量操作（含二次确认）。
 */
#include "test_framework.h"
#include "ink601/app/ink_app_home.h"
#include "ink601/app/ink_app_library.h"
#include "ink601/svc/ink_svc_nvm.h"

/* ================= ADR-17 首页组件桌面 ================= */

void ink_test_run_adr17(void)
{
    ink_home_config_t c;
    ink_home_config_t d;
    uint8_t raw;

    INK_TEST_BEGIN("adr17: 默认配置 + 槽位设置 + 左右交换");
    ink_home_default(&c);
    INK_CHECK(!c.dual);
    INK_CHECK_EQ(c.slot[INK_HOME_SLOT_LEFT], INK_HOME_W_CLOCK_WIDE);
    INK_CHECK_EQ(c.bg, INK_HOME_BG_WHITE);
    INK_CHECK(!c.swapped);
    INK_CHECK(!ink_home_signature_visible(&c));
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_LEFT, INK_HOME_W_WEATHER_STD), INK_OK);
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_RIGHT, INK_HOME_W_COVER), INK_OK);
    INK_CHECK_EQ(ink_home_set_slot(&c, (ink_home_slot_t)9, INK_HOME_W_COVER), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_LEFT, (ink_home_widget_type_t)99),
                 INK_ERR_RANGE);
    INK_CHECK_EQ(ink_home_set_slot(NULL, INK_HOME_SLOT_LEFT, INK_HOME_W_COVER), INK_ERR_ARG);
    ink_home_swap(&c);
    INK_CHECK_EQ(c.slot[INK_HOME_SLOT_LEFT], INK_HOME_W_COVER);
    INK_CHECK_EQ(c.slot[INK_HOME_SLOT_RIGHT], INK_HOME_W_WEATHER_STD);
    INK_CHECK(c.swapped);
    ink_home_swap(&c);
    INK_CHECK_EQ(c.slot[INK_HOME_SLOT_LEFT], INK_HOME_W_WEATHER_STD);
    INK_CHECK(!c.swapped);
    INK_TEST_END();

    INK_TEST_BEGIN("adr17: 组件样式在同一族内循环（时钟不串到天气）");
    ink_home_default(&c);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_LEFT), INK_HOME_W_CLOCK_DIAL);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_LEFT), INK_HOME_W_CLOCK_DOTS);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_LEFT), INK_HOME_W_CLOCK_LACE);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_LEFT), INK_HOME_W_CLOCK_WIDE); /* 回首档 */
    INK_CHECK(ink_home_is_clock(c.slot[INK_HOME_SLOT_LEFT]));
    INK_CHECK(!ink_home_is_weather(c.slot[INK_HOME_SLOT_LEFT]));
    /* 天气族同理，循环完回到标准。 */
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_RIGHT, INK_HOME_W_WEATHER_STD), INK_OK);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_RIGHT), INK_HOME_W_WEATHER_DOTS);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_RIGHT), INK_HOME_W_WEATHER_WIDE);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_RIGHT), INK_HOME_W_WEATHER_STD);
    /* 封面族只有一个样式：循环后不变。 */
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_RIGHT, INK_HOME_W_COVER), INK_OK);
    INK_CHECK_EQ(ink_home_cycle_style(&c, INK_HOME_SLOT_RIGHT), INK_HOME_W_COVER);
    INK_CHECK(ink_home_is_clock(INK_HOME_W_CLOCK_LACE));
    INK_CHECK(ink_home_is_weather(INK_HOME_W_WEATHER_WIDE));
    INK_CHECK(!ink_home_is_clock(INK_HOME_W_COVER));
    INK_CHECK(!ink_home_is_weather(INK_HOME_W_COVER));
    INK_TEST_END();

    INK_TEST_BEGIN("adr17: 天气组件无 BLE 代理时是「未连接」态，不是空白");
    INK_CHECK_EQ(ink_home_weather_state(false, false, 0u), INK_HOME_WEATHER_NO_AGENT);
    /* 无代理优先于缓存：旧数据已经没有来源保证。 */
    INK_CHECK_EQ(ink_home_weather_state(false, true, 0u), INK_HOME_WEATHER_NO_AGENT);
    INK_CHECK_EQ(ink_home_weather_state(true, false, 0u), INK_HOME_WEATHER_NO_AGENT);
    INK_CHECK_EQ(ink_home_weather_state(true, true, 0u), INK_HOME_WEATHER_OK);
    INK_CHECK_EQ(ink_home_weather_state(true, true, INK_HOME_WEATHER_STALE_S + 1u),
                 INK_HOME_WEATHER_STALE);
    INK_CHECK_EQ(ink_home_weather_state(true, true, INK_HOME_WEATHER_STALE_S),
                 INK_HOME_WEATHER_OK);
    /* 文案绝不能是空串。 */
    INK_CHECK(ink_str_len(ink_home_weather_text(INK_HOME_WEATHER_NO_AGENT)) > 0u);
    INK_CHECK(ink_str_eq(ink_home_weather_text(INK_HOME_WEATHER_NO_AGENT), "未连接"));
    INK_CHECK(ink_str_len(ink_home_weather_text(INK_HOME_WEATHER_STALE)) > 0u);
    INK_CHECK(ink_str_len(ink_home_weather_text(INK_HOME_WEATHER_OK)) > 0u);
    INK_TEST_END();

    INK_TEST_BEGIN("adr17: 底色灰度 + 状态栏签名（留空不显示）+ NVM 往返");
    INK_CHECK_EQ(ink_home_bg_gray(INK_HOME_BG_WHITE), 15);      /* --paper */
    INK_CHECK_EQ(ink_home_bg_gray(INK_HOME_BG_LIGHT_GRAY), 13); /* --surface */
    ink_home_default(&c);
    ink_home_signature_set(&c, "墨芯");
    INK_CHECK(ink_home_signature_visible(&c));
    INK_CHECK(ink_str_eq(c.signature, "墨芯"));
    ink_home_signature_set(&c, NULL);
    INK_CHECK(!ink_home_signature_visible(&c));
    /* 超长签名整条丢弃：截一半的签名比不显示更难看。 */
    ink_home_signature_set(&c, "这是一段肯定超过二十四个字节的状态栏签名文字");
    INK_CHECK(!ink_home_signature_visible(&c));

    ink_nvm_reset();
    ink_home_default(&c);
    c.dual = true;
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_LEFT, INK_HOME_W_CLOCK_LACE), INK_OK);
    INK_CHECK_EQ(ink_home_set_slot(&c, INK_HOME_SLOT_RIGHT, INK_HOME_W_WEATHER_DOTS), INK_OK);
    c.bg = INK_HOME_BG_LIGHT_GRAY;
    ink_home_signature_set(&c, "INK");
    INK_CHECK_EQ(ink_home_save(&c), INK_OK);
    INK_CHECK_EQ(ink_home_load(&d), INK_OK);
    INK_CHECK(d.dual);
    INK_CHECK_EQ(d.slot[INK_HOME_SLOT_LEFT], INK_HOME_W_CLOCK_LACE);
    INK_CHECK_EQ(d.slot[INK_HOME_SLOT_RIGHT], INK_HOME_W_WEATHER_DOTS);
    INK_CHECK_EQ(d.bg, INK_HOME_BG_LIGHT_GRAY);
    INK_CHECK(ink_str_eq(d.signature, "INK"));
    /* NVM 里的野值不能变成「未知组件」。 */
    raw = 200u;
    INK_CHECK_EQ(ink_nvm_set(INK_KV_HOME_SLOT_LEFT, &raw, 1u), INK_OK);
    INK_CHECK_EQ(ink_home_load(&d), INK_OK);
    INK_CHECK_EQ(d.slot[INK_HOME_SLOT_LEFT], INK_HOME_W_CLOCK_WIDE);
    /* 空 NVM = 首次上电，返回 EMPTY 且配置是默认值。 */
    ink_nvm_reset();
    INK_CHECK_EQ(ink_home_load(&d), INK_ERR_EMPTY);
    INK_CHECK(!d.dual);
    INK_CHECK_EQ(ink_home_save(NULL), INK_ERR_ARG);
    INK_CHECK_EQ(ink_home_load(NULL), INK_ERR_ARG);
    INK_TEST_END();
}

/* ================= ADR-18 书架 ================= */

static void adr18_seed(ink_library_t *lib)
{
    ink_book_t b;
    static const char *const k_path[6] = {"user/books/a.txt", "user/books/b.txt",
                                          "user/books/c.txt", "user/books/d.txt",
                                          "user/books/e.txt", "user/books/f.txt"};
    static const char *const k_title[6] = {"Gamma", "Alpha", "Delta", "Beta", "Zeta", "Epsilon"};
    static const uint16_t k_pct[6] = {0u, 500u, 1000u, 250u, 0u, 700u};
    uint8_t i;

    ink_lib_init(lib);
    for (i = 0; i < 6u; ++i) {
        ink_mem_set(&b, 0, sizeof(b));
        (void)ink_str_copy(b.path, sizeof(b.path), k_path[i]);
        (void)ink_str_copy(b.title, sizeof(b.title), k_title[i]);
        b.percent_x10 = k_pct[i];
        b.mtime = (uint32_t)(100u + i);
        b.size = (uint32_t)(1000u + i);
        b.source = (i % 2u == 0u) ? INK_LIB_ORIGIN_SD : INK_LIB_ORIGIN_BUILTIN;
        (void)ink_lib_add(lib, &b);
    }
}

void ink_test_run_adr18(void)
{
    static ink_library_t lib;
    static ink_book_t out[INK_LIB_MAX_BOOKS];
    uint16_t n;
    uint16_t deleted = 0u;

    INK_TEST_BEGIN("adr18: 书架外观四档（9/9/9/4）与材质判定");
    INK_CHECK_EQ(ink_lib_shelf_per_page(INK_LIB_SHELF_LIQUID_GLASS), 9);
    INK_CHECK_EQ(ink_lib_shelf_per_page(INK_LIB_SHELF_ACRYLIC), 9);
    INK_CHECK_EQ(ink_lib_shelf_per_page(INK_LIB_SHELF_DARK_RAIL), 9);
    INK_CHECK_EQ(ink_lib_shelf_per_page(INK_LIB_SHELF_LIST), 4);
    INK_CHECK_EQ(ink_lib_shelf_cols(INK_LIB_SHELF_LIQUID_GLASS), 3);
    INK_CHECK_EQ(ink_lib_shelf_cols(INK_LIB_SHELF_LIST), 1);
    INK_CHECK(ink_lib_shelf_is_material(INK_LIB_SHELF_LIQUID_GLASS));
    INK_CHECK(ink_lib_shelf_is_material(INK_LIB_SHELF_ACRYLIC));
    INK_CHECK(ink_lib_shelf_is_material(INK_LIB_SHELF_DARK_RAIL));
    INK_CHECK(!ink_lib_shelf_is_material(INK_LIB_SHELF_LIST));
    INK_CHECK(ink_str_len(ink_lib_shelf_name(INK_LIB_SHELF_DARK_RAIL)) > 0u);
    INK_CHECK(ink_str_len(ink_lib_shelf_name(INK_LIB_SHELF_STYLE_COUNT)) > 0u);
    INK_TEST_END();

    INK_TEST_BEGIN("adr18: 收藏 = 整本书，排序时永远靠前");
    adr18_seed(&lib);
    lib.books[3].fav = true; /* Beta */
    lib.books[1].fav = true; /* Alpha */
    ink_lib_sort(&lib, INK_LIB_SORT_RECENT);
    INK_CHECK(lib.books[0].fav);
    INK_CHECK(lib.books[1].fav);
    INK_CHECK(!lib.books[2].fav);
    /* 收藏内部仍按当前排序档位：RECENT 下 mtime 大的在前。
     * mtime = 100 + 入库下标，fav 的是下标 1（101）与下标 3（103）。 */
    INK_CHECK_EQ(lib.books[0].mtime, 103);
    INK_CHECK_EQ(lib.books[1].mtime, 101);
    ink_lib_sort(&lib, INK_LIB_SORT_TITLE);
    INK_CHECK(lib.books[0].fav);
    INK_CHECK(ink_str_eq(lib.books[0].title, "Alpha"));
    INK_CHECK(ink_str_eq(lib.books[1].title, "Beta"));
    INK_CHECK(ink_str_eq(lib.books[2].title, "Delta")); /* 非收藏按标题 */
    INK_TEST_END();

    INK_TEST_BEGIN("adr18: 来源筛选（全部 / SD 卡 / 内置）");
    adr18_seed(&lib);
    INK_CHECK_EQ(ink_lib_filter(&lib, INK_LIB_FILTER_ALL, out, (uint16_t)INK_ARRAY_SIZE(out)), 6);
    lib.source = INK_LIB_SOURCE_SD;
    n = ink_lib_filter(&lib, INK_LIB_FILTER_ALL, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 3);
    INK_CHECK(out[0].source == INK_LIB_ORIGIN_SD);
    lib.source = INK_LIB_SOURCE_BUILTIN;
    n = ink_lib_filter(&lib, INK_LIB_FILTER_ALL, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 3);
    INK_CHECK(out[0].source == INK_LIB_ORIGIN_BUILTIN);
    INK_CHECK(ink_lib_source_match(&lib.books[0], INK_LIB_SOURCE_SD));
    INK_CHECK(!ink_lib_source_match(&lib.books[0], INK_LIB_SOURCE_BUILTIN));
    INK_CHECK(ink_lib_source_match(&lib.books[0], INK_LIB_SOURCE_ALL));
    INK_CHECK(!ink_lib_source_match(NULL, INK_LIB_SOURCE_ALL));
    lib.source = INK_LIB_SOURCE_ALL;
    INK_TEST_END();

    INK_TEST_BEGIN("adr18: 两个「全部」名字不同、语义不同（进度轴 vs 来源）");
    /* 进度轴的 INK_LIB_FILTER_ALL 与来源的 INK_LIB_SOURCE_ALL 是两件事：
     * 前者管「读到哪」，后者管「书从哪来」。名字分开之后，
     * 写错一个字符在编译期就报错，而不是运行时把书架筛成另一个集合。 */
    adr18_seed(&lib);
    INK_CHECK_EQ((int)INK_LIB_FILTER_ALL, 0);
    INK_CHECK_EQ((int)INK_LIB_SOURCE_ALL, 0);
    /* 来源筛选的取值与「书的来源」取值刻意错开：
     * 筛选档 0 = 全部，而书的来源 0 = SD 卡 —— 未初始化的 0 不会被误当成「只筛 SD」。 */
    INK_CHECK_EQ((int)INK_LIB_SOURCE_SD, 1);
    INK_CHECK_EQ((int)INK_LIB_ORIGIN_SD, 0);
    INK_CHECK((int)INK_LIB_SOURCE_SD != (int)INK_LIB_ORIGIN_SD);
    INK_CHECK((int)INK_LIB_SOURCE_BUILTIN != (int)INK_LIB_ORIGIN_BUILTIN);
    /* 进度轴筛选不受来源档位影响，来源筛选也不受进度轴影响。 */
    lib.source = INK_LIB_SOURCE_ALL;
    INK_CHECK_EQ(ink_lib_filter(&lib, INK_LIB_FILTER_UNREAD, out, (uint16_t)INK_ARRAY_SIZE(out)), 2);
    lib.source = INK_LIB_SOURCE_SD;
    INK_CHECK_EQ(ink_lib_filter(&lib, INK_LIB_FILTER_UNREAD, out, (uint16_t)INK_ARRAY_SIZE(out)), 2);
    lib.source = INK_LIB_SOURCE_BUILTIN;
    INK_CHECK_EQ(ink_lib_filter(&lib, INK_LIB_FILTER_UNREAD, out, (uint16_t)INK_ARRAY_SIZE(out)), 0);
    /* 默认档位：两个「全部」都必须是「不过滤」。 */
    ink_lib_init(&lib);
    INK_CHECK_EQ((int)lib.filter, (int)INK_LIB_FILTER_ALL);
    INK_CHECK_EQ((int)lib.source, (int)INK_LIB_SOURCE_ALL);
    INK_TEST_END();

    INK_TEST_BEGIN("adr18: 跨页多选（勾选跨页保留，页内区间操作）");
    adr18_seed(&lib);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_select(&lib, 5u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_select(&lib, 99u, true), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_lib_select(NULL, 0u, true), INK_ERR_ARG);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 2);
    /* 翻到第二页：本页全选不动第一页的勾选。 */
    INK_CHECK_EQ(ink_lib_select_all_page(&lib, 2u, 4u), INK_OK);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 4);
    INK_CHECK(lib.books[0].selected);
    INK_CHECK(lib.books[5].selected);
    INK_CHECK_EQ(ink_lib_select_page(&lib, 2u, 4u, false), INK_OK);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 2);
    INK_CHECK_EQ(ink_lib_select_page(&lib, 4u, 2u, true), INK_ERR_RANGE); /* lo > hi */
    INK_CHECK_EQ(ink_lib_select_page(&lib, 0u, 99u, true), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_lib_clear_selection(&lib), INK_OK);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0);
    INK_CHECK_EQ(ink_lib_clear_selection(NULL), INK_ERR_ARG);
    INK_CHECK_EQ(ink_lib_selected_count(NULL), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("adr18: 四个入口都必须清除勾选（重扫 / 来源 / 排序 / 搜索）");
    adr18_seed(&lib);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_select(&lib, 1u, true), INK_OK);
    ink_lib_rescan(&lib);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    ink_lib_set_source(&lib, INK_LIB_SOURCE_SD);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0);
    INK_CHECK_EQ(lib.source, INK_LIB_SOURCE_SD);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    ink_lib_set_sort(&lib, INK_LIB_SORT_RECENT);
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0);
    INK_CHECK_EQ(lib.sort, INK_LIB_SORT_RECENT);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    ink_lib_apply_query(&lib, "Alpha");
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0);
    INK_CHECK(ink_str_eq(lib.query, "Alpha"));
    ink_lib_apply_query(&lib, NULL);
    INK_CHECK_EQ(lib.query[0], '\0');
    ink_lib_rescan(NULL); /* NULL 安全 */
    ink_lib_set_source(NULL, INK_LIB_SOURCE_SD);
    ink_lib_set_sort(NULL, INK_LIB_SORT_TITLE);
    ink_lib_apply_query(NULL, "x");
    INK_TEST_END();

    INK_TEST_BEGIN("adr18: 批量移出书架（不删文件）/ 批量清进度 / 批量删文件需二次确认");
    adr18_seed(&lib);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_select(&lib, 1u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_batch_remove_from_shelf(&lib), 2);
    INK_CHECK(lib.books[0].in_trash);
    INK_CHECK(lib.books[1].in_trash);
    INK_CHECK_EQ(lib.count, 6); /* 移出书架 ≠ 删文件：数组里还在 */
    INK_CHECK_EQ(ink_lib_selected_count(&lib), 0); /* 处理完自动清勾选 */
    adr18_seed(&lib);
    INK_CHECK_EQ(ink_lib_select(&lib, 1u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_batch_clear_progress(&lib), 1);
    INK_CHECK_EQ(lib.books[1].percent_x10, 0);
    /* 未确认：一个文件都不删。 */
    adr18_seed(&lib);
    INK_CHECK_EQ(ink_lib_select(&lib, 0u, true), INK_OK);
    INK_CHECK_EQ(ink_lib_batch_delete_files(&lib, false, &deleted), INK_ERR_DENIED);
    INK_CHECK_EQ(deleted, 0);
    INK_CHECK_EQ(lib.count, 6);
    INK_CHECK_EQ(ink_lib_batch_delete_files(NULL, true, &deleted), INK_ERR_ARG);
    /* 确认后才真删。 */
    INK_CHECK_EQ(ink_lib_batch_delete_files(&lib, true, &deleted), INK_OK);
    INK_CHECK_EQ(deleted, 1);
    INK_CHECK_EQ(lib.count, 5);
    INK_CHECK_EQ(ink_lib_batch_remove_from_shelf(NULL), 0);
    INK_CHECK_EQ(ink_lib_batch_clear_progress(NULL), 0);
    INK_TEST_END();
}
