/* app_lockscreen.c —— 锁屏样式与透明书封白底处理（ADR-19）
 *
 * 样式与壁纸选择存 NVM；白底处理是纯函数，主机侧用合成位图单测。
 *
 * 壁纸在 NVM 里存的是「序号 + 文件名 CRC32」（6 B），不是路径：
 * KV 单值上限 32 B，而 "user/pictures/" 前缀自己就占 14 B，
 * 存路径这条路从一开始就不通。序号按文件名字节序计数，
 * 解析时必须重新列举目录并核对 CRC —— 核对不上就当没选壁纸。
 */
#include "ink601/app/ink_app_lockscreen.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_nvm.h"
#include "ink601/svc/ink_svc_sec.h"

void ink_lockscreen_default(ink_lockscreen_cfg_t *c)
{
    if (c == NULL) {
        return;
    }
    ink_mem_set(c, 0, sizeof(*c));
    c->style = INK_STANDBY_TICKET; /* 票根是 ADR-11 唯一带装饰白名单的样式，默认最稳 */
    c->wallpaper[0] = '\0';
    ink_lockscreen_wallpaper_ref_none(&c->ref);
}

const char *ink_standby_style_name(ink_standby_style_t s)
{
    switch (s) {
    case INK_STANDBY_TICKET:
        return "阅读票根";
    case INK_STANDBY_HALFTONE:
        return "复古波点";
    case INK_STANDBY_RINGS:
        return "水波环纹";
    case INK_STANDBY_TRANSPARENT_COVER:
        return "透明书封";
    case INK_STANDBY_COLLAGE:
        return "书架拼贴";
    case INK_STANDBY_WALLPAPER:
        return "自选壁纸";
    case INK_STANDBY_STYLE_COUNT:
    default:
        return "?";
    }
}

bool ink_standby_style_valid(uint8_t raw)
{
    return raw < (uint8_t)INK_STANDBY_STYLE_COUNT;
}

ink_standby_style_t ink_standby_style_snap(uint8_t raw)
{
    /* 野值回落而不是钳到末位：钳到末位会把「NVM 写坏」伪装成
     * 「用户选了自选壁纸」，然后开始找一个不存在的图片文件。 */
    return ink_standby_style_valid(raw) ? (ink_standby_style_t)raw : INK_STANDBY_TICKET;
}

bool ink_standby_uses_ticket_deco(ink_standby_style_t s)
{
    return s == INK_STANDBY_TICKET;
}

bool ink_standby_needs_knockout(ink_standby_style_t s)
{
    return s == INK_STANDBY_TRANSPARENT_COVER;
}

/* ---- 壁纸引用（序号 + 文件名 CRC32） ---- */

void ink_lockscreen_wallpaper_ref_none(ink_lockscreen_wallpaper_ref_t *r)
{
    if (r == NULL) {
        return;
    }
    r->index = INK_LOCKSCREEN_WALLPAPER_NONE;
    r->name_crc = 0u;
}

bool ink_lockscreen_wallpaper_ref_is_none(const ink_lockscreen_wallpaper_ref_t *r)
{
    return (r == NULL) || (r->index == INK_LOCKSCREEN_WALLPAPER_NONE);
}

