/* svc_text.c —— UTF-8 解码、归一化、脚本分段、禁则字符集（ADR-05）
 *
 * 解码器严格拒绝：超长编码、代理对（U+D800..U+DFFF）、孤立后续字节、
 * 超过 U+10FFFF 的码点。为什么要严格：书籍文件是用户导入的任意字节流，
 * 一个宽松解码器会把损坏字节解成「看起来正常」的乱码并写进排版缓存，
 * 用户只会看到一页错字而无法定位到导入环节。
 */
#include "ink601/svc/ink_svc_text.h"

static bool is_cont(uint8_t b)
{
    return (b & 0xC0u) == 0x80u;
}

ink_err_t ink_utf8_decode(const uint8_t *s, size_t len, size_t *io_off, uint32_t *out_cp)
{
    size_t off;
    uint8_t b0;
    uint32_t cp;
    uint32_t need;
    uint32_t i;

    if ((s == NULL) || (io_off == NULL) || (out_cp == NULL)) {
        return INK_ERR_ARG;
    }
    off = *io_off;
    if (off >= len) {
        return INK_ERR_EOF;
    }
    b0 = s[off];

    if (b0 < 0x80u) {
        *out_cp = b0;
        *io_off = off + 1u;
        return INK_OK;
    }
    if ((b0 == 0xC0u) || (b0 == 0xC1u) || (b0 >= 0xF5u)) {
        /* C0/C1 是超长编码，F5+ 超出 Unicode 范围。 */
        *io_off = off + 1u;
        return INK_ERR_FORMAT;
    }
    if ((b0 >= 0xC2u) && (b0 <= 0xDFu)) {
        need = 1u;
        cp = (uint32_t)(b0 & 0x1Fu);
    } else if ((b0 >= 0xE0u) && (b0 <= 0xEFu)) {
        need = 2u;
        cp = (uint32_t)(b0 & 0x0Fu);
    } else if ((b0 >= 0xF0u) && (b0 <= 0xF4u)) {
        need = 3u;
        cp = (uint32_t)(b0 & 0x07u);
    } else {
        /* 0x80..0xBF 孤立后续字节，或 0xF8..0xFF 的非法首字节。 */
        *io_off = off + 1u;
        return INK_ERR_FORMAT;
    }

    if ((off + need) >= len) {
        /* 后续字节不完整（需要 off+1 .. off+need 全部在范围内）。 */
        *io_off = off + 1u;
        return INK_ERR_FORMAT;
    }
    for (i = 1u; i <= need; ++i) {
        uint8_t b = s[off + i];
        if (!is_cont(b)) {
            *io_off = off + 1u;
            return INK_ERR_FORMAT;
        }
        /* E0 的第二字节必须 >= A0（拒绝超长），ED 的第二字节必须 <= 9F（拒绝代理对）。 */
        if ((i == 1u) && (b0 == 0xE0u) && (b < 0xA0u)) {
            *io_off = off + 1u;
            return INK_ERR_FORMAT;
        }
        if ((i == 1u) && (b0 == 0xEDu) && (b > 0x9Fu)) {
            *io_off = off + 1u;
            return INK_ERR_FORMAT;
        }
        if ((i == 1u) && (b0 == 0xF0u) && (b < 0x90u)) {
            *io_off = off + 1u;
            return INK_ERR_FORMAT;
        }
        if ((i == 1u) && (b0 == 0xF4u) && (b > 0x8Fu)) {
            *io_off = off + 1u;
            return INK_ERR_FORMAT;
        }
        cp = (cp << 6) | (uint32_t)(b & 0x3Fu);
    }
    *out_cp = cp;
    *io_off = off + need + 1u;
    return INK_OK;
}

size_t ink_utf8_decode_all(const uint8_t *s, size_t len, uint32_t *out, size_t max_out)
{
    size_t off = 0;
    size_t n = 0;

    if ((s == NULL) || (out == NULL)) {
        return 0;
    }
    while ((off < len) && (n < max_out)) {
        uint32_t cp = 0;
        size_t before = off;
        if (ink_utf8_decode(s, len, &off, &cp) != INK_OK) {
            if (off == before) {
                ++off; /* 防御：解码器必须推进，否则死循环 */
            }
            continue;
        }
        out[n++] = cp;
    }
    return n;
}

