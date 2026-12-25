/* app_library.c —— 书架（docs/04）
 *
 * 排序 / 筛选 / 搜索 / 网格布局全部是纯函数，可以完整单测；
 * 只有「回收站真删」会动文件系统，而且要经过 svc_sec 的路径安全检查。
 *
 * 关于回收站：删除只打标记（in_trash），真删要先进回收站再 purge。
 * 墨水屏上误删一本书的代价是「重新导入 + 丢失排版缓存」，两步确认比一个确认框便宜。
 */
#include "ink601/app/ink_app_library.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_sec.h"
#include "ink601/hal/ink_hal.h"
#include "ink601/ui/ink_ui_widget.h"
#include "ink601/ink_log.h"

#define LIB_GRID_COLS 3u
#define LIB_CELL_W 216
#define LIB_CELL_H 300
#define LIB_GRID_Y0 96
#define LIB_ID_GRID_BASE 0x0100u
#define LIB_ID_EMPTY 0xFF00u

static ink_scene_t s_library_scene;
static ink_library_t s_lib;
/* 可见列表放静态而不是栈：64 本书 × 190 B ≈ 12 KB，
 * 压在 16 KB 的 GUI 线程栈上等于把栈留给最不需要它的地方。 */
static ink_book_t s_vis[INK_LIB_MAX_BOOKS];

static int str_cmp(const char *a, const char *b)
{
    size_t i = 0u;

    while ((a[i] != '\0') && (b[i] != '\0')) {
        if (a[i] != b[i]) {
            return (a[i] < b[i]) ? -1 : 1;
        }
        ++i;
    }
    if (a[i] == b[i]) {
        return 0;
    }
    return (a[i] == '\0') ? -1 : 1;
}

static char lower_ascii(char c)
{
    return ((c >= 'A') && (c <= 'Z')) ? (char)(c - 'A' + 'a') : c;
}

/* 只对 ASCII 做大小写折叠：UTF-8 的高位字节原样比较，
 * 中文书名因此是「精确子串」匹配，不会因为折叠把两个不同汉字弄成一样。 */
static bool contains_ci(const char *hay, const char *needle)
{
    size_t n = ink_str_len(needle);
    size_t h = ink_str_len(hay);
    size_t i;
    size_t j;

    if (n == 0u) {
        return true;
    }
    if (n > h) {
        return false;
    }
    for (i = 0u; (i + n) <= h; ++i) {
        for (j = 0u; j < n; ++j) {
            if (lower_ascii(hay[i + j]) != lower_ascii(needle[j])) {
                break;
            }
        }
        if (j == n) {
            return true;
        }
    }
    return false;
}

static bool book_less(const ink_book_t *a, const ink_book_t *b, ink_lib_sort_t sort)
{
    int t;

    /* ADR-18：收藏书永远排在非收藏书之前，与当前排序档位无关。
     * 这条放在最前面是因为它是「用户意图」而不是「数据属性」——
     * 用户按名称排序时想看到的仍然是「我收藏的那几本在最上面」。 */
    if (a->fav != b->fav) {
        return a->fav;
    }
    switch (sort) {
    case INK_LIB_SORT_RECENT:
        if (a->mtime != b->mtime) {
            return a->mtime > b->mtime; /* 最新的在前 */
        }
        break;
    case INK_LIB_SORT_PROGRESS:
        if (a->percent_x10 != b->percent_x10) {
            return a->percent_x10 > b->percent_x10;
        }
        break;
    case INK_LIB_SORT_SIZE:
        if (a->size != b->size) {
            return a->size > b->size;
        }
        break;
    case INK_LIB_SORT_TITLE:
    default:
        break;
    }
    /* 任何排序都拿标题兜底：否则同分项的相对顺序会随插入顺序漂移，
     * 用户会看到「书架自己动了」。 */
    t = str_cmp(a->title, b->title);
    if (t != 0) {
        return t < 0;
    }
    return str_cmp(a->path, b->path) < 0;
}

