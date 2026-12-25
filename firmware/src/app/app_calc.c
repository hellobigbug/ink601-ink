/* app_calc.c —— 计算器表达式求值（ink_app_small.h 的实现之一）
 *
 * 为什么单独成文件：求值器是一个自洽的 ~300 行状态机（两个显式栈 + 归约规则），
 * 和日历/统计/壁纸/看图那些「几行就能说完」的纯函数不是一个量级；
 * 混在一个文件里会让「哪些东西值得单独单测」变得模糊。
 *
 * 定点 6 位小数（micro）。选 shunting-yard 而不是递归下降：递归下降的「栈深」
 * 由输入决定，一个「((((((...」就能把 GUI 线程的 16 KB 栈打穿；显式栈可以硬性拒绝。
 */
#include "ink601/app/ink_app_small.h"
#include "ink601/ink_log.h"

#define CALC_STACK 32u
#define CALC_MICRO 1000000LL
#define CALC_ABS_MAX 1000000000000LL /* 1e12：结果超过它就报溢出，而不是回绕 */

typedef struct {
    int64_t v[CALC_STACK];
    uint8_t nv;
    char op[CALC_STACK];
    uint8_t nop;
} calc_ctx_t;

static int calc_prec(char op)
{
    if (op == 'u') {
        return 3; /* 一元负号必须比 * / 高，否则 -2*3 的归约顺序会错 */
    }
    if ((op == '*') || (op == '/') || (op == '%')) {
        return 2;
    }
    if ((op == '+') || (op == '-')) {
        return 1;
    }
    return 0;
}

static bool calc_mul_overflow(int64_t a, int64_t b)
{
    int64_t aa = (a < 0) ? -a : a;
    int64_t bb = (b < 0) ? -b : b;

    if ((aa == 0) || (bb == 0)) {
        return false;
    }
    /* 用除法反查而不是先乘后判：先乘一旦溢出就是 UB，结果不可预测。 */
    return aa > (INT64_MAX / bb);
}

static ink_err_t calc_apply(calc_ctx_t *c, char op)
{
    int64_t a;
    int64_t b;
    int64_t r;

    if (op == 'u') {
        if (c->nv < 1u) {
            return INK_ERR_FORMAT;
        }
        c->v[c->nv - 1u] = -c->v[c->nv - 1u];
        return INK_OK;
    }
    if (c->nv < 2u) {
        return INK_ERR_FORMAT;
    }
    b = c->v[--c->nv];
    a = c->v[--c->nv];
    switch (op) {
    case '+':
        r = a + b;
        break;
    case '-':
        r = a - b;
        break;
    case '*':
        if (calc_mul_overflow(a, b)) {
            return INK_ERR_OVERFLOW;
        }
        r = (a * b) / CALC_MICRO;
        break;
    case '/':
        if (b == 0) {
            return INK_ERR_RANGE; /* 除零：明确报错，不返回 0 假装成功 */
        }
        if ((a > (INT64_MAX / CALC_MICRO)) || (a < (-(INT64_MAX / CALC_MICRO)))) {
            return INK_ERR_OVERFLOW;
        }
        r = (a * CALC_MICRO) / b;
        break;
    case '%':
        if (b == 0) {
            return INK_ERR_RANGE;
        }
        r = a % b; /* micro 取模：10 % 3 = 1.0，符合整数直觉 */
        break;
    default:
        return INK_ERR_FORMAT;
    }
    if ((r > CALC_ABS_MAX) || (r < -CALC_ABS_MAX)) {
        return INK_ERR_OVERFLOW;
    }
    c->v[c->nv++] = r;
    return INK_OK;
}

/* 弹出并应用算符，直到遇到左括号或优先级低于 min_prec 的算符。
 * 三处「归约」共用一份实现，避免同一个 while 抄三遍后漏改一处。 */
static ink_err_t calc_drain(calc_ctx_t *c, int min_prec)
{
    while ((c->nop > 0u) && (c->op[c->nop - 1u] != '(') &&
           (calc_prec(c->op[c->nop - 1u]) >= min_prec)) {
        ink_err_t err = calc_apply(c, c->op[--c->nop]);
        if (err != INK_OK) {
            return err;
        }
    }
    return INK_OK;
}

static ink_err_t calc_number(const char *s, size_t len, size_t *io, int64_t *out)
{
    int64_t ip = 0;
    int64_t fp = 0;
    uint8_t fd = 0u;
    bool dot = false;
    bool any = false;
    size_t i = *io;

    while (i < len) {
        char c = s[i];
        if ((c >= '0') && (c <= '9')) {
            any = true;
            if (!dot) {
                if (ip > (CALC_ABS_MAX / 100LL)) {
                    return INK_ERR_OVERFLOW;
                }
                ip = (ip * 10) + (int64_t)(c - '0');
            } else if (fd < 6u) {
                fp = (fp * 10) + (int64_t)(c - '0');
                ++fd;
            }
            /* 第 7 位起的小数直接截断：显示精度就是 6 位，多存只会带来舍入争议。 */
            ++i;
        } else if ((c == '.') && !dot) {
            dot = true;
            ++i;
        } else {
            break;
        }
    }
    if (!any) {
        return INK_ERR_FORMAT;
    }
    for (; fd < 6u; ++fd) {
        fp *= 10;
    }
    *out = (ip * CALC_MICRO) + fp;
    if (*out > CALC_ABS_MAX) {
        return INK_ERR_OVERFLOW;
    }
    *io = i;
    return INK_OK;
}

