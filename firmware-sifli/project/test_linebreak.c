#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "linebreak_rules.h"

static uint32_t next_utf8(const unsigned char **p)
{
    unsigned char c = *(*p)++;
    if (c < 0x80) return c;
    int n = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : 3;
    uint32_t cp = c & (n == 1 ? 0x1F : n == 2 ? 0x0F : 0x07);
    while (n--) cp = (cp << 6) | (*(*p)++ & 0x3F);
    return cp;
}

static int fw(uint32_t cp) { return cp < 0x80 ? 10 : 30; }

/* 与 font_ft.c epd_get_fixed_width_words 相同的断行流程，测宽换成固定字宽 */
static int break_lines(const char *s, int width, char out[][256], int widths[])
{
    const unsigned char *p = (const unsigned char *)s, *start = p, *last = NULL, *prev_end = p;
    int last_w = 0, prev_w = 0, x = 0, n = 0;
    uint32_t c, prev = 0;
    for (;;) {
        const unsigned char *q = p;
        c = next_utf8(&p);
        if (c == 0) {
            int l = q - start; memcpy(out[n], start, l); out[n][l] = 0; widths[n] = x; return n + 1;
        }
        x += fw(c);
        if (lb_can_break_between(prev, c)) { last = prev_end; last_w = prev_w; }
        if (x > width) {
            if (lb_hangable(c) && prev_w > 0 && prev_w <= width) {
                last = p; last_w = x; prev_end = p; prev_w = x; prev = c;
                continue;
            }
            break;
        }
        prev_end = p; prev_w = x; prev = c;
    }
    {
        const unsigned char *e = last && last_w ? last : p;
        int w = last && last_w ? last_w : x, l = e - start;
        memcpy(out[n], start, l); out[n][l] = 0; widths[n] = w;
        int rest = break_lines((const char *)e, width, out + n + 1, widths + n + 1);
        return rest + 1;
    }
}

static int fails = 0;
static void check(const char *name, const char *s, int width, int nexp, const char *const *exp)
{
    char out[16][256]; int w[16];
    int n = break_lines(s, width, out, w);
    int ok = n == nexp;
    for (int i = 0; ok && i < n; i++) ok = strcmp(out[i], exp[i]) == 0;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) {
        fails++;
        for (int i = 0; i < n; i++) printf("    got[%d] w=%d \"%s\"\n", i, w[i], out[i]);
        for (int i = 0; i < nexp; i++) printf("    exp[%d] \"%s\"\n", i, exp[i]);
    }
}

static void rule(const char *name, int got, int exp)
{
    if (got != exp) { fails++; printf("FAIL rule %s: got %d exp %d\n", name, got, exp); }
}

int main(void)
{
    rule("no break before ascii period", lb_can_break_between('a', '.'), 0);
    rule("break after period", lb_can_break_between(0x3002, 0x597D), 1);
    rule("no break after opening quote", lb_can_break_between(0x201C, 0x597D), 0);
    rule("break after closing quote", lb_can_break_between(0x201D, 0x597D), 1);
    rule("no break before closing quote", lb_can_break_between(0x597D, 0x201D), 0);
    rule("no break before space", lb_can_break_between(0x597D, ' '), 0);
    rule("break after space", lb_can_break_between(' ', 0x597D), 1);
    rule("no break inside latin word", lb_can_break_between('a', 'b'), 0);
    rule("no break before closing bracket", lb_can_break_between(0x597D, 0xFF09), 0);

    check("comma hangs at line end", "一二三四五，六七", 150, 2, (const char *[]){"一二三四五，", "六七"});
    check("no comma at line start", "一二三四五六，七", 150, 2, (const char *[]){"一二三四五", "六，七"});
    check("opening quote not left at line end", "他说“好”吗然后走了", 90, 4, (const char *[]){"他说", "“好”", "吗然后", "走了"});
    check("opening bracket not left at line end", "这是（重要）的内容请记住", 180, 2, (const char *[]){"这是（重要）", "的内容请记住"});
    check("period+quote stay together", "一二三四。”五六七", 150, 3, (const char *[]){"一二三", "四。”五六", "七"});
    check("latin word kept whole", "这是test文字内容更多", 90, 4, (const char *[]){"这是", "test文", "字内容", "更多"});
    check("unbreakable token hard-breaks", "abcdefghijklmnopqrstuvwxyz", 100, 3, (const char *[]){"abcdefghijk", "lmnopqrstuv", "wxyz"});
    check("space stays at line end", "你好 世界 真好", 70, 3, (const char *[]){"你好 ", "世界 ", "真好"});
    printf("%d failures\n", fails);
    return fails != 0;
}
