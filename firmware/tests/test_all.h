/* test_all.h —— 测试分组入口声明
 *
 * 分组而不是塞进一个文件：svc 层（CRC / 波形 / 残影 / 排版 / 存储 / 电源 / 电池 /
 * 前光 / 安全）与 app 层（计算器 / 日历 / 书架 / 阅读器 / 应用表 / 启动冒烟）
 * 关注点不同，合在一个 800 行的文件里既难读也容易让「谁在测谁」变模糊。
 */
#ifndef INK601_TESTS_TEST_ALL_H
#define INK601_TESTS_TEST_ALL_H

void ink_test_run_crc(void);
void ink_test_run_waveform(void);
void ink_test_run_ghost(void);
void ink_test_run_utf8(void);
void ink_test_run_kinsoku(void);
void ink_test_run_layout(void);
void ink_test_run_canvas(void);
void ink_test_run_nvm(void);
void ink_test_run_meta(void);
void ink_test_run_fs(void);
void ink_test_run_power(void);
void ink_test_run_battery(void);
void ink_test_run_frontlight(void);
void ink_test_run_sec(void);

/* ADR-11 修订版色板（tests/test_theme.c）。 */
void ink_test_run_theme(void);

/* 救砖通道 INKF（tests/test_rescue.c）。 */
void ink_test_run_rescue(void);

void ink_test_run_calc(void);
void ink_test_run_calendar(void);
void ink_test_run_library(void);
void ink_test_run_reader(void);
void ink_test_run_app_table(void);
void ink_test_run_boot_smoke(void);

/* ADR-17 ~ ADR-23（tests/test_adr.c）。 */
void ink_test_run_adr20(void);
void ink_test_run_adr17(void);
void ink_test_run_adr18(void);
void ink_test_run_adr21(void);
void ink_test_run_adr22(void);
void ink_test_run_adr19(void);
void ink_test_run_adr23(void);

#endif /* INK601_TESTS_TEST_ALL_H */
