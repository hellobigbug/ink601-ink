/* ink_log.h —— 日志
 *
 * 为什么不直接用 printf：目标构建是 freestanding，没有 stdio。
 * 统一走 ink_log_write()，主机实现打到 stdout，目标实现打到 UART / RTT。
 * 量产构建（INK_BUILD_RELEASE）把 INK_LOG_MAX 压到 0，宏全部展开成空，
 * 既不占代码也不占栈（ADR-10「量产构建不含 shell」）。
 */
#ifndef INK601_INK_LOG_H
#define INK601_INK_LOG_H

#include "ink601/ink_types.h"

typedef enum {
    INK_LOG_ERROR = 0,
    INK_LOG_WARN = 1,
    INK_LOG_INFO = 2,
    INK_LOG_DEBUG = 3
} ink_log_level_t;

#ifndef INK_LOG_MAX
#if defined(INK_BUILD_RELEASE)
#define INK_LOG_MAX 0
#else
#define INK_LOG_MAX 3
#endif
#endif

/* 实现在 hal 层（主机：stdout；目标：UART）。 */
void ink_log_write(int level, const char *fmt, ...) INK_PRINTF_LIKE(2, 3);

#if INK_LOG_MAX >= 0
#define INK_LOGE(...) ink_log_write(INK_LOG_ERROR, __VA_ARGS__)
#else
#define INK_LOGE(...) ((void)0)
#endif

#if INK_LOG_MAX >= 1
#define INK_LOGW(...) ink_log_write(INK_LOG_WARN, __VA_ARGS__)
#else
#define INK_LOGW(...) ((void)0)
#endif

#if INK_LOG_MAX >= 2
#define INK_LOGI(...) ink_log_write(INK_LOG_INFO, __VA_ARGS__)
#else
#define INK_LOGI(...) ((void)0)
#endif

#if INK_LOG_MAX >= 3
#define INK_LOGD(...) ink_log_write(INK_LOG_DEBUG, __VA_ARGS__)
#else
#define INK_LOGD(...) ((void)0)
#endif

#endif /* INK601_INK_LOG_H */