ink_err_t ink_lockscreen_wallpaper_ref_encode(const ink_lockscreen_wallpaper_ref_t *r, uint8_t *out,
                                              uint16_t cap, uint16_t *out_len)
{
    if ((r == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (cap < INK_LOCKSCREEN_WALLPAPER_REF_BYTES) {
        return INK_ERR_NOMEM;
    }
    /* 显式小端，不依赖主机字节序：NVM 镜像要在不同机器之间导入导出。 */
    out[0] = (uint8_t)(r->index & 0xFFu);
    out[1] = (uint8_t)((r->index >> 8) & 0xFFu);
    out[2] = (uint8_t)(r->name_crc & 0xFFu);
    out[3] = (uint8_t)((r->name_crc >> 8) & 0xFFu);
    out[4] = (uint8_t)((r->name_crc >> 16) & 0xFFu);
    out[5] = (uint8_t)((r->name_crc >> 24) & 0xFFu);
    if (out_len != NULL) {
        *out_len = (uint16_t)INK_LOCKSCREEN_WALLPAPER_REF_BYTES;
    }
    return INK_OK;
}

ink_err_t ink_lockscreen_wallpaper_ref_decode(const uint8_t *buf, uint16_t len,
                                              ink_lockscreen_wallpaper_ref_t *out)
{
    if ((buf == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (len != INK_LOCKSCREEN_WALLPAPER_REF_BYTES) {
        /* 长度必须正好 6 B：多一字节说明这是别的格式（比如旧版本存的文件名），
         * 猜着解析会把文件名当成序号，锁屏会去画一张毫不相干的图。 */
        return INK_ERR_RANGE;
    }
    out->index = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    out->name_crc = (uint32_t)buf[2] | ((uint32_t)buf[3] << 8) | ((uint32_t)buf[4] << 16) |
                    ((uint32_t)buf[5] << 24);
    return INK_OK;
}

static int name_cmp(const char *a, const char *b)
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

void ink_lockscreen_sort_entries(ink_stat_t *items, uint16_t n)
{
    uint16_t i;

    if (items == NULL) {
        return;
    }
    /* 插入排序：user/pictures 里是几十张图，插入排序在这种规模上比快排更省栈。 */
    for (i = 1u; i < n; ++i) {
        ink_stat_t key = items[i];
        uint16_t j = i;

        while ((j > 0u) && (name_cmp(key.name, items[j - 1u].name) < 0)) {
            items[j] = items[j - 1u];
            --j;
        }
        items[j] = key;
    }
}

ink_err_t ink_lockscreen_index_of_name(const ink_stat_t *sorted, uint16_t n, const char *name,
                                       uint16_t *out_index)
{
    uint16_t i;

    if ((sorted == NULL) || (name == NULL) || (out_index == NULL)) {
        return INK_ERR_ARG;
    }
    for (i = 0u; i < n; ++i) {
        if (ink_str_eq(sorted[i].name, name)) {
            *out_index = i;
            return INK_OK;
        }
    }
    return INK_ERR_NOT_FOUND;
}

ink_err_t ink_lockscreen_pick_by_ref(const ink_stat_t *sorted, uint16_t n,
                                     const ink_lockscreen_wallpaper_ref_t *ref, char *out,
                                     size_t cap)
{
    uint32_t crc;

    if ((sorted == NULL) || (ref == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (ink_lockscreen_wallpaper_ref_is_none(ref)) {
        return INK_ERR_EMPTY;
    }
    if (ref->index >= n) {
        return INK_ERR_NOT_FOUND; /* 目录里的图变少了 */
    }
    crc = ink_crc32(sorted[ref->index].name, ink_str_len(sorted[ref->index].name));
    if (crc != ref->name_crc) {
        /* 序号指到了另一张图上。宁可判成「没选壁纸」，
         * 也不能把用户没选过的图刷到锁屏上。 */
        return INK_ERR_NOT_FOUND;
    }
    return ink_str_copy(out, cap, sorted[ref->index].name);
}

static ink_err_t list_pictures(ink_stat_t *items, uint16_t cap, uint16_t *out_n)
{
    ink_err_t err;

    if ((items == NULL) || (out_n == NULL)) {
        return INK_ERR_ARG;
    }
    err = ink_fs_list_dir(INK_DIR_PICTURES, items, cap, out_n);
    if (err != INK_OK) {
        return err;
    }
    ink_lockscreen_sort_entries(items, *out_n);
    return INK_OK;
}

ink_err_t ink_lockscreen_wallpaper_ref_make(const char *name,
                                            ink_lockscreen_wallpaper_ref_t *out)
{
    static ink_stat_t s_items[INK_LOCKSCREEN_WALLPAPER_SCAN_MAX];
    uint16_t n = 0u;
    uint16_t idx = 0u;
    ink_err_t err;

    if ((name == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    ink_lockscreen_wallpaper_ref_none(out);
    err = list_pictures(s_items, (uint16_t)INK_ARRAY_SIZE(s_items), &n);
    if (err != INK_OK) {
        return err;
    }
    err = ink_lockscreen_index_of_name(s_items, n, name, &idx);
    if (err != INK_OK) {
        return err;
    }
    out->index = idx;
    out->name_crc = ink_crc32(name, ink_str_len(name));
    return INK_OK;
}

ink_err_t ink_lockscreen_wallpaper_resolve(const ink_lockscreen_wallpaper_ref_t *ref, char *out,
                                           size_t cap)
{
    static ink_stat_t s_items[INK_LOCKSCREEN_WALLPAPER_SCAN_MAX];
    uint16_t n = 0u;
    ink_err_t err;

    if ((ref == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (ink_lockscreen_wallpaper_ref_is_none(ref)) {
        return INK_ERR_EMPTY;
    }
    err = list_pictures(s_items, (uint16_t)INK_ARRAY_SIZE(s_items), &n);
    if (err != INK_OK) {
        return err;
    }
    return ink_lockscreen_pick_by_ref(s_items, n, ref, out, cap);
}

ink_err_t ink_lockscreen_wallpaper_path(const ink_lockscreen_cfg_t *c, char *out, size_t cap)
{
    char name[INK_LOCKSCREEN_WALLPAPER_MAX];
    ink_err_t err;

    if ((c == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (c->wallpaper[0] != '\0') {
        /* 运行期镜像里已经有名字（刚选完 / 刚解析成功）：直接拼。
         * 名字来自 NVM 解析结果，必须过路径安全检查：
         * 一个被写坏的 ".." 就能让锁屏去读分区外的文件。 */
        return ink_path_join_safe(INK_DIR_PICTURES, c->wallpaper, out, cap);
    }
    if (ink_lockscreen_wallpaper_ref_is_none(&c->ref)) {
        return INK_ERR_EMPTY; /* 没选壁纸：调用方该画默认底，而不是拼一个空路径 */
    }
    /* 镜像里没有名字但引用有效：目录可能刚被改过，重新解析一次。 */
    err = ink_lockscreen_wallpaper_resolve(&c->ref, name, sizeof(name));
    if (err != INK_OK) {
        return err;
    }
    return ink_path_join_safe(INK_DIR_PICTURES, name, out, cap);
}

ink_err_t ink_lockscreen_save(const ink_lockscreen_cfg_t *c)
{
    uint8_t style;
    uint8_t wire[INK_LOCKSCREEN_WALLPAPER_REF_BYTES];
    uint16_t wire_len = 0u;
    ink_lockscreen_wallpaper_ref_t ref;
    ink_err_t err;

    if (c == NULL) {
        return INK_ERR_ARG;
    }
    style = (uint8_t)c->style;
    (void)ink_nvm_set(INK_KV_STANDBY_STYLE, &style, 1u);

    if (c->wallpaper[0] == '\0') {
        ink_lockscreen_wallpaper_ref_none(&ref);
    } else {
        /* 存之前必须能解析成引用：解析不了就报错，
         * 绝不存一个指向别的图的序号。 */
        err = ink_lockscreen_wallpaper_ref_make(c->wallpaper, &ref);
        if (err != INK_OK) {
            return err;
        }
    }
    err = ink_lockscreen_wallpaper_ref_encode(&ref, wire, (uint16_t)sizeof(wire), &wire_len);
    if (err != INK_OK) {
        return err;
    }
    (void)ink_nvm_set(INK_KV_STANDBY_WALLPAPER, wire, wire_len);
    return ink_nvm_flush();
}

ink_err_t ink_lockscreen_load(ink_lockscreen_cfg_t *c)
{
    uint8_t style = 0u;
    uint8_t wire[INK_LOCKSCREEN_WALLPAPER_REF_BYTES];
    uint16_t wire_len = 0u;

    if (c == NULL) {
        return INK_ERR_ARG;
    }
    ink_lockscreen_default(c);
    if (ink_nvm_count() == 0u) {
        return INK_ERR_EMPTY;
    }
    if (ink_nvm_get(INK_KV_STANDBY_STYLE, &style, 1u, NULL) == INK_OK) {
        c->style = ink_standby_style_snap(style);
    }
    if (ink_nvm_get(INK_KV_STANDBY_WALLPAPER, wire, (uint16_t)sizeof(wire), &wire_len) == INK_OK) {
        if (ink_lockscreen_wallpaper_ref_decode(wire, wire_len, &c->ref) != INK_OK) {
            /* 旧版本存的是文件名（长度不是 6 B）：按「没选壁纸」处理，
             * 让用户在设置里重新选一次，而不是拿文件名去当序号解析。 */
            ink_lockscreen_wallpaper_ref_none(&c->ref);
        }
    }
    if (!ink_lockscreen_wallpaper_ref_is_none(&c->ref)) {
        /* 解析失败不算载入失败：ref 留着，下一次列目录时还能找回同一张图。 */
        (void)ink_lockscreen_wallpaper_resolve(&c->ref, c->wallpaper, sizeof(c->wallpaper));
    }
    c->wallpaper[INK_LOCKSCREEN_WALLPAPER_MAX - 1u] = '\0';
    return INK_OK;
}

/* ---- 透明书封白底处理 ---- */

/* 「不透明白色」判定：RGB 三通道都不低于阈值，且 alpha 满格。
 * 只判 RGB 不判 alpha 是不够的 —— 一张本来就半透明的浅色像素
 * 会被误当成「PNG 的白底」而再被打一次透明。 */
static bool is_opaque_white(const uint8_t *px, uint8_t thresh)
{
    return (px[0] >= thresh) && (px[1] >= thresh) && (px[2] >= thresh) && (px[3] == 0xFFu);
}

ink_err_t ink_png_knockout_white_edge(uint8_t *rgba, int16_t w, int16_t h,
                                      uint8_t white_thresh, bool has_alpha, uint8_t *visited,
                                      uint32_t *stack)
{
    uint32_t total;
    uint32_t sp = 0u;
    int32_t x;
    int32_t y;

    if ((rgba == NULL) || (visited == NULL) || (stack == NULL)) {
        return INK_ERR_ARG;
    }
    if ((w <= 0) || (h <= 0)) {
        return INK_ERR_ARG;
    }
    total = (uint32_t)w * (uint32_t)h;

    /* 规则 1：已有 alpha 通道 → 用原透明度，一个字节都不改。
     * 再「优化」一次只会把作者特意做出来的半透明边缘抹掉。 */
    if (has_alpha) {
        return INK_OK;
    }

    ink_mem_set(visited, 0, (size_t)total);

    /* 规则 2：把四条边上的不透明白色像素全部压栈作为泛洪种子。 */
    for (x = 0; x < (int32_t)w; ++x) {
        uint32_t top = (uint32_t)x;
        uint32_t bot = (uint32_t)((int32_t)(h - 1) * (int32_t)w + x);
        if ((visited[top] == 0u) && is_opaque_white(&rgba[top * 4u], white_thresh)) {
            visited[top] = 1u;
            stack[sp++] = top;
        }
        if ((visited[bot] == 0u) && is_opaque_white(&rgba[bot * 4u], white_thresh)) {
            visited[bot] = 1u;
            stack[sp++] = bot;
        }
    }
    for (y = 0; y < (int32_t)h; ++y) {
        uint32_t left = (uint32_t)((int32_t)y * (int32_t)w);
        uint32_t right = left + (uint32_t)(w - 1);
        if ((visited[left] == 0u) && is_opaque_white(&rgba[left * 4u], white_thresh)) {
            visited[left] = 1u;
            stack[sp++] = left;
        }
        if ((visited[right] == 0u) && is_opaque_white(&rgba[right * 4u], white_thresh)) {
            visited[right] = 1u;
            stack[sp++] = right;
        }
    }

    /* 4 邻域泛洪：只有「边缘连通」的白才会被碰到，封闭图案内部的白
     * 因为到不了任何种子而原样保留 —— 这正是规则要的行为。
     * 栈容量 = w*h 且每个像素最多入栈一次，所以不会溢出。 */
    while (sp > 0u) {
        uint32_t idx = stack[--sp];
        uint32_t px = idx % (uint32_t)w;
        uint32_t py = idx / (uint32_t)w;
        uint32_t nb;

        rgba[(idx * 4u) + 3u] = 0u; /* 去底：alpha 归零 */

        if (px > 0u) {
            nb = idx - 1u;
            if ((visited[nb] == 0u) && is_opaque_white(&rgba[nb * 4u], white_thresh)) {
                visited[nb] = 1u;
                stack[sp++] = nb;
            }
        }
        if (px + 1u < (uint32_t)w) {
            nb = idx + 1u;
            if ((visited[nb] == 0u) && is_opaque_white(&rgba[nb * 4u], white_thresh)) {
                visited[nb] = 1u;
                stack[sp++] = nb;
            }
        }
        if (py > 0u) {
            nb = idx - (uint32_t)w;
            if ((visited[nb] == 0u) && is_opaque_white(&rgba[nb * 4u], white_thresh)) {
                visited[nb] = 1u;
                stack[sp++] = nb;
            }
        }
        if (py + 1u < (uint32_t)h) {
            nb = idx + (uint32_t)w;
            if ((visited[nb] == 0u) && is_opaque_white(&rgba[nb * 4u], white_thresh)) {
                visited[nb] = 1u;
                stack[sp++] = nb;
            }
        }
    }
    return INK_OK;
}
