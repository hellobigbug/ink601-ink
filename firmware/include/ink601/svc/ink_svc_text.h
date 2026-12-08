/* ink_svc_text.h —— UTF-8 解码、归一化、脚本分段、禁则字符集（ADR-05）
 *
 * 排版管线的第一段。这里全部是纯函数：输入字节流，输出码点序列与分类，
 * 不碰字体、不碰画布，因此可以在主机上被完整单测。
 */
#ifndef INK601_SVC_INK_SVC_TEXT_H
#define INK601_SVC_INK_SVC_TEXT_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_SCRIPT_UNKNOWN = 0,
    INK_SCRIPT_HAN = 1,     /* CJK 统一表意文字 */
    INK_SCRIPT_KANA = 2,    /* 平假名 / 片假名 */
    INK_SCRIPT_LATIN = 3,   /* 拉丁字母（含扩展拉丁、西里尔） */
    INK_SCRIPT_DIGIT = 4,
    INK_SCRIPT_PUNCT = 5,   /* 标点（含全角） */
    INK_SCRIPT_SPACE = 6
} ink_script_t;

/* 解一个码点。成功时 *io_off 前进已消费字节数并返回 INK_OK；
 * 非法序列返回 INK_ERR_FORMAT 且 *io_off 前进 1（保证调用方能继续推进，不死循环）。 */
ink_err_t ink_utf8_decode(const uint8_t *s, size_t len, size_t *io_off, uint32_t *out_cp);

/* 批量解码到码点数组。返回解出的码点数；遇到非法字节时跳过并继续
 * （文本里混进一个坏字节不应该让整章排不出来）。 */
size_t ink_utf8_decode_all(const uint8_t *s, size_t len, uint32_t *out, size_t max_out);

/* 编码：返回写入字节数，cap 不足返回 0。 */
size_t ink_utf8_encode(uint32_t cp, char *out, size_t cap);

/* 校验整段：返回首个非法字节偏移，全合法返回 len。 */
size_t ink_utf8_validate(const uint8_t *s, size_t len);

/* 剥离 UTF-8 BOM，返回新的起始偏移（0 或 3）。 */
size_t ink_text_strip_bom(const uint8_t *s, size_t len);

/* CRLF → LF 归一化。返回写入字节数；dst 容量不足返回 0。 */
size_t ink_text_normalize_crlf(const uint8_t *src, size_t len, uint8_t *dst, size_t cap);

/* 脚本分类。 */
ink_script_t ink_script_of(uint32_t cp);

/* 是否为「宽字符」（CJK / 全角），用于判断能否在任意位置断行。 */
bool ink_is_wide(uint32_t cp);
bool ink_is_space(uint32_t cp);
bool ink_is_breakable_between(uint32_t prev_cp, uint32_t next_cp);

/* ---- 禁则（原厂位掩码逐位展开后的真实字符集） ----
 * 三段掩码都是**稀疏**的：区间只是载体，掩码才是禁则集。
 *   行首禁则：U+3001..U+301B 掩码 0x05515403 → 、 。 》 」 』 】 〕 〗 〙 〛
 *             U+0021..U+003F 掩码 0x46002943 → ! " ' ) , . : ; ?
 *             U+FF01..U+FF1F 掩码 0x46002901 → ！ ） ， ． ： ； ？
 *             另加逐个比较： ] } ”
 *   行尾禁则：U+300A..U+301A 掩码 0x00015455 → 《 「 『 【 〔 〖 〘 〚
 *             另加逐个比较： " [ { “ （
 * 注意：ASCII 区间里**不含数字与 # $ ( 等符号**；收尾括号（》」』】〕）属于
 * 行首禁则，不属于行尾禁则。按整段区间实现会同时犯两个错。
 */
bool ink_kinsoku_no_line_start(uint32_t cp);
bool ink_kinsoku_no_line_end(uint32_t cp);

#endif /* INK601_SVC_INK_SVC_TEXT_H */
