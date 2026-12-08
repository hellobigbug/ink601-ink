/* ink_svc_meta.h —— 单书元数据容器 <book>.inkmeta（ADR-14）
 *
 * 单文件多段容器（减少文件数）：
 *   文件头 16 B：
 *     0  4  magic = 'I','N','K','M'
 *     4  2  version
 *     6  2  seg_count
 *     8  4  total_len
 *     12 4  crc32（覆盖 0..11 与全部段负载，不含本字段）
 *   段头 16 B：
 *     0  4  magic = 'I','N','K','S'
 *     4  2  type
 *     6  2  flags
 *     8  4  len（负载字节数）
 *     12 4  crc32（仅覆盖该段负载）
 *   段类型：
 *     1 = 排版缓存段（style_hash + 章节页表）
 *     2 = 进度段（双锚点：页 + 行/列）
 *     3 = 书签段（上限 64 条，原厂 32 条翻倍）
 *     4 = 笔记段
 *
 * 读写都校验 CRC：任何一个段损坏都整体拒绝，绝不「尽力解析」——
 * 半个书签比没有书签更糟。
 */
#ifndef INK601_SVC_INK_SVC_META_H
#define INK601_SVC_INK_SVC_META_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

#define INK_META_FILE_MAGIC_BYTES "INKM"
#define INK_META_SEG_MAGIC_BYTES "INKS"
#define INK_META_HEADER_BYTES 16u
#define INK_META_SEG_HEADER_BYTES 16u
#define INK_META_VERSION 1u

#define INK_META_SEG_LAYOUT 1u
#define INK_META_SEG_PROGRESS 2u
#define INK_META_SEG_BOOKMARK 3u
#define INK_META_SEG_NOTE 4u

typedef struct {
    uint32_t style_hash;  /* 排版参数指纹，变了就要重排 */
    uint16_t chapter;
    uint16_t page_count;
    uint32_t page_index_off; /* 章节页表在缓存文件中的偏移 */
    uint32_t chapter_off;
    uint32_t payload_len;
} ink_meta_layout_t;

typedef struct {
    uint16_t chapter;
    uint16_t page;
    uint16_t anchor_line; /* 双锚点：页码漂移时用行锚点修正 */
    uint16_t anchor_col;
    uint32_t timestamp;
    uint16_t percent_x10; /* 0..1000 */
    uint16_t flags;
} ink_meta_progress_t;

typedef struct {
    uint16_t chapter;
    uint16_t page;
    uint16_t anchor_line;
    uint16_t anchor_off;
    uint32_t timestamp;
    char note[INK_META_NOTE_LEN];
} ink_meta_bookmark_t;

typedef struct {
    uint16_t page;
    uint16_t anchor_line;
    uint32_t timestamp;
    char text[INK_META_TEXT_LEN];
} ink_meta_note_t;

typedef struct {
    bool has_layout;
    bool has_progress;
    ink_meta_layout_t layout;
    ink_meta_progress_t progress;
    uint16_t bm_count;
    ink_meta_bookmark_t bm[INK_META_MAX_BOOKMARKS];
    uint16_t note_count;
    ink_meta_note_t notes[INK_META_MAX_NOTES];
} ink_meta_t;

void ink_meta_init(ink_meta_t *m);

/* 编码：只写 has_* 为真的段。cap 不足返回 INK_ERR_NOMEM。 */
ink_err_t ink_meta_encode(const ink_meta_t *m, uint8_t *out, size_t cap, size_t *out_len);

/* 解码：校验文件头 CRC 与每段 CRC；任何不一致返回对应错误码。 */
ink_err_t ink_meta_decode(const uint8_t *buf, size_t len, ink_meta_t *out);

/* 落盘 / 载入（走 ink_fs_write_atomic，保证掉电不产生半个文件）。 */
ink_err_t ink_meta_save(const char *path, const ink_meta_t *m);
ink_err_t ink_meta_load(const char *path, ink_meta_t *out);

