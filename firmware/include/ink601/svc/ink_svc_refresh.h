/* ink_svc_refresh.h —— 分区残影预算与刷新决策（ADR-04）
 *
 * 模型：可视区切成 8×8 像素块，共 95×128 = 12160 块，每块一个 uint8_t 残影分 G。
 *   每次局刷后：G[b] = min(255, G[b] + Δ)，Δ = round(块平均灰度变化 * k_temp)
 *   每次全刷（整屏或区域）后：G[b] = 0
 *
 * 决策优先级：
 *   1. 强制全刷条件（反白/夜间、语言、字体族、唤醒首帧）→ FULL
 *   2. 脏区 max(G) ≥ G_FULL(96)                          → REGION_FULL
 *   3. 脏区 mean(G) ≥ G_MEAN(48)                         → REGION_FULL
 *   4. 距上次整屏全刷 ≥ N_FULL(64) 页                     → FULL
 *   5. 其他                                              → PARTIAL
 *   温度 < 5 °C 时 k_temp ×1.5（低温残影加重）
 *
 * 为什么取代「每 40 页全刷」：纯文字翻页时残影远未到需要全刷的程度（白闪一次
 * 纯属浪费），图片/漫画/局部高亮场景 40 页又根本不够。分区预算让「该刷的地方
 * 刷、不该刷的地方不闪」。
 */
#ifndef INK601_SVC_INK_SVC_REFRESH_H
#define INK601_SVC_INK_SVC_REFRESH_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"

typedef enum {
    INK_REFRESH_PARTIAL = 0,     /* 局刷：表 B（drv_str==3） */
    INK_REFRESH_REGION_FULL = 1, /* 区域全刷：脏区走表 A，其余走表 B */
    INK_REFRESH_FULL = 2         /* 整屏全刷：表 A（drv_str==2） */
} ink_refresh_mode_t;

/* 强制整屏全刷的原因位图（ADR-04 表格第一行）。 */
#define INK_HINT_INVERSE (1u << 0)     /* 反白 / 夜间模式切换 */
#define INK_HINT_LANGUAGE (1u << 1)    /* 语言切换 */
#define INK_HINT_FONT_FAMILY (1u << 2) /* 字体族切换 */
#define INK_HINT_WAKE_FIRST (1u << 3)  /* 唤醒首帧 */

typedef struct {
    uint8_t hints;       /* INK_HINT_* 位图，非 0 即强制整屏全刷 */
    int16_t temp_c;      /* 面板温度，决定 k_temp */
    uint8_t g_full;      /* 存 NVM，可调 */
    uint8_t g_mean;
    uint16_t n_full;     /* 页数阈值 */
} ink_refresh_req_t;

typedef struct {
    uint8_t g[INK_GHOST_BLOCKS];
    uint32_t pages_since_full;
    uint8_t g_full;
    uint8_t g_mean;
    uint16_t n_full;
} ink_ghost_t;

void ink_ghost_init(ink_ghost_t *g);
void ink_ghost_set_thresholds(ink_ghost_t *g, uint8_t g_full, uint8_t g_mean, uint16_t n_full);

/* 温度补偿系数（×10）：常温 10，低温（< 5 °C）15。纯函数。 */
uint8_t ink_ghost_k_temp_x10(int16_t temp_c);

/* Δ 计算：块平均灰度变化量(0..255) × k_temp/10，四舍五入，饱和到 255。纯函数。 */
uint8_t ink_ghost_delta(uint8_t mean_abs_delta, uint8_t k_temp_x10);

/* 累加：delta_map 是「每块一个平均灰度变化量」，顺序为行优先。
 * 只处理 rect 覆盖到的块；rect 会被裁剪到可视区。 */
void ink_ghost_accumulate(ink_ghost_t *g, const ink_rect_t *rect, const uint8_t *delta_map,
                          uint8_t k_temp_x10);

/* 便捷版本：整个矩形用同一个平均变化量。 */
void ink_ghost_accumulate_uniform(ink_ghost_t *g, const ink_rect_t *rect, uint8_t mean_abs_delta,
                                  uint8_t k_temp_x10);

/* 区域/整屏全刷后清零。 */
void ink_ghost_reset_region(ink_ghost_t *g, const ink_rect_t *rect);
void ink_ghost_reset_all(ink_ghost_t *g);

/* 页计数：每次翻页调用一次；整屏全刷后清零。 */
void ink_ghost_note_page(ink_ghost_t *g);
void ink_ghost_note_full(ink_ghost_t *g);

/* 脏区统计（裁剪到可视区）。 */
uint8_t ink_ghost_dirty_max(const ink_ghost_t *g, const ink_rect_t *rect);
/* 返回 sum，块数由 out_blocks 带回，调用方自行算 mean，避免整数除法丢精度。 */
uint32_t ink_ghost_dirty_sum(const ink_ghost_t *g, const ink_rect_t *rect, uint32_t *out_blocks);
/* 脏区平均残影分（整数除法向下取整）。空脏区返回 0。 */
uint8_t ink_ghost_dirty_mean(const ink_ghost_t *g, const ink_rect_t *rect);

/* 决策主函数。纯函数（不改 g），调用方根据返回值再去清零/累加。 */
ink_refresh_mode_t ink_ghost_decide(const ink_ghost_t *g, const ink_rect_t *dirty,
                                    const ink_refresh_req_t *req);

/* 决策 + 记账：按决定更新 G 与页计数，返回模式。 */
ink_refresh_mode_t ink_ghost_apply(ink_ghost_t *g, const ink_rect_t *dirty,
                                   const ink_refresh_req_t *req);

