#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * BC-601 的英文断词入口。
 *
 * 上游词典表属于单独授权的个人学习许可，未复制进本工程。这里保留
 * 与排版器一致的接口，默认不做音节拆分，让英文单词保持完整换行；
 * 超过行宽的单词仍由排版器做有界紧急折行。
 */
#define ENGLISH_HYPHEN_MAX 63u

static inline bool english_hyphen_points(const char *word, size_t length,
                                         uint8_t points[ENGLISH_HYPHEN_MAX + 1]) {
    (void)word;
    (void)length;
    (void)points;
    return false;
}
