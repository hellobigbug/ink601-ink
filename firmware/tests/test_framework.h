/* test_framework.h —— 极简断言框架（不依赖 stdio）
 *
 * 为什么自己写：目标构建是 thumb-freestanding，没有 stdio.h；同一份测试代码
 * 未来要能在目标上跑（把 HAL 换成真板实现即可）。输出统一走 ink_log_write，
 * 数字格式化走 ink_types.h 的 ink_u32_to_dec —— 整个框架只依赖 stdint/stdbool。
 *
 * 用法：
 *   INK_TEST_BEGIN("crc32 已知向量");
 *   INK_CHECK(cond);
 *   INK_CHECK_EQ(a, b);
 *   INK_TEST_END();
 * 失败时打印行号与表达式；INK_CHECK_EQ 额外打印两边的值（按 int64 比较）。
 */
#ifndef INK601_TESTS_TEST_FRAMEWORK_H
#define INK601_TESTS_TEST_FRAMEWORK_H

#include "ink601/ink_types.h"
#include "ink601/ink_log.h"

void ink_test_begin(const char *name);
void ink_test_check(bool ok, const char *expr, int line);
void ink_test_check_eq(int64_t a, int64_t b, const char *ea, const char *eb, int line);
void ink_test_end(void);

uint32_t ink_test_total_cases(void);
uint32_t ink_test_failed_cases(void);
uint32_t ink_test_total_checks(void);
uint32_t ink_test_total_fails(void);

#define INK_TEST_BEGIN(name) ink_test_begin(name)
#define INK_CHECK(cond) ink_test_check((cond), #cond, __LINE__)
#define INK_CHECK_EQ(a, b) ink_test_check_eq((int64_t)(a), (int64_t)(b), #a, #b, __LINE__)
#define INK_TEST_END() ink_test_end()

#endif /* INK601_TESTS_TEST_FRAMEWORK_H */
