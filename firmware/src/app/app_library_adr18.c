/* app_library_adr18.c —— 书架 ADR-18：材质主题、来源筛选、跨页多选、批量操作
 *
 * 单独成文件：这一组是「书架管理能力」，与 app_library.c 里的
 * 入库/排序/筛选/搜索/回收站这套「书架内容模型」是两层。
 * 混在一个文件里时，「批量删除要不要二次确认」这种策略问题会被埋在排序代码中间。
 */
#include "ink601/app/ink_app_library.h"
#include "ink601/svc/ink_svc_fs.h"
#include "ink601/svc/ink_svc_sec.h"

/* ---- 材质主题（纯函数） ---- */

uint8_t ink_lib_shelf_per_page(ink_lib_shelf_style_t s)
{
    /* 三种网格材质都是 3×3 = 9 本；列表态每页 4 本（封面 + 书名 + 作者 + 进度条
     * 需要一整行高度）。 */
    return (s == INK_LIB_SHELF_LIST) ? (uint8_t)INK_LIB_LIST_PER_PAGE
                                     : (uint8_t)INK_LIB_GRID_PER_PAGE;
}

uint8_t ink_lib_shelf_cols(ink_lib_shelf_style_t s)
{
    return (s == INK_LIB_SHELF_LIST) ? 1u : 3u;
}

const char *ink_lib_shelf_name(ink_lib_shelf_style_t s)
{
    switch (s) {
    case INK_LIB_SHELF_LIQUID_GLASS:
        return "液态玻璃";
    case INK_LIB_SHELF_ACRYLIC:
        return "亚克力";
    case INK_LIB_SHELF_DARK_RAIL:
        return "深色书轨";
    case INK_LIB_SHELF_LIST:
        return "列表";
    case INK_LIB_SHELF_STYLE_COUNT:
    default:
        return "?";
    }
}

bool ink_lib_shelf_is_material(ink_lib_shelf_style_t s)
{
    /* 列表态没有隔板材质，因此不占「强整理」预算。 */
    return (s != INK_LIB_SHELF_LIST) && (s < INK_LIB_SHELF_STYLE_COUNT);
}

bool ink_lib_source_match(const ink_book_t *b, ink_lib_src_filter_t f)
{
    if (b == NULL) {
        return false;
    }
    switch (f) {
    case INK_LIB_SOURCE_SD:
        return b->source == INK_LIB_ORIGIN_SD;
    case INK_LIB_SOURCE_BUILTIN:
        return b->source == INK_LIB_ORIGIN_BUILTIN;
    case INK_LIB_SOURCE_ALL:
    default:
        return true;
    }
}

/* ---- 跨页多选 ---- */

ink_err_t ink_lib_select(ink_library_t *lib, uint16_t idx, bool on)
{
    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    if (idx >= lib->count) {
        return INK_ERR_RANGE;
    }
    lib->books[idx].selected = on;
    return INK_OK;
}

ink_err_t ink_lib_select_page(ink_library_t *lib, uint16_t lo, uint16_t hi, bool on)
{
    uint16_t i;

    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    if ((lo > hi) || (hi > lib->count)) {
        return INK_ERR_RANGE;
    }
    /* 只动这一页的区间：翻页后上一页的勾选必须原样留着，
     * 否则「跨页多选」就不成立，用户只能一页一页删。 */
    for (i = lo; i < hi; ++i) {
        lib->books[i].selected = on;
    }
    return INK_OK;
}

ink_err_t ink_lib_select_all_page(ink_library_t *lib, uint16_t lo, uint16_t hi)
{
    return ink_lib_select_page(lib, lo, hi, true);
}

ink_err_t ink_lib_clear_selection(ink_library_t *lib)
{
    uint16_t i;

    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    for (i = 0; i < lib->count; ++i) {
        lib->books[i].selected = false;
    }
    return INK_OK;
}

uint16_t ink_lib_selected_count(const ink_library_t *lib)
{
    uint16_t i;
    uint16_t n = 0u;

    if (lib == NULL) {
        return 0u;
    }
    for (i = 0; i < lib->count; ++i) {
        if (lib->books[i].selected) {
            ++n;
        }
    }
    return n;
}

