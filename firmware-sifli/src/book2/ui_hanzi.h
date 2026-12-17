#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * BC-601 的内置 DroidSansFallback 已覆盖阅读所需汉字，因此不接上游的
 * 独立点阵补字库。保留符号供字体引擎的缺字分支编译，并始终返回“无补字”。
 */
#define UI_HANZI_RECORD 77
#define UI_HANZI_AA_RECORD 293

typedef struct {
    uint8_t *block;
    void *inflate;
    size_t cached;
    size_t bytes;
    bool valid;
} ui_hanzi_cache_t;

static inline bool ui_hanzi_has(uint32_t cp) {
    (void)cp;
    return false;
}

static inline bool ui_hanzi_get_aa_cached(ui_hanzi_cache_t *cache, uint32_t cp,
                                          uint8_t record[UI_HANZI_AA_RECORD]) {
    (void)cache;
    (void)cp;
    (void)record;
    return false;
}

static inline size_t ui_hanzi_cache_release(ui_hanzi_cache_t *cache) {
    (void)cache;
    return 0;
}
