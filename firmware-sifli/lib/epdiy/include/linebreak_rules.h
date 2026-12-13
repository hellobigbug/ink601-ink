#pragma once
/* 中文避头尾：决定两个字符之间能否断行。纯函数，可在 PC 上单独测试。 */

static inline int lb_cjk_like(unsigned int c)
{
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) ||
           (c >= 0x3000 && c <= 0x303F) || (c >= 0x2018 && c <= 0x201F) ||
           c == 0x2014 || c == 0x2026 || (c >= 0xFE10 && c <= 0xFE19) ||
           (c >= 0xFE30 && c <= 0xFE31) || (c >= 0xFE50 && c <= 0xFE52);
}

/* 不能出现在行首 */
static inline int lb_no_start(unsigned int c)
{
    if (c == ' ' || c == '\r' || c == '\n' || c == 0x3000 || c == 0x00A0) return 1;
    switch (c) {
        case ',': case '.': case ';': case ':': case '!': case '?':
        case ')': case ']': case '}': case '%': case 0x2030: case 0x2032: case 0x2033:
        case 0x00B0: case 0x2103: case 0x2019: case 0x201D: case 0x2026:
        case 0x3001: case 0x3002: case 0x3009: case 0x300B: case 0x300D: case 0x300F:
        case 0x3011: case 0x3015: case 0x3017: case 0x3019: case 0x301B: case 0x301E:
        case 0x301F: case 0xFE10: case 0xFE11: case 0xFE12: case 0xFE13: case 0xFE14:
        case 0xFE15: case 0xFE16: case 0xFE17: case 0xFE18: case 0xFE19: case 0xFE50:
        case 0xFE51: case 0xFE52: case 0xFF01: case 0xFF0C: case 0xFF0E: case 0xFF1A:
        case 0xFF1B: case 0xFF1F: case 0xFF09: case 0xFF3D: case 0xFF5D: case 0xFF61:
        case 0xFF63: case 0xFF65:
            return 1;
        default:
            return 0;
    }
}

/* 不能出现在行尾 */
static inline int lb_no_end(unsigned int c)
{
    switch (c) {
        case '(': case '[': case '{': case 0x2018: case 0x201C: case 0x00AB:
        case 0x3008: case 0x300A: case 0x300C: case 0x300E: case 0x3010: case 0x3014:
        case 0x3016: case 0x3018: case 0x301A: case 0x301D: case 0xFE10 + 32:
        case 0xFF08: case 0xFF3B: case 0xFF5B: case 0xFF62: case 0xFF64:
            return 1;
        default:
            return 0;
    }
}

/* 可悬挂在行尾（越出版心）的标点：墨迹都在字身左下角，悬挂后不碰屏幕右缘 */
static inline int lb_hangable(unsigned int c)
{
    switch (c) {
        case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E: case 0xFF1A:
        case 0xFF1B: case 0xFF01: case 0xFF1F: case 0xFE50: case 0xFE11:
        case 0xFE12: case 0xFE13: case 0xFE14: case 0xFE15: case 0xFE16:
            return 1;
        default:
            return 0;
    }
}

/* prev 与 cur 之间能否作为断点 */
static inline int lb_can_break_between(unsigned int prev, unsigned int cur)
{
    if (prev == 0) return 0;
    if (cur == ' ') return 0;                       /* 空格留在行尾 */
    if (lb_no_end(prev) || lb_no_start(cur)) return 0;
    if (prev == ' ' || prev == '\r' || prev == '\n') return 1;
    return lb_cjk_like(prev) || lb_cjk_like(cur);
}