void ink_lib_init(ink_library_t *lib)
{
    if (lib == NULL) {
        return;
    }
    ink_mem_set(lib, 0, sizeof(*lib));
    lib->sort = INK_LIB_SORT_TITLE;
    lib->filter = INK_LIB_FILTER_ALL; /* 进度轴筛选 */
    lib->source = INK_LIB_SOURCE_ALL; /* 来源筛选：两个「全部」名字不同，语义也不同 */
    lib->shelf = INK_LIB_SHELF_LIQUID_GLASS;
}

/* 书架外观 / 来源判定 / 多选 / 批量操作在 app_library_adr18.c。 */

ink_err_t ink_lib_add(ink_library_t *lib, const ink_book_t *b)
{
    uint16_t i;

    if ((lib == NULL) || (b == NULL)) {
        return INK_ERR_ARG;
    }
    if (lib->count >= INK_LIB_MAX_BOOKS) {
        return INK_ERR_OVERFLOW;
    }
    for (i = 0; i < lib->count; ++i) {
        if (ink_str_eq(lib->books[i].path, b->path)) {
            return INK_ERR_EXISTS; /* 同一本书不重复入库：导入是幂等操作 */
        }
    }
    lib->books[lib->count] = *b;
    lib->books[lib->count].path[INK_FS_PATH_MAX - 1u] = '\0';
    lib->books[lib->count].title[INK_LIB_TITLE_MAX - 1u] = '\0';
    lib->books[lib->count].author[INK_LIB_AUTHOR_MAX - 1u] = '\0';
    lib->count++;
    return INK_OK;
}

void ink_lib_sort(ink_library_t *lib, ink_lib_sort_t sort)
{
    uint16_t i;

    if (lib == NULL) {
        return;
    }
    lib->sort = sort;
    /* 插入排序：最多 64 本，且书架几乎总是「基本有序」，
     * 插入排序在这种输入下接近 O(n)，比快排更省栈。 */
    for (i = 1u; i < lib->count; ++i) {
        ink_book_t key = lib->books[i];
        uint16_t j = i;

        while ((j > 0u) && book_less(&key, &lib->books[j - 1u], sort)) {
            lib->books[j] = lib->books[j - 1u];
            --j;
        }
        lib->books[j] = key;
    }
}

uint16_t ink_lib_filter(const ink_library_t *lib, ink_lib_filter_t filter, ink_book_t *out,
                        uint16_t max_out)
{
    uint16_t i;
    uint16_t n = 0u;

    if ((lib == NULL) || (out == NULL)) {
        return 0u;
    }
    for (i = 0; i < lib->count; ++i) {
        const ink_book_t *b = &lib->books[i];
        bool keep;

        switch (filter) {
        case INK_LIB_FILTER_TRASH:
            keep = b->in_trash;
            break;
        case INK_LIB_FILTER_READING:
            keep = !b->in_trash && (b->percent_x10 > 0u) && (b->percent_x10 < 1000u);
            break;
        case INK_LIB_FILTER_UNREAD:
            keep = !b->in_trash && (b->percent_x10 == 0u);
            break;
        case INK_LIB_FILTER_FINISHED:
            keep = !b->in_trash && (b->percent_x10 >= 1000u);
            break;
        case INK_LIB_FILTER_ALL:
        default:
            /* ALL 不含回收站：否则用户「删掉」的书还在主书架上。 */
            keep = !b->in_trash;
            break;
        }
        if (!keep) {
            continue;
        }
        /* ADR-18 来源筛选：签名不变，条件从 lib->source 取。
         * 这样「筛来源」不需要新函数，也不会破坏既有调用方。 */
        if (!ink_lib_source_match(b, lib->source)) {
            continue;
        }
        if (n >= max_out) {
            break;
        }
        out[n++] = *b;
    }
    return n;
}

uint16_t ink_lib_search(const ink_library_t *lib, const char *query, ink_book_t *out,
                        uint16_t max_out)
{
    uint16_t i;
    uint16_t n = 0u;

    if ((lib == NULL) || (out == NULL) || (query == NULL)) {
        return 0u;
    }
    for (i = 0; i < lib->count; ++i) {
        const ink_book_t *b = &lib->books[i];

        if (b->in_trash) {
            continue; /* 搜索不该把回收站里的书翻出来 */
        }
        if (!contains_ci(b->title, query) && !contains_ci(b->author, query)) {
            continue;
        }
        if (n >= max_out) {
            break;
        }
        out[n++] = *b;
    }
    return n;
}

