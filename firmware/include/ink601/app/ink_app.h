/* ink_app.h —— 静态应用表（ADR-12）
 *
 * 应用静态链接进固件，没有 dlopen/dlsym/.so（ADR-10 + P4）。
 * 编译期表的好处：启动时不需要遍历文件系统、不需要签名校验、
 * 不存在「缺失放行」这类攻击面（原厂 3 处）。
 */
#ifndef INK601_APP_INK_APP_H
#define INK601_APP_INK_APP_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/ui/ink_ui_scene.h"

#define INK_APP_FLAG_KEEP_ALIVE (1u << 0)   /* 退到后台仍保留场景状态 */
#define INK_APP_FLAG_NO_SLEEP (1u << 1)     /* 运行时禁止进入低功耗（OTA / 传书） */
#define INK_APP_FLAG_FULL_REFRESH (1u << 2) /* 进入时强制整屏全刷 */

typedef struct ink_app_ctx {
    ink_scene_stack_t scenes;
    const struct ink_app_def *app;
    void *app_priv;
    uint32_t tick_ms;
    bool night_mode;
    bool ble_connected;
} ink_app_ctx_t;

typedef struct ink_app_def {
    const char *id; /* "reader" / "library" / ... */
    const char *title;
    uint8_t icon_id;
    uint8_t flags;
    ink_scene_t *(*create)(ink_app_ctx_t *ctx);
} ink_app_def_t;

extern const ink_app_def_t g_ink_app_table[];
extern const uint8_t g_ink_app_table_count;

const ink_app_def_t *ink_app_find(const char *id);
const ink_app_def_t *ink_app_at(uint8_t idx);

void ink_app_ctx_init(ink_app_ctx_t *ctx);
/* 启动应用：创建场景并压栈。 */
ink_err_t ink_app_launch(ink_app_ctx_t *ctx, const char *id);
/* 退出当前应用，回到上一个应用或书架。 */
void ink_app_exit(ink_app_ctx_t *ctx);

#endif /* INK601_APP_INK_APP_H */