/* 书签增删：满 64 条返回 INK_ERR_OVERFLOW。 */
ink_err_t ink_meta_bm_add(ink_meta_t *m, const ink_meta_bookmark_t *bm);
ink_err_t ink_meta_bm_del(ink_meta_t *m, uint16_t idx);

/* 进度更新：页码 + 行/列双锚点一起写。 */
void ink_meta_set_progress(ink_meta_t *m, uint16_t chapter, uint16_t page, uint16_t line,
                           uint16_t col, uint32_t timestamp, uint16_t percent_x10);

/* ================= 排版缓存的唯一权威源 =================
 *
 * ADR-05 把排版缓存定成独立的 `<book>.inkl` 文件，ADR-14 又在 `.inkmeta` 里
 * 放了一份 type=1 排版缓存段。两处都存同一份数据时，「哪份对」没有定义，
 * 而排版缓存不一致的表现是「页码错位」——不报错、只是看起来不对，最难查。
 *
 * 裁定：**`.inkmeta` 的 type=1 段是唯一权威，独立 `.inkl` 废弃**。
 *   - 写：只写 `.inkmeta`（与进度、书签同一次原子写，掉电不会只丢一半）；
 *   - 读：`.inkmeta` 有 type=1 段 → 直接用；
 *         没有 → 回退读旧 `.inkl`，读成功后立刻迁进 `.inkmeta`；
 *   - 迁移后不再写、也不删 `.inkl`（删文件是导入/书架的职责）。
 *
 * 旧 `.inkl` 的字节定义（**只读兼容**，本仓库没有任何运行期写入路径）：
 *   0   4  magic = 'I','N','K','L'
 *   4   2  version = 1
 *   6   2  reserved（0）
 *   8   4  crc32（覆盖 12.. 的 20 B 负载）
 *   12  20 B 负载：style_hash u32 | chapter u16 | page_count u16 |
 *                 page_index_off u32 | chapter_off u32 | payload_len u32
 * 负载字段与 type=1 段逐项相同，所以迁移只是「搬 20 B」，不做语义转换。
 * ⚠️ docs/08 没有给 `.inkl` 的字节级定义，这套头部是按 ADR-05 的语义补的
 * 兼容格式，需要契约确认后才能当作历史格式的权威描述。 */
#define INK_LAYOUT_LEGACY_MAGIC_BYTES "INKL"
#define INK_LAYOUT_LEGACY_VERSION 1u
#define INK_LAYOUT_LEGACY_HEADER_BYTES 12u
#define INK_LAYOUT_LEGACY_PAYLOAD_BYTES 20u
#define INK_LAYOUT_LEGACY_TOTAL_BYTES \
    (INK_LAYOUT_LEGACY_HEADER_BYTES + INK_LAYOUT_LEGACY_PAYLOAD_BYTES)

/* 纯函数：解析旧 `.inkl`。魔数/版本/CRC 三种失败各有对应错误码。 */
ink_err_t ink_layout_legacy_decode(const uint8_t *buf, size_t len, ink_meta_layout_t *out);
/* 纯函数：编码旧 `.inkl`。**只给单测造夹具用**，固件运行期不写这个文件。 */
ink_err_t ink_layout_legacy_encode(const ink_meta_layout_t *l, uint8_t *out, size_t cap,
                                   size_t *out_len);

/* 载入排版缓存，必要时从旧 `.inkl` 迁移。
 *   meta_path   —— `<book>.inkmeta`
 *   legacy_path —— `<book>.inkl`（不存在也没关系）
 *   out_migrated —— 非 NULL 时带回「这次是否发生了迁移」
 * 返回：
 *   INK_OK              m->has_layout 为真（来自 .inkmeta 或已迁移）
 *   INK_ERR_NOT_FOUND   两边都没有排版缓存 → 调用方该重排
 *   其余                 .inkmeta 本身损坏等，按原错误码上抛 */
ink_err_t ink_meta_layout_load(const char *meta_path, const char *legacy_path, ink_meta_t *m,
                               bool *out_migrated);

#endif /* INK601_SVC_INK_SVC_META_H */
