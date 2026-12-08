/* ink_app_library.h —— 书架（docs/04）
 *
 * 网格 + 封面 + 排序/筛选/搜索 + 删除（回收站）。
 * 排序/筛选/搜索全部是纯函数，可单测；文件操作走 svc_fs。
 */
#ifndef INK601_APP_INK_APP_LIBRARY_H
#define INK601_APP_INK_APP_LIBRARY_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/app/ink_app.h"
#include "ink601/svc/ink_svc_fs.h"

#define INK_LIB_MAX_BOOKS 64u
#define INK_LIB_TITLE_MAX 48u
#define INK_LIB_AUTHOR_MAX 32u

/* 一本书的**来源**（数据属性）。
 *
 * 命名为什么从 INK_LIB_SOURCE_* 改成 INK_LIB_ORIGIN_*：来源**筛选**档位
 * 现在也叫 INK_LIB_SOURCE_*（INK_LIB_SOURCE_ALL / _SD / _BUILTIN），
 * C 的枚举常量与类型名同处一个标识符命名空间，「书的来源」和「筛选到哪一类来源」
 * 共用前缀只会在读代码时让人停下来确认是哪一个。 */
typedef enum {
    INK_LIB_ORIGIN_SD = 0,      /* SD 卡 */
    INK_LIB_ORIGIN_BUILTIN = 1  /* 内置（机身 user 分区） */
} ink_lib_origin_t;

/* 来源**筛选**档位（ADR-18「全部 / SD 卡 / 内置」）。
 *
 * 与进度轴筛选 ink_lib_filter_t 刻意分开命名：后者也有一个「全部」
 * （INK_LIB_FILTER_ALL），两个「全部」同名不同义时，
 * 写错一个字符就会变成「按进度筛全部」与「按来源筛全部」互相串台。
 * 取值与 ink_lib_origin_t 错开（0 = 全部），这样未初始化的 0 不会被当成「SD 卡」。 */
typedef enum {
    INK_LIB_SOURCE_ALL = 0,
    INK_LIB_SOURCE_SD = 1,
    INK_LIB_SOURCE_BUILTIN = 2
} ink_lib_source_filter_t;

/* 旧类型名保留为别名：ink_lib_source_match() / ink_lib_set_source() 的签名
 * 已经在既有调用方里定型，改类型名等于改签名。 */
typedef ink_lib_source_filter_t ink_lib_src_filter_t;

/* ADR-18 四种书架外观。材质一律用 16 灰阶层次表达，不用图片资源。 */
typedef enum {
    INK_LIB_SHELF_LIQUID_GLASS = 0, /* 液态玻璃：9 本，封面区强整理 */
    INK_LIB_SHELF_ACRYLIC = 1,      /* 亚克力：9 本 */
    INK_LIB_SHELF_DARK_RAIL = 2,    /* 深色书轨：9 本，隔板退化成一条纯黑细线 */
    INK_LIB_SHELF_LIST = 3,         /* 列表：4 本，封面 + 书名 + 作者 + 进度条 */
    INK_LIB_SHELF_STYLE_COUNT
} ink_lib_shelf_style_t;

typedef struct {
    char path[INK_FS_PATH_MAX];
    char title[INK_LIB_TITLE_MAX];
    char author[INK_LIB_AUTHOR_MAX];
    uint32_t mtime;
    uint32_t size;
    uint16_t percent_x10;
    bool has_cover;
    bool in_trash;
    /* ADR-18：收藏 = **整本书**，与书内书签语义完全分离。
     * 书签只标记「书里某个位置」，收藏标记「这本书要排在前面」。 */
    bool fav;
    /* ADR-18：来源筛选（书的来源是数据属性，筛选档位在 ink_library_t 里）。 */
    ink_lib_origin_t source;
    /* 跨页多选：勾选状态挂在书上，所以翻页、换筛选都不会丢。 */
    bool selected;
} ink_book_t;

typedef enum {
    INK_LIB_SORT_TITLE = 0,
    INK_LIB_SORT_RECENT = 1,
    INK_LIB_SORT_PROGRESS = 2,
    INK_LIB_SORT_SIZE = 3
} ink_lib_sort_t;

typedef enum {
    INK_LIB_FILTER_ALL = 0,
    INK_LIB_FILTER_READING = 1, /* 0 < 进度 < 100% */
    INK_LIB_FILTER_UNREAD = 2,
    INK_LIB_FILTER_FINISHED = 3,
    INK_LIB_FILTER_TRASH = 4
} ink_lib_filter_t;

typedef struct {
    ink_book_t books[INK_LIB_MAX_BOOKS];
    uint16_t count;
    uint16_t cursor;
    ink_lib_sort_t sort;
    ink_lib_filter_t filter;
    char query[32];
    /* ADR-18：来源筛选档位与书架外观。 */
    ink_lib_src_filter_t source;
    ink_lib_shelf_style_t shelf;
} ink_library_t;

