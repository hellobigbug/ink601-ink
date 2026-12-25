/* test_app.c —— 应用层单元测试：计算器 / 日历 / 书架 / 阅读器 / 应用表 / 启动冒烟
 *
 * 覆盖 ADR-12（静态应用表与场景栈）、docs/04（书架与阅读器）、docs/07（小应用规格），
 * 以及 main.c 的启动编排能否真的跑完一个最小循环。
 */
#include "test_framework.h"
#include "ink601/app/ink_app.h"
#include "ink601/app/ink_app_library.h"
#include "ink601/app/ink_app_reader.h"
#include "ink601/app/ink_app_small.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_sec.h"

/* main.c 的编排入口（未进头文件，见 README「已知限制」）。 */
int ink_main(void);

/* ---- 计算器 ---- */

void ink_test_run_calc(void)
{
    int64_t v = 0;
    char buf[32];
    char deep[128];
    uint8_t i;

    INK_TEST_BEGIN("calc: 优先级 / 括号 / 小数 / 一元负号");
    INK_CHECK_EQ(ink_calc_eval("1+2*3", &v), INK_OK);
    INK_CHECK_EQ(v, 7000000);
    INK_CHECK_EQ(ink_calc_eval("(1+2)*3", &v), INK_OK);
    INK_CHECK_EQ(v, 9000000);
    INK_CHECK_EQ(ink_calc_eval("10/4", &v), INK_OK);
    INK_CHECK_EQ(v, 2500000);
    INK_CHECK_EQ(ink_calc_eval("2+3*4-6/2", &v), INK_OK);
    INK_CHECK_EQ(v, 11000000);
    INK_CHECK_EQ(ink_calc_eval("0.1+0.2", &v), INK_OK);
    INK_CHECK_EQ(v, 300000);
    INK_CHECK_EQ(ink_calc_eval("10%3", &v), INK_OK);
    INK_CHECK_EQ(v, 1000000);
    INK_CHECK_EQ(ink_calc_eval("-2*3", &v), INK_OK);
    INK_CHECK_EQ(v, -6000000);
    INK_CHECK_EQ(ink_calc_eval("1--2", &v), INK_OK);
    INK_CHECK_EQ(v, 3000000);
    INK_CHECK_EQ(ink_calc_eval("-(2+3)", &v), INK_OK);
    INK_CHECK_EQ(v, -5000000);
    INK_CHECK_EQ(ink_calc_eval(" 1 + 2 ", &v), INK_OK);
    INK_CHECK_EQ(v, 3000000);
    /* 第 7 位小数截断：显示精度就是 6 位。 */
    INK_CHECK_EQ(ink_calc_eval("1.2345678", &v), INK_OK);
    INK_CHECK_EQ(v, 1234567);
    INK_TEST_END();

    INK_TEST_BEGIN("calc: 错误分支（除零 / 括号不匹配 / 语法 / 溢出 / 栈深）");
    INK_CHECK_EQ(ink_calc_eval("1/0", &v), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_calc_eval("1%0", &v), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_calc_eval("(1+2", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("1+2)", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("1+", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("1 2", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("()", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("1+*2", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval("abc", &v), INK_ERR_FORMAT);
    INK_CHECK_EQ(ink_calc_eval(NULL, &v), INK_ERR_ARG);
    INK_CHECK_EQ(ink_calc_eval("99999999999999999999", &v), INK_ERR_OVERFLOW);
    /* 40 层括号必须被显式栈拒绝，而不是把 GUI 线程的栈打穿。 */
    for (i = 0; i < 40u; ++i) {
        deep[i] = '(';
        deep[79u - i] = ')';
    }
    deep[40] = '1';
    deep[80] = '\0';
    INK_CHECK_EQ(ink_calc_eval(deep, &v), INK_ERR_OVERFLOW);
    INK_TEST_END();

    INK_TEST_BEGIN("calc: 定点格式化");
    INK_CHECK_EQ(ink_calc_format(7000000, buf, sizeof(buf)), INK_OK);
    INK_CHECK(ink_str_eq(buf, "7"));
    INK_CHECK_EQ(ink_calc_format(2500000, buf, sizeof(buf)), INK_OK);
    INK_CHECK(ink_str_eq(buf, "2.5"));
    INK_CHECK_EQ(ink_calc_format(-1500000, buf, sizeof(buf)), INK_OK);
    INK_CHECK(ink_str_eq(buf, "-1.5"));
    INK_CHECK_EQ(ink_calc_format(0, buf, sizeof(buf)), INK_OK);
    INK_CHECK(ink_str_eq(buf, "0"));
    INK_CHECK_EQ(ink_calc_format(100000, buf, sizeof(buf)), INK_OK);
    INK_CHECK(ink_str_eq(buf, "0.1"));
    INK_CHECK_EQ(ink_calc_format(1234567, buf, sizeof(buf)), INK_OK);
    INK_CHECK(ink_str_eq(buf, "1.234567"));
    INK_CHECK_EQ(ink_calc_format(7000000, buf, 2u), INK_ERR_OVERFLOW);
    INK_TEST_END();
}

/* ---- 日历 ---- */

void ink_test_run_calendar(void)
{
    INK_TEST_BEGIN("calendar: 闰年与月天数");
    INK_CHECK(ink_cal_is_leap(2024u));
    INK_CHECK(!ink_cal_is_leap(2100u));
    INK_CHECK(ink_cal_is_leap(2000u));
    INK_CHECK(!ink_cal_is_leap(2023u));
    INK_CHECK_EQ(ink_cal_days_in_month(2024u, 2u), 29);
    INK_CHECK_EQ(ink_cal_days_in_month(2100u, 2u), 28);
    INK_CHECK_EQ(ink_cal_days_in_month(2023u, 2u), 28);
    INK_CHECK_EQ(ink_cal_days_in_month(2023u, 1u), 31);
    INK_CHECK_EQ(ink_cal_days_in_month(2023u, 4u), 30);
    INK_CHECK_EQ(ink_cal_days_in_month(2023u, 12u), 31);
    INK_CHECK_EQ(ink_cal_days_in_month(2023u, 0u), 0);
    INK_CHECK_EQ(ink_cal_days_in_month(2023u, 13u), 0);
    INK_TEST_END();

    INK_TEST_BEGIN("calendar: 星期（Zeller，0 = 周日）");
    INK_CHECK_EQ(ink_cal_weekday(2024u, 1u, 1u), 1); /* 周一 */
    INK_CHECK_EQ(ink_cal_weekday(2000u, 1u, 1u), 6); /* 周六 */
    INK_CHECK_EQ(ink_cal_weekday(1970u, 1u, 1u), 4); /* 周四 */
    INK_CHECK_EQ(ink_cal_weekday(2023u, 1u, 1u), 0); /* 周日 */
    INK_CHECK_EQ(ink_cal_weekday(2026u, 12u, 8u), 2); /* 周二 */
    INK_CHECK_EQ(ink_cal_weekday(2023u, 0u, 1u), 0xFF);
    INK_CHECK_EQ(ink_cal_weekday(2023u, 1u, 32u), 0xFF);
    INK_TEST_END();
}

/* ---- 书架 ---- */

static void lib_seed(ink_library_t *lib)
{
    ink_book_t b;
    static const char *const k_path[4] = {"user/books/a.txt", "user/books/b.txt", "user/books/c.txt",
                                          "user/books/d.txt"};
    static const char *const k_title[4] = {"Gamma", "Alpha", "Delta", "Beta"};
    static const char *const k_author[4] = {"Bob", "ann", "Ann", "bob"};
    static const uint32_t k_mtime[4] = {100u, 400u, 200u, 300u};
    static const uint32_t k_size[4] = {4000u, 1000u, 3000u, 2000u};
    static const uint16_t k_pct[4] = {0u, 500u, 1000u, 250u};
    uint8_t i;

    ink_lib_init(lib);
    for (i = 0; i < 4u; ++i) {
        ink_mem_set(&b, 0, sizeof(b));
        (void)ink_str_copy(b.path, sizeof(b.path), k_path[i]);
        (void)ink_str_copy(b.title, sizeof(b.title), k_title[i]);
        (void)ink_str_copy(b.author, sizeof(b.author), k_author[i]);
        b.mtime = k_mtime[i];
        b.size = k_size[i];
        b.percent_x10 = k_pct[i];
        b.has_cover = (i == 1u);
        (void)ink_lib_add(lib, &b);
    }
}

void ink_test_run_library(void)
{
    static ink_library_t lib;
    static ink_book_t out[INK_LIB_MAX_BOOKS];
    ink_book_t b;
    char path[INK_FS_PATH_MAX];
    ink_rect_t cell;
    uint16_t n;

    INK_TEST_BEGIN("library: 入库 / 重复 / 排序");
    lib_seed(&lib);
    INK_CHECK_EQ(lib.count, 4);
    ink_mem_set(&b, 0, sizeof(b));
    (void)ink_str_copy(b.path, sizeof(b.path), "user/books/a.txt");
    INK_CHECK_EQ(ink_lib_add(&lib, &b), INK_ERR_EXISTS);
    ink_lib_sort(&lib, INK_LIB_SORT_TITLE);
    INK_CHECK(ink_str_eq(lib.books[0].title, "Alpha"));
    INK_CHECK(ink_str_eq(lib.books[3].title, "Gamma"));
    ink_lib_sort(&lib, INK_LIB_SORT_RECENT);
    INK_CHECK_EQ(lib.books[0].mtime, 400);
    INK_CHECK_EQ(lib.books[3].mtime, 100);
    ink_lib_sort(&lib, INK_LIB_SORT_PROGRESS);
    INK_CHECK_EQ(lib.books[0].percent_x10, 1000);
    INK_CHECK_EQ(lib.books[3].percent_x10, 0);
    ink_lib_sort(&lib, INK_LIB_SORT_SIZE);
    INK_CHECK_EQ(lib.books[0].size, 4000);
    INK_CHECK_EQ(lib.books[3].size, 1000);
    INK_TEST_END();

    INK_TEST_BEGIN("library: 筛选与搜索");
    lib_seed(&lib);
    n = ink_lib_filter(&lib, INK_LIB_FILTER_ALL, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 4);
    n = ink_lib_filter(&lib, INK_LIB_FILTER_READING, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 2); /* 500 与 250 */
    n = ink_lib_filter(&lib, INK_LIB_FILTER_UNREAD, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 1);
    INK_CHECK(ink_str_eq(out[0].title, "Gamma"));
    n = ink_lib_filter(&lib, INK_LIB_FILTER_FINISHED, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 1);
    INK_CHECK(ink_str_eq(out[0].title, "Delta"));
    n = ink_lib_filter(&lib, INK_LIB_FILTER_TRASH, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 0);
    /* ASCII 大小写不敏感；作者 bob / Bob 都要命中。 */
    n = ink_lib_search(&lib, "BOB", out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 2);
    n = ink_lib_search(&lib, "lph", out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 1);
    INK_CHECK(ink_str_eq(out[0].title, "Alpha"));
    n = ink_lib_search(&lib, "zzz", out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 0);
    INK_TEST_END();

    INK_TEST_BEGIN("library: 回收站往返（两步删除）");
    lib_seed(&lib);
    INK_CHECK_EQ(ink_lib_purge(&lib, 0u), INK_ERR_STATE); /* 没进回收站不许真删 */
    INK_CHECK_EQ(ink_lib_trash(&lib, 0u), INK_OK);
    n = ink_lib_filter(&lib, INK_LIB_FILTER_TRASH, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 1);
    n = ink_lib_filter(&lib, INK_LIB_FILTER_ALL, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 3);
    INK_CHECK_EQ(ink_lib_restore(&lib, 0u), INK_OK);
    n = ink_lib_filter(&lib, INK_LIB_FILTER_TRASH, out, (uint16_t)INK_ARRAY_SIZE(out));
    INK_CHECK_EQ(n, 0);
    INK_CHECK_EQ(ink_lib_trash(&lib, 1u), INK_OK);
    INK_CHECK_EQ(ink_lib_purge(&lib, 1u), INK_OK);
    INK_CHECK_EQ(lib.count, 3);
    INK_CHECK_EQ(ink_lib_trash(&lib, 99u), INK_ERR_RANGE);
    INK_CHECK_EQ(ink_lib_purge(&lib, 99u), INK_ERR_RANGE);
    INK_TEST_END();

    INK_TEST_BEGIN("library: 封面路径与网格单元");
    INK_CHECK_EQ(ink_lib_cover_path("user/books/a.txt", path, sizeof(path)), INK_OK);
    INK_CHECK(ink_str_starts_with(path, "user/covers/"));
    INK_CHECK(ink_str_len(path) == (ink_str_len("user/covers/") + 13u)); /* 8 hex + ".inkc" */
    INK_CHECK_EQ(ink_lib_cover_path("user/../etc/passwd", path, sizeof(path)), INK_ERR_PATH);
    INK_CHECK_EQ(ink_lib_cover_path("user/books/a.txt", path, 8u), INK_ERR_OVERFLOW);
    cell = ink_lib_grid_cell(32, 96, 216, 300, 0u, 3u);
    INK_CHECK_EQ(cell.x, 32);
    INK_CHECK_EQ(cell.y, 96);
    cell = ink_lib_grid_cell(32, 96, 216, 300, 4u, 3u); /* 第 2 行第 2 列 */
    INK_CHECK_EQ(cell.x, 248);
    INK_CHECK_EQ(cell.y, 396);
    cell = ink_lib_grid_cell(32, 96, 216, 300, 5u, 3u); /* 第 2 行第 3 列 */
    INK_CHECK_EQ(cell.x, 464);
    INK_CHECK_EQ(cell.y, 396);
    cell = ink_lib_grid_cell(32, 96, 216, 300, 1u, 0u); /* cols=0 不能除零，按 1 列排 */
    INK_CHECK_EQ(cell.x, 32);
    INK_CHECK_EQ(cell.y, 396);
    INK_TEST_END();
}

/* ---- 阅读器 ---- */

void ink_test_run_reader(void)
{
    static ink_reader_t r;
    ink_reader_settings_t set;
    ink_layout_style_t st;

    INK_TEST_BEGIN("reader: 三区点击判定（左 1/4 / 中间 / 右 1/4）");
    INK_CHECK_EQ(ink_reader_tap_action(0, 500, 758, 1024), INK_READER_ACT_PREV_PAGE);
    INK_CHECK_EQ(ink_reader_tap_action(188, 500, 758, 1024), INK_READER_ACT_PREV_PAGE);
    INK_CHECK_EQ(ink_reader_tap_action(189, 500, 758, 1024), INK_READER_ACT_MENU);
    INK_CHECK_EQ(ink_reader_tap_action(568, 500, 758, 1024), INK_READER_ACT_MENU);
    INK_CHECK_EQ(ink_reader_tap_action(569, 500, 758, 1024), INK_READER_ACT_NEXT_PAGE);
    INK_CHECK_EQ(ink_reader_tap_action(757, 500, 758, 1024), INK_READER_ACT_NEXT_PAGE);
    INK_CHECK_EQ(ink_reader_tap_action(-1, 500, 758, 1024), INK_READER_ACT_NONE);
    INK_CHECK_EQ(ink_reader_tap_action(100, 1024, 758, 1024), INK_READER_ACT_NONE);
    INK_CHECK_EQ(ink_reader_tap_action(100, 100, 0, 1024), INK_READER_ACT_NONE);
    INK_TEST_END();

    INK_TEST_BEGIN("reader: 字号 8..128 钳位（不吸附档位）与行距钳位");
    INK_CHECK_EQ(ink_reader_clamp_font_size(0u), INK_FONT_SIZE_MIN);
    INK_CHECK_EQ(ink_reader_clamp_font_size(7u), 8);
    INK_CHECK_EQ(ink_reader_clamp_font_size(8u), 8);
    INK_CHECK_EQ(ink_reader_clamp_font_size(25u), 25);
    INK_CHECK_EQ(ink_reader_clamp_font_size(128u), 128);
    INK_CHECK_EQ(ink_reader_clamp_font_size(200u), 128);
    INK_CHECK_EQ(ink_reader_clamp_line_height(0u, 24u), 36); /* 1.5 倍默认 */
    INK_CHECK_EQ(ink_reader_clamp_line_height(10u, 24u), 24);
    INK_CHECK_EQ(ink_reader_clamp_line_height(60u, 24u), 48);
    INK_CHECK_EQ(ink_reader_clamp_line_height(30u, 24u), 30);
    INK_CHECK_EQ(ink_reader_clamp_line_height(0u, 0u), 12);
    INK_TEST_END();

    INK_TEST_BEGIN("reader: 翻页边界 + 进度双锚点");
    ink_mem_set(&r, 0, sizeof(r));
    ink_meta_init(&r.meta);
    r.set.font_size = 24u;
    r.set.line_height = 36u;
    r.set.margin_x = 32u;
    r.set.margin_y = 32u;
    r.set.justify = true;
    r.set.kinsoku = true;
    r.page_count = 10u;
    r.page = 0u;
    INK_CHECK(!ink_reader_prev_page(&r));
    INK_CHECK(ink_reader_next_page(&r));
    INK_CHECK_EQ(r.page, 1);
    INK_CHECK(r.meta.has_progress);
    INK_CHECK_EQ(r.meta.progress.page, 1);
    INK_CHECK_EQ(r.meta.progress.anchor_line, 26); /* 1 页 × 26 行/页 */
    INK_CHECK_EQ(r.meta.progress.anchor_col, 0);
    INK_CHECK_EQ(r.meta.progress.percent_x10, 111);
    INK_CHECK(ink_reader_prev_page(&r));
    INK_CHECK_EQ(r.page, 0);
    r.page = 9u;
    INK_CHECK(!ink_reader_next_page(&r)); /* 已在末页 */
    r.page_count = 0u;
    INK_CHECK(!ink_reader_next_page(&r)); /* 页表作废，待重排 */
    INK_CHECK(!ink_reader_next_page(NULL));
    INK_CHECK(!ink_reader_prev_page(NULL));
    INK_TEST_END();

    INK_TEST_BEGIN("reader: 书签切换");
    ink_mem_set(&r, 0, sizeof(r));
    ink_meta_init(&r.meta);
    r.page_count = 100u;
    r.page = 5u;
    INK_CHECK(!r.bookmarked);
    INK_CHECK(ink_reader_toggle_bookmark(&r, 1234u));
    INK_CHECK(r.bookmarked);
    INK_CHECK_EQ(r.meta.bm_count, 1);
    INK_CHECK_EQ(r.meta.bm[0].page, 5);
    INK_CHECK_EQ(r.meta.bm[0].timestamp, 1234);
    INK_CHECK(ink_reader_toggle_bookmark(&r, 5678u)); /* 再点一次 = 删除 */
    INK_CHECK(!r.bookmarked);
    INK_CHECK_EQ(r.meta.bm_count, 0);
    INK_CHECK(!ink_reader_toggle_bookmark(NULL, 0u));
    INK_TEST_END();

    INK_TEST_BEGIN("reader: 自动翻页累计与设置 → 排版样式");
    ink_mem_set(&r, 0, sizeof(r));
    ink_meta_init(&r.meta);
    r.set.auto_page_ms = 0u;
    INK_CHECK(!ink_reader_auto_page_due(&r, 100000u));
    r.set.auto_page_ms = 1000u;
    INK_CHECK(!ink_reader_auto_page_due(&r, 500u));
    INK_CHECK(ink_reader_auto_page_due(&r, 500u));
    INK_CHECK_EQ(r.auto_accum_ms, 0);
    INK_CHECK(!ink_reader_auto_page_due(&r, 999u));
    INK_CHECK(ink_reader_auto_page_due(&r, 1u));

    ink_mem_set(&set, 0, sizeof(set));
    set.font_size = 24u;
    set.line_height = 36u;
    set.margin_x = 30u; /* 吸附到 32 */
    set.margin_y = 44u; /* 吸附到 40 */
    set.justify = false;
    set.kinsoku = true;
    ink_reader_build_style(&set, 758, 1024, &st);
    INK_CHECK_EQ(st.viewport_w, 758);
    INK_CHECK_EQ(st.viewport_h, 1024);
    INK_CHECK_EQ(st.margin_x, 32);
    INK_CHECK_EQ(st.margin_y, 40);
    INK_CHECK_EQ(st.justify, 0);
    INK_CHECK_EQ(st.kinsoku, 1);
    INK_CHECK_EQ(st.tolerance_px, INK_KINSOKU_TOLERANCE_PX);
    set.line_height = 0u;
    ink_reader_build_style(&set, 758, 1024, &st);
    INK_CHECK_EQ(st.line_height, 36);
    INK_TEST_END();
}

/* ---- 应用表与场景栈 ---- */

void ink_test_run_app_table(void)
{
    ink_app_ctx_t ctx;
    const ink_app_def_t *d;

    INK_TEST_BEGIN("app: 静态应用表（无动态加载，rss 默认不编入）");
    /* ADR-17 把 home 加为根场景并放在表首：10 → 11。 */
    INK_CHECK_EQ(g_ink_app_table_count, 11);
    d = ink_app_at(0u);
    INK_CHECK(d != NULL);
    if (d != NULL) {
        INK_CHECK(ink_str_eq(d->id, "home")); /* 根场景必须在表首 */
        INK_CHECK((d->flags & INK_APP_FLAG_FULL_REFRESH) != 0u);
    }
    d = ink_app_find("reader");
    INK_CHECK(d != NULL);
    if (d != NULL) {
        INK_CHECK((d->flags & INK_APP_FLAG_FULL_REFRESH) != 0u);
        INK_CHECK(d->create != NULL);
    }
    d = ink_app_find("library");
    INK_CHECK(d != NULL);
    if (d != NULL) {
        INK_CHECK((d->flags & INK_APP_FLAG_FULL_REFRESH) != 0u);
    }
    d = ink_app_find("ota");
    INK_CHECK(d != NULL);
    if (d != NULL) {
        INK_CHECK((d->flags & INK_APP_FLAG_NO_SLEEP) != 0u);
    }
    d = ink_app_find("files");
    INK_CHECK(d != NULL);
    if (d != NULL) {
        INK_CHECK((d->flags & INK_APP_FLAG_NO_SLEEP) != 0u);
    }
    INK_CHECK(ink_app_find("rss") == NULL);
    INK_CHECK(ink_app_find("nope") == NULL);
    INK_CHECK(ink_app_find(NULL) == NULL);
    INK_CHECK(ink_app_at(0u) != NULL);
    INK_CHECK(ink_app_at(g_ink_app_table_count) == NULL);
    INK_TEST_END();

    INK_TEST_BEGIN("app: 启动 / 退出 / 场景栈 6 层上限");
    ink_fs_host_reset();
    (void)ink_fs_mount();
    ink_app_ctx_init(&ctx);
    INK_CHECK_EQ(ink_scene_depth(&ctx.scenes), 0);
    INK_CHECK_EQ(ink_app_launch(&ctx, "library"), INK_OK);
    INK_CHECK_EQ(ink_scene_depth(&ctx.scenes), 1);
    INK_CHECK_EQ(ink_app_launch(&ctx, "reader"), INK_OK);
    INK_CHECK_EQ(ink_app_launch(&ctx, "settings"), INK_OK);
    INK_CHECK_EQ(ink_app_launch(&ctx, "calculator"), INK_OK);
    INK_CHECK_EQ(ink_app_launch(&ctx, "calendar"), INK_OK);
    INK_CHECK_EQ(ink_app_launch(&ctx, "stats"), INK_OK);
    INK_CHECK_EQ(ink_scene_depth(&ctx.scenes), INK_SCENE_STACK_MAX);
    INK_CHECK_EQ(ink_app_launch(&ctx, "viewer"), INK_ERR_OVERFLOW); /* 不做静默丢弃 */
    INK_CHECK_EQ(ink_app_launch(&ctx, "nope"), INK_ERR_NOT_FOUND);
    INK_CHECK_EQ(ink_app_launch(NULL, "library"), INK_ERR_ARG);
    ink_scene_pop_to_root(&ctx.scenes);
    INK_CHECK_EQ(ink_scene_depth(&ctx.scenes), 1);
    /* 栈空后回退到首页：ADR-17 规定首页是根场景（开机 / 返回根场景先到首页）。 */
    ink_app_exit(&ctx);
    ink_app_exit(&ctx);
    INK_CHECK_EQ(ink_scene_depth(&ctx.scenes), 1);
    INK_CHECK(ctx.app != NULL);
    if (ctx.app != NULL) {
        INK_CHECK(ink_str_eq(ctx.app->id, "home"));
    }
    INK_TEST_END();
}

/* ---- 启动冒烟 ---- */

void ink_test_run_boot_smoke(void)
{
    INK_TEST_BEGIN("boot: 启动编排 + 最小冒烟循环（返回 0）");
    /* 整条链：HAL → FS → NVM → 波形 → EPD → 帧缓冲 → 残影表 → 电源 → 场景栈 →
     * 输入队列 → 渲染 → 刷新决策 → 送显。任何一环断了这里都会非 0。 */
    INK_CHECK_EQ(ink_main(), 0);
    INK_CHECK(ink_hal_host_lcdc_send_count() > 0u);
    INK_TEST_END();
}
