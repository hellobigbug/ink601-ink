/* ink_types.h —— 基础类型、错误码、通用内联工具
 *
 * 为什么自己写内存/字符串工具：
 *   目标构建是 thumb-freestanding，没有 string.h / stdio.h（实测 zig cc 该 target
 *   下这两个头不存在）。为了让同一份 .c 既能主机编译又能交叉编译，所有公共代码
 *   只依赖 stdint/stddef/stdbool 三个 freestanding 头。
 *   同时也顺带满足 ADR-10「所有 strcpy/sprintf 换 snprintf」的精神 —— 这里连
 *   snprintf 都不需要，字符串拼接一律走带容量的 ink_str_* 系列。
 */
#ifndef INK601_INK_TYPES_H
#define INK601_INK_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#define INK_MAYBE_UNUSED __attribute__((unused))
#define INK_PRINTF_LIKE(a, b) __attribute__((format(printf, a, b)))
#else
#define INK_MAYBE_UNUSED
#define INK_PRINTF_LIKE(a, b)
#endif

#define INK_UNUSED(x) ((void)(x))
#define INK_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define INK_MIN(a, b) ((a) < (b) ? (a) : (b))
#define INK_MAX(a, b) ((a) > (b) ? (a) : (b))
#define INK_CLAMP(v, lo, hi) INK_MIN(INK_MAX((v), (lo)), (hi))
#define INK_KB(x) ((size_t)(x) * 1024u)
#define INK_MB(x) ((size_t)(x) * 1024u * 1024u)

/* 错误码一律取负值：调用方写 if (err != INK_OK) 不会和「正的返回值」混淆。 */
typedef enum {
    INK_OK = 0,
    INK_ERR_GENERIC = -1,
    INK_ERR_ARG = -2,       /* 参数非法（空指针、越界） */
    INK_ERR_NOMEM = -3,     /* 缓冲/堆不足 */
    INK_ERR_IO = -4,        /* 底层读写失败 */
    INK_ERR_TIMEOUT = -5,
    INK_ERR_NOT_FOUND = -6,
    INK_ERR_EXISTS = -7,
    INK_ERR_RANGE = -8,     /* 数值越界 */
    INK_ERR_FORMAT = -9,    /* 魔数/结构不符 */
    INK_ERR_VERSION = -10,  /* 版本号不兼容 */
    INK_ERR_CRC = -11,
    INK_ERR_SIGNATURE = -12,
    INK_ERR_ROLLBACK = -13, /* 防回滚计数拒绝 */
    INK_ERR_DENIED = -14,   /* 策略禁止（如 OTA 写 user 区） */
    INK_ERR_BUSY = -15,
    INK_ERR_STATE = -16,
    INK_ERR_OVERFLOW = -17,
    INK_ERR_UNSUPPORTED = -18,
    INK_ERR_PATH = -19,     /* 路径不安全 */
    INK_ERR_TEMP = -20,     /* 温度越界 / 无对应温区 */
    INK_ERR_NAND = -21,
    INK_ERR_WAKE_UNSUPPORTED = -22, /* 该唤醒源在当前电源态不可用 */
    INK_ERR_EOF = -23,
    INK_ERR_EMPTY = -24
} ink_err_t;

static inline INK_MAYBE_UNUSED const char *ink_err_str(ink_err_t e)
{
    switch (e) {
    case INK_OK: return "OK";
    case INK_ERR_GENERIC: return "generic";
    case INK_ERR_ARG: return "arg";
    case INK_ERR_NOMEM: return "nomem";
    case INK_ERR_IO: return "io";
    case INK_ERR_TIMEOUT: return "timeout";
    case INK_ERR_NOT_FOUND: return "not_found";
    case INK_ERR_EXISTS: return "exists";
    case INK_ERR_RANGE: return "range";
    case INK_ERR_FORMAT: return "format";
    case INK_ERR_VERSION: return "version";
    case INK_ERR_CRC: return "crc";
    case INK_ERR_SIGNATURE: return "signature";
    case INK_ERR_ROLLBACK: return "rollback";
    case INK_ERR_DENIED: return "denied";
    case INK_ERR_BUSY: return "busy";
    case INK_ERR_STATE: return "state";
    case INK_ERR_OVERFLOW: return "overflow";
    case INK_ERR_UNSUPPORTED: return "unsupported";
    case INK_ERR_PATH: return "path";
    case INK_ERR_TEMP: return "temp";
    case INK_ERR_NAND: return "nand";
    case INK_ERR_WAKE_UNSUPPORTED: return "wake_unsupported";
    case INK_ERR_EOF: return "eof";
    case INK_ERR_EMPTY: return "empty";
    default: return "unknown";
    }
}

/* ---- 几何 ---- */

typedef struct {
    int16_t x;
    int16_t y;
} ink_point_t;

typedef struct {
    int16_t w;
    int16_t h;
} ink_size_t;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} ink_rect_t;

static inline INK_MAYBE_UNUSED bool ink_rect_is_empty(const ink_rect_t *r)
{
    return (r == NULL) || (r->w <= 0) || (r->h <= 0);
}

static inline INK_MAYBE_UNUSED int32_t ink_rect_area(const ink_rect_t *r)
{
    return ink_rect_is_empty(r) ? 0 : ((int32_t)r->w * (int32_t)r->h);
}

static inline INK_MAYBE_UNUSED ink_rect_t ink_rect_make(int16_t x, int16_t y, int16_t w, int16_t h)
{
    ink_rect_t r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}

