/* ink_svc_event.h —— 事件总线（ADR-13 的三个队列）
 *
 *   ink_evq      输入事件（GUI 线程消费）
 *   ink_renderq  脏区 / 刷新请求（EPD 线程消费）
 *   ink_jobq     长任务（SVC 线程消费）
 *
 * 实现是定长环形缓冲，无动态分配：墨水屏设备的内存抖动会直接体现为
 * 「刷新卡顿」，比省几行代码重要得多。
 */
#ifndef INK601_SVC_INK_SVC_EVENT_H
#define INK601_SVC_INK_SVC_EVENT_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/svc/ink_svc_input.h"

#define INK_EVQ_CAP 32u
#define INK_RENDERQ_CAP 16u
#define INK_JOBQ_CAP 8u

typedef struct {
    ink_rect_t rect;
    uint8_t mode; /* ink_refresh_mode_t */
    uint32_t seq;
} ink_render_req_t;

typedef struct {
    uint8_t job_id;
    uint32_t arg;
    uint32_t arg2;
} ink_job_t;

typedef struct {
    ink_input_t buf[INK_EVQ_CAP];
    uint16_t head;
    uint16_t tail;
    uint16_t count;
    uint32_t dropped;
} ink_evq_t;

typedef struct {
    ink_render_req_t buf[INK_RENDERQ_CAP];
    uint16_t head;
    uint16_t tail;
    uint16_t count;
    uint32_t dropped;
} ink_renderq_t;

typedef struct {
    ink_job_t buf[INK_JOBQ_CAP];
    uint16_t head;
    uint16_t tail;
    uint16_t count;
    uint32_t dropped;
} ink_jobq_t;

void ink_evq_init(ink_evq_t *q);
ink_err_t ink_evq_post(ink_evq_t *q, const ink_input_t *ev);
ink_err_t ink_evq_pend(ink_evq_t *q, ink_input_t *out);
uint16_t ink_evq_count(const ink_evq_t *q);

void ink_renderq_init(ink_renderq_t *q);
ink_err_t ink_renderq_post(ink_renderq_t *q, const ink_render_req_t *req);
ink_err_t ink_renderq_pend(ink_renderq_t *q, ink_render_req_t *out);
uint16_t ink_renderq_count(const ink_renderq_t *q);

void ink_jobq_init(ink_jobq_t *q);
ink_err_t ink_jobq_post(ink_jobq_t *q, const ink_job_t *job);
ink_err_t ink_jobq_pend(ink_jobq_t *q, ink_job_t *out);
uint16_t ink_jobq_count(const ink_jobq_t *q);

/* 全局单例（ADR-13）。 */
extern ink_evq_t g_ink_evq;
extern ink_renderq_t g_ink_renderq;
extern ink_jobq_t g_ink_jobq;

#endif /* INK601_SVC_INK_SVC_EVENT_H */