void ink_lib_init(ink_library_t *lib);
ink_err_t ink_lib_add(ink_library_t *lib, const ink_book_t *b);

/* 纯函数：排序（原地，标题按字节序；UTF-8 字节序对中文书名足够稳定）。
 * 任何排序档位下**收藏书都排在非收藏书之前**（ADR-18）。 */
void ink_lib_sort(ink_library_t *lib, ink_lib_sort_t sort);

/* 纯函数：筛选。返回写入 out 的本数。
 * 来源筛选读 lib->source（签名不变，来源条件从库里取）。 */
uint16_t ink_lib_filter(const ink_library_t *lib, ink_lib_filter_t filter, ink_book_t *out,
                        uint16_t max_out);

/* 纯函数：来源筛选判定。 */
bool ink_lib_source_match(const ink_book_t *b, ink_lib_src_filter_t f);

/* 纯函数：搜索（标题或作者包含 query，ASCII 大小写不敏感）。 */
uint16_t ink_lib_search(const ink_library_t *lib, const char *query, ink_book_t *out,
                        uint16_t max_out);

/* ---- ADR-18 书架外观（纯函数） ---- */
uint8_t ink_lib_shelf_per_page(ink_lib_shelf_style_t s); /* 9 / 9 / 9 / 4 */
uint8_t ink_lib_shelf_cols(ink_lib_shelf_style_t s);     /* 3 / 3 / 3 / 1 */
const char *ink_lib_shelf_name(ink_lib_shelf_style_t s);
/* 材质区一律是「强整理」区域（ADR-11 / ADR-21）；列表态没有材质隔板。 */
bool ink_lib_shelf_is_material(ink_lib_shelf_style_t s);

/* ---- ADR-18 跨页多选 ---- */
ink_err_t ink_lib_select(ink_library_t *lib, uint16_t idx, bool on);
/* 勾选 [lo, hi) 这一页；跨页时上一页的勾选保持不动。 */
ink_err_t ink_lib_select_page(ink_library_t *lib, uint16_t lo, uint16_t hi, bool on);
/* 本页全选。 */
ink_err_t ink_lib_select_all_page(ink_library_t *lib, uint16_t lo, uint16_t hi);
ink_err_t ink_lib_clear_selection(ink_library_t *lib);
uint16_t ink_lib_selected_count(const ink_library_t *lib);

/* ---- ADR-18 会清除勾选的四个入口（显式函数，调用方必须走它们） ----
 * 契约规则：重新扫描、来源切换、排序切换、应用搜索都会清除当前勾选 ——
 * 批量操作必须最后做。做成四个显式函数是为了让「漏清」在 review 时看得见。 */
void ink_lib_rescan(ink_library_t *lib);
void ink_lib_set_source(ink_library_t *lib, ink_lib_src_filter_t f);
void ink_lib_set_sort(ink_library_t *lib, ink_lib_sort_t sort);
void ink_lib_apply_query(ink_library_t *lib, const char *query);

/* ---- ADR-18 批量操作 ---- */
/* 批量移出书架：**只打标记，不删文件**。返回处理本数。 */
uint16_t ink_lib_batch_remove_from_shelf(ink_library_t *lib);
/* 批量清进度：percent_x10 归零，不动文件。返回处理本数。 */
uint16_t ink_lib_batch_clear_progress(ink_library_t *lib);
/* 批量删除所选：必须 confirmed == true（UI 二次确认后传入）。
 * 未确认返回 INK_ERR_DENIED 且**一个文件都不删**。 */
ink_err_t ink_lib_batch_delete_files(ink_library_t *lib, bool confirmed, uint16_t *out_deleted);

/* 内部：把第 idx 本从数组里摘掉（含游标钳位）。
 * 回收站真删与批量删文件共用它 —— 这类下标搬移写两遍就一定会有一处漏掉游标。 */
void ink_lib_internal_drop_at(ink_library_t *lib, uint16_t idx);

/* 删除 = 移入回收站（不真删），回收站里再删才是真删。 */
ink_err_t ink_lib_trash(ink_library_t *lib, uint16_t idx);
ink_err_t ink_lib_restore(ink_library_t *lib, uint16_t idx);
ink_err_t ink_lib_purge(ink_library_t *lib, uint16_t idx);

/* 封面路径：user/covers/<book_id>.inkc。 */
ink_err_t ink_lib_cover_path(const char *book_path, char *out, size_t cap);

/* 网格布局（纯函数）：给定起点与格子尺寸，算出第 idx 个格子的矩形。 */
ink_rect_t ink_lib_grid_cell(int16_t x0, int16_t y0, int16_t cell_w, int16_t cell_h, uint16_t idx,
                             uint8_t cols);

ink_scene_t *ink_app_library_create(ink_app_ctx_t *ctx);

#endif /* INK601_APP_INK_APP_LIBRARY_H */