/* ================= ADR-21 分区刷新强度 + 同轮扫描同步 + 手动全刷 =================
 *
 * ADR-04 决定「刷不刷」，本节决定「刷多强」与「什么时候一起出现」。
 *
 *   强（STRONG）  封面 / 书架材质 / 图片 / **正文文字区** —— 完整灰阶整理
 *   柔和（SOFT）  状态栏 / 题头 / 分页栏 / 设置列表 —— 保留内容灰阶，只向白擦除留白
 *
 * 正文为什么归强：ADR-21 的两档清单里正文两边都没列，而正文的成像质量直接决定
 * 「字缘干不干净」，柔和差分在连续翻页后会把上一帧的字缘灰留在新页上。
 * **但归强不等于全刷**：翻页仍然走局刷波形（表 B），强度只决定灰阶整理程度，
 * 「强」不会把一次翻页变成黑闪。
 *
 * 「同轮扫描同步」的实现约束（不是可选项）：底层 ink_epd_send() 与
 * ink_hal_lcdc_send() 都是**单矩形**接口 —— LCDC 一次只写一组 x/y/w/h。
 * 所以同轮扫描 = **一次提交**；强柔区并存时取两者的**并集矩形**一次送显，
 * 绝不拆成多次提交（拆开就是 ADR-21 要消灭的「强区先出来、柔和区后出来」）。 */


/* 区域类别：决定刷新强度（ADR-21 表格 + 正文归属裁定）。 */
typedef enum {
    INK_REFRESH_KIND_STATUS_BAR = 0, /* 状态栏 → 柔和 */
    INK_REFRESH_KIND_HEADER,         /* 题头 → 柔和 */
    INK_REFRESH_KIND_PAGER,          /* 分页栏 → 柔和 */
    INK_REFRESH_KIND_SETTINGS_LIST,  /* 设置列表 → 柔和 */
    INK_REFRESH_KIND_COVER,          /* 封面 → 强 */
    INK_REFRESH_KIND_SHELF_MATERIAL, /* 书架材质 → 强 */
    INK_REFRESH_KIND_IMAGE,          /* 图片 → 强 */
    INK_REFRESH_KIND_BODY_TEXT,      /* 阅读正文文字区 → 强（成像质量优先，仍走局刷波形） */
    INK_REFRESH_KIND_COUNT
} ink_refresh_kind_t;

typedef enum {
    INK_REFRESH_INTENSITY_SOFT = 0,   /* 保留内容灰阶，只向白擦除留白 */
    INK_REFRESH_INTENSITY_STRONG = 1  /* 完整灰阶整理 */
} ink_refresh_intensity_t;

typedef struct {
    ink_rect_t rect;
    ink_refresh_intensity_t intensity;
    ink_refresh_kind_t kind;
} ink_refresh_zone_t;

#define INK_REFRESH_PLAN_MAX 8u

typedef struct {
    ink_refresh_zone_t zones[INK_REFRESH_PLAN_MAX];
    uint8_t count;
    /* 强柔区的并集矩形：同轮扫描同步的**唯一**送显矩形。
     * 调用方直接拿它去 ink_epd_send()，不要按 zones[] 逐块送 ——
     * 逐块送等于把一轮扫描拆成多段，正是 ADR-21 要消灭的行为。 */
    ink_rect_t union_rect;
} ink_refresh_plan_t;

/* 纯函数：区域类别 → 刷新强度。 */
ink_refresh_intensity_t ink_refresh_intensity_of(ink_refresh_kind_t kind);

void ink_refresh_plan_init(ink_refresh_plan_t *p);

/* 往计划里追加一个区。超过 INK_REFRESH_PLAN_MAX 返回 INK_ERR_OVERFLOW。 */
ink_err_t ink_refresh_plan_add(ink_refresh_plan_t *plan, const ink_rect_t *rect,
                               ink_refresh_kind_t kind);

/* 把一块脏区按给定类别切成计划（ADR-21 的 plan_build 入口）。
 * 分类规则在 ink_refresh_intensity_of()：正文文字区归 INK_REFRESH_STRONG。 */
ink_err_t ink_refresh_plan_build(ink_refresh_plan_t *plan, const ink_rect_t *dirty,
                                 ink_refresh_kind_t kind);

/* 计划并集矩形：提交时整块作为一次扫描送出去。等于 plan->union_rect。 */
ink_rect_t ink_refresh_plan_bounds(const ink_refresh_plan_t *plan);

/* 是否含强区（有则整轮按强整理走，否则整轮柔和）。 */
bool ink_refresh_plan_has_strong(const ink_refresh_plan_t *plan);

/* 同轮扫描同步：无论计划里有多少强区/柔和区，一次提交只产生 **一次** 扫描。
 * 恒为 1 —— 这不是「通常为 1」，而是硬约束：分多段等待就是 ADR-21 要消灭的行为。 */
uint8_t ink_refresh_plan_commit_count(const ink_refresh_plan_t *plan);

/* ---- 手动全刷 ----
 * 三个入口（快捷面板「全刷」、电源键长按（可配）、设置「研墨」）都调它。
 * 「省去重复绘制」= 不触发场景重渲染，直接对**当前帧缓冲**整屏全刷：
 * 手动全刷的目的就是清残影，再画一遍只会把残影原样画回来。 */
void ink_refresh_manual_full(void);
/* 主循环取走请求；取走即清，保证一次请求只刷一次。 */
bool ink_refresh_manual_full_take(void);
uint32_t ink_refresh_manual_full_count(void);
void ink_refresh_manual_full_reset(void);

#endif /* INK601_SVC_INK_SVC_REFRESH_H */