ink_err_t ink_calc_eval(const char *expr, int64_t *out_micro)
{
    calc_ctx_t c;
    size_t i = 0u;
    size_t len;
    bool expect_operand = true;
    ink_err_t err;

    if ((expr == NULL) || (out_micro == NULL)) {
        return INK_ERR_ARG;
    }
    len = ink_str_len(expr);
    c.nv = 0u;
    c.nop = 0u;

    while (i < len) {
        char ch = expr[i];
        if ((ch == ' ') || (ch == '\t')) {
            ++i;
        } else if (((ch >= '0') && (ch <= '9')) || (ch == '.')) {
            int64_t v = 0;
            if (!expect_operand) {
                return INK_ERR_FORMAT; /* 「1 2」：两个操作数之间没有算符 */
            }
            if (c.nv >= CALC_STACK) {
                return INK_ERR_OVERFLOW;
            }
            err = calc_number(expr, len, &i, &v);
            if (err != INK_OK) {
                return err;
            }
            c.v[c.nv++] = v;
            expect_operand = false;
        } else if (ch == '(') {
            if (!expect_operand) {
                return INK_ERR_FORMAT; /* 「1(」 */
            }
            if (c.nop >= CALC_STACK) {
                return INK_ERR_OVERFLOW;
            }
            c.op[c.nop++] = '(';
            ++i;
        } else if (ch == ')') {
            if (expect_operand) {
                return INK_ERR_FORMAT; /* 「()」或「1+)」 */
            }
            err = calc_drain(&c, 0);
            if (err != INK_OK) {
                return err;
            }
            if (c.nop == 0u) {
                return INK_ERR_FORMAT; /* 右括号没有配对的左括号 */
            }
            --c.nop;
            ++i;
            expect_operand = false;
        } else if ((ch == '+') || (ch == '-') || (ch == '*') || (ch == '/') || (ch == '%')) {
            if (expect_operand) {
                if (ch == '+') {
                    ++i; /* 一元正号直接吃掉 */
                    continue;
                }
                if (ch == '-') {
                    if (c.nop >= CALC_STACK) {
                        return INK_ERR_OVERFLOW;
                    }
                    c.op[c.nop++] = 'u';
                    ++i;
                    continue;
                }
                return INK_ERR_FORMAT;
            }
            err = calc_drain(&c, calc_prec(ch));
            if (err != INK_OK) {
                return err;
            }
            if (c.nop >= CALC_STACK) {
                return INK_ERR_OVERFLOW;
            }
            c.op[c.nop++] = ch;
            ++i;
            expect_operand = true;
        } else {
            return INK_ERR_FORMAT;
        }
    }

    err = calc_drain(&c, 0);
    if (err != INK_OK) {
        return err;
    }
    if (c.nop != 0u) {
        return INK_ERR_FORMAT; /* 剩下的只可能是没配对的左括号 */
    }
    if (expect_operand || (c.nv != 1u)) {
        return INK_ERR_FORMAT; /* 空表达式 / 以算符结尾 */
    }
    *out_micro = c.v[0];
    return INK_OK;
}

static size_t u64_to_dec(uint64_t v, char *out)
{
    char tmp[21];
    size_t n = 0u;
    size_t i;

    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v > 0u);
    for (i = 0u; i < n; ++i) {
        out[i] = tmp[n - 1u - i];
    }
    return n;
}

ink_err_t ink_calc_format(int64_t micro, char *out, size_t cap)
{
    uint64_t u;
    uint64_t ip;
    uint32_t fp;
    size_t n = 0u;
    uint8_t d;
    uint8_t keep = 6u;

    if ((out == NULL) || (cap == 0u)) {
        return INK_ERR_ARG;
    }
    u = (micro < 0) ? (uint64_t)(-micro) : (uint64_t)micro;
    ip = u / (uint64_t)CALC_MICRO;
    fp = (uint32_t)(u % (uint64_t)CALC_MICRO);
    if ((micro < 0) && ((ip != 0u) || (fp != 0u))) {
        if (cap < 2u) {
            return INK_ERR_OVERFLOW;
        }
        out[n++] = '-'; /* 负零不输出负号：-0 看起来像 bug */
    }
    if ((n + 22u) > cap) {
        return INK_ERR_OVERFLOW;
    }
    n += u64_to_dec(ip, out + n);
    if (fp == 0u) {
        out[n] = '\0';
        return INK_OK;
    }
    /* 小数部分固定 6 位写出再裁掉尾部 0：2.500000 → 2.5，
     * 避免出现「2.500000」这种一看就不像计算器输出的字符串。 */
    if ((n + 8u) > cap) {
        return INK_ERR_OVERFLOW;
    }
    out[n++] = '.';
    while ((keep > 1u) && ((fp % 10u) == 0u)) {
        fp /= 10u;
        --keep;
    }
    for (d = keep; d > 0u; --d) {
        out[n + (size_t)(d - 1u)] = (char)('0' + (fp % 10u));
        fp /= 10u;
    }
    n += (size_t)keep;
    out[n] = '\0';
    return INK_OK;
}