size_t ink_utf8_encode(uint32_t cp, char *out, size_t cap)
{
    if (out == NULL) {
        return 0;
    }
    if (cp < 0x80u) {
        if (cap < 1u) {
            return 0;
        }
        out[0] = (char)cp;
        return 1u;
    }
    if (cp < 0x800u) {
        if (cap < 2u) {
            return 0;
        }
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        if (cap < 3u) {
            return 0;
        }
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    if (cp <= 0x10FFFFu) {
        if (cap < 4u) {
            return 0;
        }
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4u;
    }
    return 0;
}

size_t ink_utf8_validate(const uint8_t *s, size_t len)
{
    size_t off = 0;

    if (s == NULL) {
        return 0;
    }
    while (off < len) {
        uint32_t cp = 0;
        size_t before = off;
        if (ink_utf8_decode(s, len, &off, &cp) != INK_OK) {
            return before;
        }
    }
    return len;
}

size_t ink_text_strip_bom(const uint8_t *s, size_t len)
{
    if ((s != NULL) && (len >= 3u) && (s[0] == 0xEFu) && (s[1] == 0xBBu) && (s[2] == 0xBFu)) {
        return 3u;
    }
    return 0u;
}

size_t ink_text_normalize_crlf(const uint8_t *src, size_t len, uint8_t *dst, size_t cap)
{
    size_t i;
    size_t n = 0;

    if ((src == NULL) || (dst == NULL)) {
        return 0;
    }
    for (i = 0; i < len; ++i) {
        uint8_t c = src[i];
        if (c == 0x0Du) {
            /* CRLF 与孤立 CR 都归一成 LF：Windows 编辑过的 TXT 最常见。 */
            if ((i + 1u) < len && (src[i + 1u] == 0x0Au)) {
                ++i;
            }
            c = 0x0Au;
        }
        if (n >= cap) {
            return 0;
        }
        dst[n++] = c;
    }
    return n;
}

bool ink_is_space(uint32_t cp)
{
    return (cp == 0x20u) || (cp == 0x09u) || (cp == 0x0Au) || (cp == 0x0Du) || (cp == 0x3000u) ||
           (cp == 0xA0u);
}

static bool is_han(uint32_t cp)
{
    return ((cp >= 0x4E00u) && (cp <= 0x9FFFu)) || ((cp >= 0x3400u) && (cp <= 0x4DBFu)) ||
           ((cp >= 0xF900u) && (cp <= 0xFAFFu)) || ((cp >= 0x20000u) && (cp <= 0x2A6DFu));
}

static bool is_kana(uint32_t cp)
{
    return (cp >= 0x3040u) && (cp <= 0x30FFu);
}

static bool is_latin(uint32_t cp)
{
    return ((cp >= 'A') && (cp <= 'Z')) || ((cp >= 'a') && (cp <= 'z')) ||
           ((cp >= 0x00C0u) && (cp <= 0x024Fu)) || ((cp >= 0x0400u) && (cp <= 0x04FFu));
}

static bool is_punct(uint32_t cp)
{
    if ((cp >= 0x21u) && (cp <= 0x2Fu)) {
        return true;
    }
    if ((cp >= 0x3Au) && (cp <= 0x40u)) {
        return true;
    }
    if ((cp >= 0x5Bu) && (cp <= 0x60u)) {
        return true;
    }
    if ((cp >= 0x7Bu) && (cp <= 0x7Eu)) {
        return true;
    }
    if ((cp >= 0x3001u) && (cp <= 0x303Fu)) {
        return true;
    }
    if ((cp >= 0xFF01u) && (cp <= 0xFF0Fu)) {
        return true;
    }
    if ((cp >= 0xFF1Au) && (cp <= 0xFF20u)) {
        return true;
    }
    if ((cp >= 0xFF3Bu) && (cp <= 0xFF40u)) {
        return true;
    }
    if ((cp >= 0xFF5Bu) && (cp <= 0xFF65u)) {
        return true;
    }
    return false;
}

ink_script_t ink_script_of(uint32_t cp)
{
    if (ink_is_space(cp)) {
        return INK_SCRIPT_SPACE;
    }
    if ((cp >= '0') && (cp <= '9')) {
        return INK_SCRIPT_DIGIT;
    }
    if (is_han(cp)) {
        return INK_SCRIPT_HAN;
    }
    if (is_kana(cp)) {
        return INK_SCRIPT_KANA;
    }
    if (is_latin(cp)) {
        return INK_SCRIPT_LATIN;
    }
    if (is_punct(cp)) {
        return INK_SCRIPT_PUNCT;
    }
    return INK_SCRIPT_UNKNOWN;
}

bool ink_is_wide(uint32_t cp)
{
    if (is_han(cp) || is_kana(cp)) {
        return true;
    }
    if ((cp >= 0x3000u) && (cp <= 0x303Fu)) {
        return true;
    }
    if ((cp >= 0xFF00u) && (cp <= 0xFFEFu)) {
        return true;
    }
    if ((cp >= 0x2E80u) && (cp <= 0x2FFFu)) {
        return true;
    }
    return false;
}

bool ink_is_breakable_between(uint32_t prev_cp, uint32_t next_cp)
{
    if (ink_is_space(prev_cp) || ink_is_space(next_cp)) {
        return true;
    }
    /* 宽字符两侧都可以断；拉丁词内部不断（只能靠空格或连字符）。 */
    if (ink_is_wide(prev_cp) || ink_is_wide(next_cp)) {
        return true;
    }
    if ((prev_cp == '-') || (prev_cp == 0x2010u)) {
        return true;
    }
    return false;
}

/* 行首禁则（不能出现在行首）。
 *
 * 原厂用**位掩码**判定，掩码位序 = 字符相对区间首的偏移。三段掩码逐位展开：
 *   0x05515403 @ U+3001..U+301B → 、 。 》 」 』 】 〕 〗 〙 〛
 *   0x46002943 @ U+0021..U+003F → ! " ' ) , . : ; ?
 *   0x46002901 @ U+FF01..U+FF1F → ！ ） ， ． ： ； ？
 * 另有三个逐个比较的字符：] } ”。
 *
 * 注意 ASCII 与全角两段都是**稀疏**掩码，只含标点。早期按「整段区间」实现
 * 会把 '0'..'9'、'#'、'$' 等一并判成行首禁则，数字被强行挤回上一行、
 * 行尾留下大片空白。区间是载体，掩码才是禁则集。 */
bool ink_kinsoku_no_line_start(uint32_t cp)
{
    static const uint32_t k_set[] = {
        /* U+3001..U+301B（掩码 0x05515403） */
        0x3001u, 0x3002u, 0x300Bu, 0x300Du, 0x300Fu, 0x3011u, 0x3015u, 0x3017u, 0x3019u, 0x301Bu,
        /* U+0021..U+003F（掩码 0x46002943） */
        0x0021u, 0x0022u, 0x0027u, 0x0029u, 0x002Cu, 0x002Eu, 0x003Au, 0x003Bu, 0x003Fu,
        /* U+FF01..U+FF1F（掩码 0x46002901） */
        0xFF01u, 0xFF09u, 0xFF0Cu, 0xFF0Eu, 0xFF1Au, 0xFF1Bu, 0xFF1Fu,
        /* 逐个比较 */
        0x005Du, 0x007Du, 0x201Du
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)INK_ARRAY_SIZE(k_set); ++i) {
        if (k_set[i] == cp) {
            return true;
        }
    }
    return false;
}

/* 行尾禁则（不能出现在行尾）。
 *   0x00015455 @ U+300A..U+301A → 《 「 『 【 〔 〖 〘 〚
 * 另有逐个比较的： " [ { “ （
 *
 * 早期按整段 0x300A..0x301A 实现，会把 》 〉 」 』 】 〕 这些**收尾括号**也判成
 * 行尾禁则 —— 它们本该禁止出现在行首，放到行尾反而是正确排版。 */
bool ink_kinsoku_no_line_end(uint32_t cp)
{
    static const uint32_t k_set[] = {
        /* U+300A..U+301A（掩码 0x00015455） */
        0x300Au, 0x300Cu, 0x300Eu, 0x3010u, 0x3014u, 0x3016u, 0x3018u, 0x301Au,
        /* 逐个比较 */
        0x0022u, 0x005Bu, 0x007Bu, 0x201Cu, 0xFF08u
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)INK_ARRAY_SIZE(k_set); ++i) {
        if (k_set[i] == cp) {
            return true;
        }
    }
    return false;
}