ink_err_t ink_lib_trash(ink_library_t *lib, uint16_t idx)
{
    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    if (idx >= lib->count) {
        return INK_ERR_RANGE;
    }
    lib->books[idx].in_trash = true;
    return INK_OK;
}

ink_err_t ink_lib_restore(ink_library_t *lib, uint16_t idx)
{
    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    if (idx >= lib->count) {
        return INK_ERR_RANGE;
    }
    lib->books[idx].in_trash = false;
    return INK_OK;
}

/* 从数组里摘掉第 idx 本（含游标钳位）。回收站真删与批量删文件共用同一段搬移，
 * 避免两处各写一遍下标搬移 —— 这类代码写两遍就一定会有一处漏掉游标钳位。 */
void ink_lib_internal_drop_at(ink_library_t *lib, uint16_t idx)
{
    uint16_t i;

    for (i = idx; (uint16_t)(i + 1u) < lib->count; ++i) {
        lib->books[i] = lib->books[i + 1u];
    }
    lib->count--;
    if (lib->cursor >= lib->count) {
        lib->cursor = (lib->count > 0u) ? (uint16_t)(lib->count - 1u) : 0u;
    }
}

ink_err_t ink_lib_purge(ink_library_t *lib, uint16_t idx)
{
    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    if (idx >= lib->count) {
        return INK_ERR_RANGE;
    }
    if (!lib->books[idx].in_trash) {
        /* 没进回收站的书不允许直接真删：这是「两步确认」的第二步，
         * 跳过它等于把防误删机制拆掉。 */
        return INK_ERR_STATE;
    }
    ink_lib_internal_drop_at(lib, idx);
    return INK_OK;
}

/* 多选 / 四个清勾选入口 / 批量操作在 app_library_adr18.c。 */

ink_err_t ink_lib_cover_path(const char *book_path, char *out, size_t cap)
{
    char name[16];
    static const char k_hex[] = "0123456789abcdef";
    uint32_t id;
    uint8_t i;

    if ((book_path == NULL) || (out == NULL) || (cap == 0u)) {
        return INK_ERR_ARG;
    }
    if (!ink_path_is_safe(book_path)) {
        return INK_ERR_PATH;
    }
    /* book_id = 整条路径的 CRC32。不用文件名是因为用户可能把书名起成
     * 「../../etc」，直接拼进封面路径就成了逃逸；用哈希则路径里的任何字符
     * 都不会流进目标文件名。 */
    id = ink_crc32(book_path, ink_str_len(book_path));
    for (i = 0; i < 8u; ++i) {
        name[i] = k_hex[(id >> (28u - (4u * (uint32_t)i))) & 0xFu];
    }
    name[8] = '.';
    name[9] = 'i';
    name[10] = 'n';
    name[11] = 'k';
    name[12] = 'c';
    name[13] = '\0';
    /* 目录走 INK_DIR_COVERS 常量（ink_config.h）：ADR-23 的目录表没列 user/covers，
     * 写死字符串等于把「契约没列」这件事固化进代码。 */
    return ink_path_join_safe(INK_DIR_COVERS, name, out, cap);
}

ink_rect_t ink_lib_grid_cell(int16_t x0, int16_t y0, int16_t cell_w, int16_t cell_h, uint16_t idx,
                             uint8_t cols)
{
    uint32_t c = (cols == 0u) ? 1u : (uint32_t)cols;
    uint32_t col = (uint32_t)idx % c;
    uint32_t row = (uint32_t)idx / c;
    int32_t x = (int32_t)x0 + (int32_t)(col * (uint32_t)(uint16_t)cell_w);
    int32_t y = (int32_t)y0 + (int32_t)(row * (uint32_t)(uint16_t)cell_h);

    if (x > 32767) {
        x = 32767;
    }
    if (y > 32767) {
        y = 32767;
    }
    return ink_rect_make((int16_t)x, (int16_t)y, cell_w, cell_h);
}

/* ---- 场景 ---- */