/* ---- 四个会清除勾选的入口 ----
 * 契约规则：重新扫描、来源切换、排序切换、应用搜索都会清除当前勾选 ——
 * 批量操作必须最后做。做成四个显式函数是为了让「漏清」在 review 时看得见。 */

void ink_lib_rescan(ink_library_t *lib)
{
    if (lib == NULL) {
        return;
    }
    /* 重新扫描后书的集合会变，旧的勾选可能指向已不存在的下标，
     * 保留勾选等于让用户「批量操作删掉了一本他没看到的书」。 */
    (void)ink_lib_clear_selection(lib);
    lib->cursor = 0u;
}

void ink_lib_set_source(ink_library_t *lib, ink_lib_src_filter_t f)
{
    if (lib == NULL) {
        return;
    }
    lib->source = f;
    (void)ink_lib_clear_selection(lib); /* 勾选是「这一批」，换了集合就不是同一批 */
    lib->cursor = 0u;
}

void ink_lib_set_sort(ink_library_t *lib, ink_lib_sort_t sort)
{
    if (lib == NULL) {
        return;
    }
    (void)ink_lib_clear_selection(lib); /* 排序后下标全变，勾选会指向别的书 */
    ink_lib_sort(lib, sort);
    lib->cursor = 0u;
}

void ink_lib_apply_query(ink_library_t *lib, const char *query)
{
    if (lib == NULL) {
        return;
    }
    (void)ink_lib_clear_selection(lib); /* 搜索改变了可见集合，同上 */
    if (query == NULL) {
        lib->query[0] = '\0';
        return;
    }
    (void)ink_str_copy(lib->query, sizeof(lib->query), query);
    lib->cursor = 0u;
}

/* ---- 批量操作 ---- */

uint16_t ink_lib_batch_remove_from_shelf(ink_library_t *lib)
{
    uint16_t i;
    uint16_t n = 0u;

    if (lib == NULL) {
        return 0u;
    }
    for (i = 0; i < lib->count; ++i) {
        if (lib->books[i].selected && !lib->books[i].in_trash) {
            /* 只打标记：文件一个字节都不动。移出书架 ≠ 删文件，
             * 混淆这两件事就是「用户以为书还在，结果没了」。 */
            lib->books[i].in_trash = true;
            lib->books[i].selected = false;
            ++n;
        }
    }
    return n;
}

uint16_t ink_lib_batch_clear_progress(ink_library_t *lib)
{
    uint16_t i;
    uint16_t n = 0u;

    if (lib == NULL) {
        return 0u;
    }
    for (i = 0; i < lib->count; ++i) {
        if (lib->books[i].selected) {
            lib->books[i].percent_x10 = 0u;
            lib->books[i].selected = false;
            ++n;
        }
    }
    return n;
}

ink_err_t ink_lib_batch_delete_files(ink_library_t *lib, bool confirmed, uint16_t *out_deleted)
{
    uint16_t i = 0u;
    uint16_t n = 0u;

    if (out_deleted != NULL) {
        *out_deleted = 0u;
    }
    if (lib == NULL) {
        return INK_ERR_ARG;
    }
    if (!confirmed) {
        /* 二次确认标志缺失：一个文件都不删，也不动内存里的书架。
         * 这是唯一会真删文件的入口，宁可拒绝也不能默认放行。 */
        return INK_ERR_DENIED;
    }
    while (i < lib->count) {
        if (!lib->books[i].selected) {
            ++i;
            continue;
        }
        if (!ink_path_is_safe(lib->books[i].path)) {
            /* 路径不安全就不删：跳过这一本，但已删的不回滚 ——
             * 部分成功比「路径逃逸」安全得多。 */
            ++i;
            continue;
        }
        (void)ink_fs_unlink(lib->books[i].path);
        ink_lib_internal_drop_at(lib, i); /* 不 ++i：后面的书顶到了同一个下标 */
        ++n;
    }
    if (out_deleted != NULL) {
        *out_deleted = n;
    }
    return INK_OK;
}
