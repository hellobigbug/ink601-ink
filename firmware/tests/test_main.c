/* test_main.c —— 测试汇总入口
 *
 * 输出每个用例的 PASS/FAIL 与总计；有失败返回非 0（CI 直接看退出码即可）。
 * 全部断言实现在 test_svc.c / test_app.c，框架实现在本文件。
 */
#include "test_framework.h"
#include "test_all.h"
#include "ink601/hal/ink_hal.h"

static const char *s_case_name;
static uint32_t s_case_checks;
static uint32_t s_case_fails;
static uint32_t s_total_cases;
static uint32_t s_failed_cases;
static uint32_t s_total_checks;
static uint32_t s_total_fails;

/* 一行日志只发一次 ink_log_write：逐片段发会让每段都带一遍 [ink/I] 前缀，
 * 断言失败信息会被切成几十行，CI 日志没法读。 */
static char s_line[320];
static size_t s_line_len;

static void out_flush(void)
{
    if (s_line_len > 0u) {
        s_line[s_line_len] = '\0';
        ink_log_write(INK_LOG_INFO, "%s", s_line);
        s_line_len = 0u;
    }
}

static void out(const char *s)
{
    if (s == NULL) {
        s = "(null)";
    }
    while (*s != '\0') {
        if (*s == '\n') {
            if (s_line_len + 1u < sizeof(s_line)) {
                s_line[s_line_len++] = '\n';
            }
            out_flush();
        } else if (s_line_len + 2u < sizeof(s_line)) {
            s_line[s_line_len++] = *s;
        }
        ++s;
    }
}

static void out_u32(uint32_t v)
{
    char buf[16];

    (void)ink_u32_to_dec(v, buf, sizeof(buf));
    out(buf);
}

static void out_i64(int64_t v)
{
    char buf[24];
    uint64_t u;
    size_t n = 0u;

    if (v < 0) {
        buf[n++] = '-';
        u = (uint64_t)(-v);
    } else {
        u = (uint64_t)v;
    }
    {
        char tmp[21];
        size_t k = 0u;
        size_t i;
        do {
            tmp[k++] = (char)('0' + (u % 10u));
            u /= 10u;
        } while (u > 0u);
        for (i = 0u; i < k; ++i) {
            buf[n + i] = tmp[k - 1u - i];
        }
        n += k;
    }
    buf[n] = '\0';
    out(buf);
}

void ink_test_begin(const char *name)
{
    s_case_name = name;
    s_case_checks = 0u;
    s_case_fails = 0u;
    s_total_cases++;
    out("[ CASE ] ");
    out(name);
    out("\n");
}

void ink_test_check(bool ok, const char *expr, int line)
{
    s_case_checks++;
    s_total_checks++;
    if (ok) {
        return;
    }
    s_case_fails++;
    s_total_fails++;
    out("    FAIL line ");
    out_i64((int64_t)line);
    out(": ");
    out(expr);
    out("\n");
}

void ink_test_check_eq(int64_t a, int64_t b, const char *ea, const char *eb, int line)
{
    s_case_checks++;
    s_total_checks++;
    if (a == b) {
        return;
    }
    s_case_fails++;
    s_total_fails++;
    out("    FAIL line ");
    out_i64((int64_t)line);
    out(": ");
    out(ea);
    out(" != ");
    out(eb);
    out("   got ");
    out_i64(a);
    out(" want ");
    out_i64(b);
    out("\n");
}

void ink_test_end(void)
{
    out(s_case_fails == 0u ? "    PASS  " : "    FAIL  ");
    out(s_case_name);
    out("  checks=");
    out_u32(s_case_checks);
    out(" fails=");
    out_u32(s_case_fails);
    out("\n");
    if (s_case_fails != 0u) {
        s_failed_cases++;
    }
}

uint32_t ink_test_total_cases(void)
{
    return s_total_cases;
}

uint32_t ink_test_failed_cases(void)
{
    return s_failed_cases;
}

uint32_t ink_test_total_checks(void)
{
    return s_total_checks;
}

uint32_t ink_test_total_fails(void)
{
    return s_total_fails;
}

int main(void)
{
    ink_hal_init();

    out("=== INK601 host unit tests ===\n");
    ink_test_run_crc();
    ink_test_run_waveform();
    ink_test_run_ghost();
    ink_test_run_utf8();
    ink_test_run_kinsoku();
    ink_test_run_layout();
    ink_test_run_canvas();
    ink_test_run_nvm();
    ink_test_run_meta();
    ink_test_run_fs();
    ink_test_run_power();
    ink_test_run_battery();
    ink_test_run_frontlight();
    ink_test_run_sec();
    ink_test_run_theme();
    ink_test_run_calc();
    ink_test_run_calendar();
    ink_test_run_library();
    ink_test_run_reader();
    ink_test_run_app_table();
    /* ADR-17~23 放在启动冒烟之前：冒烟会整体重置主机 HAL，
     * 而 ADR-23 的备份用例依赖 fs / nvm 的内存表状态。 */
    ink_test_run_adr20();
    ink_test_run_adr17();
    ink_test_run_adr18();
    ink_test_run_adr21();
    ink_test_run_adr22();
    ink_test_run_adr19();
    ink_test_run_adr23();
    /* 救砖通道 INKF：纯解析 + 验签关卡，不依赖 fs / nvm 的内存表状态。 */
    ink_test_run_rescue();
    /* 启动冒烟放最后：它会整体重置主机 HAL（NAND 窗口 / I2C 寄存器 / 时钟），
     * 放在前面会把其它用例注入的硬件状态抹掉。 */
    ink_test_run_boot_smoke();

    out("\n=== total ===\n");
    out("cases=");
    out_u32(s_total_cases);
    out(" failed_cases=");
    out_u32(s_failed_cases);
    out(" checks=");
    out_u32(s_total_checks);
    out(" fails=");
    out_u32(s_total_fails);
    out("\n");
    out((s_total_fails == 0u) ? "RESULT: ALL PASS\n" : "RESULT: FAILURES\n");
    out_flush();
    return (s_total_fails == 0u) ? 0 : 1;
}