static const ink_theme_t *theme_of(const struct ink_app_ctx *ctx)
{
    return ((ctx != NULL) && ctx->night_mode) ? ink_theme_night() : ink_theme_default();
}

static uint16_t lib_visible(void)
{
    if (s_lib.query[0] != '\0') {
        return ink_lib_search(&s_lib, s_lib.query, s_vis, (uint16_t)INK_ARRAY_SIZE(s_vis));
    }
    return ink_lib_filter(&s_lib, s_lib.filter, s_vis, (uint16_t)INK_ARRAY_SIZE(s_vis));
}

static void lib_build_ui(ink_widget_list_t *ui)
{
    ink_rect_t r;
    ink_widget_t *w;
    uint16_t n;
    uint16_t i;

    ink_widget_list_init(ui);
    n = lib_visible();
    if (n == 0u) {
        /* 空态是 ADR-11 必设计的六类异常态之一：书架为空时必须说清「怎么放书进来」。 */
        r = ink_rect_make(32, 320, (int16_t)(INK_HW_PANEL_VISIBLE_W - 64), 200);
        w = ink_widget_add(ui, INK_W_EMPTY_STATE, &r, LIB_ID_EMPTY);
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text), "书架是空的");
            (void)ink_str_copy(w->text2, sizeof(w->text2), "在「文件与导入」里添加书籍");
        }
        return;
    }
    for (i = 0; i < n; ++i) {
        r = ink_lib_grid_cell(32, LIB_GRID_Y0, LIB_CELL_W, LIB_CELL_H, i, LIB_GRID_COLS);
        w = ink_widget_add(ui, INK_W_GRID_ITEM, &r, (uint16_t)(LIB_ID_GRID_BASE + i));
        if (w != NULL) {
            (void)ink_str_copy(w->text, sizeof(w->text), s_vis[i].title);
            w->icon = s_vis[i].has_cover ? 1u : 0u;
            w->selected = (i == s_lib.cursor);
        }
    }
}

static ink_err_t lib_on_create(struct ink_scene *self, struct ink_app_ctx *ctx)
{
    INK_UNUSED(self);
    INK_UNUSED(ctx);
    /* 书架内容由导入服务（svc 线程）填充，这里只保证排序与游标合法。 */
    ink_lib_sort(&s_lib, s_lib.sort);
    if (s_lib.cursor >= s_lib.count) {
        s_lib.cursor = 0u;
    }
    return INK_OK;
}

static void lib_on_render(struct ink_scene *self, ink_canvas_t *canvas)
{
    ink_widget_list_t ui;

    lib_build_ui(&ui);
    ink_widget_draw(canvas, &ui, theme_of(self->ctx));
}

static void lib_on_input(struct ink_scene *self, const ink_input_t *ev)
{
    ink_widget_list_t ui;
    int32_t id;

    INK_UNUSED(self);
    if ((ev == NULL) || (ev->type != INK_EV_TAP)) {
        return;
    }
    lib_build_ui(&ui);
    id = ink_widget_hit(&ui, ev->x, ev->y);
    if (id < (int32_t)LIB_ID_GRID_BASE) {
        return;
    }
    s_lib.cursor = (uint16_t)((uint32_t)id - LIB_ID_GRID_BASE);
    /* 打开书籍由 main 的场景切换负责；骨架阶段只推进游标，
     * 让「点中第几本」这件事可以被测试与后续接线。 */
}

ink_scene_t *ink_app_library_create(ink_app_ctx_t *ctx)
{
    static bool s_inited;

    /* 只在第一次创建时清空：从阅读器退回书架如果把 s_lib 清零，
     * 用户会看到「刚看完的书不见了」。 */
    if (!s_inited) {
        ink_lib_init(&s_lib);
        s_inited = true;
    }
    s_library_scene.name = "library";
    s_library_scene.priv = &s_lib;
    s_library_scene.ctx = ctx;
    s_library_scene.on_create = lib_on_create;
    s_library_scene.on_render = lib_on_render;
    s_library_scene.on_input = lib_on_input;
    s_library_scene.full_refresh_on_enter = true;
    return &s_library_scene;
}