static inline INK_MAYBE_UNUSED ink_rect_t ink_rect_union(const ink_rect_t *a, const ink_rect_t *b)
{
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    ink_rect_t r;

    if (ink_rect_is_empty(a)) {
        return *b;
    }
    if (ink_rect_is_empty(b)) {
        return *a;
    }
    x0 = (int16_t)INK_MIN(a->x, b->x);
    y0 = (int16_t)INK_MIN(a->y, b->y);
    x1 = (int16_t)INK_MAX((int32_t)a->x + a->w, (int32_t)b->x + b->w);
    y1 = (int16_t)INK_MAX((int32_t)a->y + a->h, (int32_t)b->y + b->h);
    r.x = x0;
    r.y = y0;
    r.w = (int16_t)(x1 - x0);
    r.h = (int16_t)(y1 - y0);
    return r;
}

static inline INK_MAYBE_UNUSED bool ink_rect_intersect(const ink_rect_t *a, const ink_rect_t *b,
                                                        ink_rect_t *out)
{
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;

    if (ink_rect_is_empty(a) || ink_rect_is_empty(b)) {
        return false;
    }
    x0 = INK_MAX(a->x, b->x);
    y0 = INK_MAX(a->y, b->y);
    x1 = INK_MIN((int32_t)a->x + a->w, (int32_t)b->x + b->w);
    y1 = INK_MIN((int32_t)a->y + a->h, (int32_t)b->y + b->h);
    if (x1 <= x0 || y1 <= y0) {
        return false;
    }
    if (out != NULL) {
        out->x = (int16_t)x0;
        out->y = (int16_t)y0;
        out->w = (int16_t)(x1 - x0);
        out->h = (int16_t)(y1 - y0);
    }
    return true;
}

static inline INK_MAYBE_UNUSED bool ink_rect_contains(const ink_rect_t *r, int16_t px, int16_t py)
{
    if (ink_rect_is_empty(r)) {
        return false;
    }
    return (px >= r->x) && (py >= r->y) && (px < (int16_t)(r->x + r->w)) &&
           (py < (int16_t)(r->y + r->h));
}

/* 两个矩形是否「相邻」：相交，或边贴边（含角贴角）。脏区合并用它判断，
 * 因为墨水屏局刷时把紧挨的两块合成一次刷新比两次更省时间。 */
static inline INK_MAYBE_UNUSED bool ink_rect_touch(const ink_rect_t *a, const ink_rect_t *b)
{
    int32_t ax1;
    int32_t ay1;
    int32_t bx1;
    int32_t by1;

    if (ink_rect_is_empty(a) || ink_rect_is_empty(b)) {
        return false;
    }
    ax1 = (int32_t)a->x + a->w;
    ay1 = (int32_t)a->y + a->h;
    bx1 = (int32_t)b->x + b->w;
    by1 = (int32_t)b->y + b->h;
    return (a->x <= bx1) && (b->x <= ax1) && (a->y <= by1) && (b->y <= ay1);
}

/* ---- 内存 / 字符串（freestanding 友好的自给版本） ---- */

static inline INK_MAYBE_UNUSED size_t ink_mem_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;

    for (i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    return n;
}

static inline INK_MAYBE_UNUSED size_t ink_mem_set(void *dst, uint8_t v, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    size_t i;

    for (i = 0; i < n; ++i) {
        d[i] = v;
    }
    return n;
}

/* 返回 0 表示前 n 字节相同，语义同 memcmp 的符号。 */
static inline INK_MAYBE_UNUSED int ink_mem_cmp(const void *a, const void *b, size_t n)
{
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    size_t i;

    for (i = 0; i < n; ++i) {
        if (pa[i] != pb[i]) {
            return (pa[i] < pb[i]) ? -1 : 1;
        }
    }
    return 0;
}

static inline INK_MAYBE_UNUSED size_t ink_str_len(const char *s)
{
    size_t n = 0;

    if (s == NULL) {
        return 0;
    }
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

static inline INK_MAYBE_UNUSED bool ink_str_eq(const char *a, const char *b)
{
    size_t i = 0;

    if ((a == NULL) || (b == NULL)) {
        return false;
    }
    while ((a[i] != '\0') && (b[i] != '\0')) {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

/* 带容量的拷贝：截断时返回 INK_ERR_OVERFLOW，绝不写越界（ADR-10）。 */
static inline INK_MAYBE_UNUSED ink_err_t ink_str_copy(char *dst, size_t cap, const char *src)
{
    size_t n;

    if ((dst == NULL) || (cap == 0u)) {
        return INK_ERR_ARG;
    }
    n = ink_str_len(src);
    if (n + 1u > cap) {
        dst[0] = '\0';
        return INK_ERR_OVERFLOW;
    }
    ink_mem_copy(dst, src, n);
    dst[n] = '\0';
    return INK_OK;
}

static inline INK_MAYBE_UNUSED bool ink_str_starts_with(const char *s, const char *prefix)
{
    size_t i = 0;

    if ((s == NULL) || (prefix == NULL)) {
        return false;
    }
    while (prefix[i] != '\0') {
        if (s[i] != prefix[i]) {
            return false;
        }
        ++i;
    }
    return true;
}

/* 无格式化的十进制输出，测试报告与日志都用它，避免引入 stdio。 */
static inline INK_MAYBE_UNUSED ink_err_t ink_u32_to_dec(uint32_t v, char *out, size_t cap)
{
    char tmp[11];
    size_t n = 0;
    size_t i;

    if ((out == NULL) || (cap == 0u)) {
        return INK_ERR_ARG;
    }
    if (v == 0u) {
        tmp[n++] = '0';
    }
    while (v > 0u) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    if (n + 1u > cap) {
        out[0] = '\0';
        return INK_ERR_OVERFLOW;
    }
    for (i = 0; i < n; ++i) {
        out[i] = tmp[n - 1u - i];
    }
    out[n] = '\0';
    return INK_OK;
}

#endif /* INK601_INK_TYPES_H */
