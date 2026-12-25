/* svc_event.c —— 三个定长事件队列（ADR-13）
 *
 * ink_evq（输入）/ ink_renderq（脏区与刷新请求）/ ink_jobq（长任务）。
 * 全部定长、全部拒绝「静默覆盖」：队列满就返回错误并计数 dropped，
 * 让上层能看见「我丢了多少」，而不是出现无法解释的行为。
 */
#include "ink601/svc/ink_svc_event.h"

ink_evq_t g_ink_evq;
ink_renderq_t g_ink_renderq;
ink_jobq_t g_ink_jobq;

void ink_evq_init(ink_evq_t *q)
{
    if (q == NULL) {
        return;
    }
    ink_mem_set(q, 0, sizeof(*q));
}

ink_err_t ink_evq_post(ink_evq_t *q, const ink_input_t *ev)
{
    if ((q == NULL) || (ev == NULL)) {
        return INK_ERR_ARG;
    }
    if (q->count >= INK_EVQ_CAP) {
        q->dropped++;
        return INK_ERR_OVERFLOW;
    }
    q->buf[q->tail] = *ev;
    q->tail = (uint16_t)((q->tail + 1u) % INK_EVQ_CAP);
    q->count++;
    return INK_OK;
}

ink_err_t ink_evq_pend(ink_evq_t *q, ink_input_t *out)
{
    if ((q == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (q->count == 0u) {
        return INK_ERR_EMPTY;
    }
    *out = q->buf[q->head];
    q->head = (uint16_t)((q->head + 1u) % INK_EVQ_CAP);
    q->count--;
    return INK_OK;
}

uint16_t ink_evq_count(const ink_evq_t *q)
{
    return (q == NULL) ? 0u : q->count;
}

void ink_renderq_init(ink_renderq_t *q)
{
    if (q == NULL) {
        return;
    }
    ink_mem_set(q, 0, sizeof(*q));
}

ink_err_t ink_renderq_post(ink_renderq_t *q, const ink_render_req_t *req)
{
    if ((q == NULL) || (req == NULL)) {
        return INK_ERR_ARG;
    }
    if (q->count >= INK_RENDERQ_CAP) {
        q->dropped++;
        return INK_ERR_OVERFLOW;
    }
    q->buf[q->tail] = *req;
    q->tail = (uint16_t)((q->tail + 1u) % INK_RENDERQ_CAP);
    q->count++;
    return INK_OK;
}

ink_err_t ink_renderq_pend(ink_renderq_t *q, ink_render_req_t *out)
{
    if ((q == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (q->count == 0u) {
        return INK_ERR_EMPTY;
    }
    *out = q->buf[q->head];
    q->head = (uint16_t)((q->head + 1u) % INK_RENDERQ_CAP);
    q->count--;
    return INK_OK;
}

uint16_t ink_renderq_count(const ink_renderq_t *q)
{
    return (q == NULL) ? 0u : q->count;
}

void ink_jobq_init(ink_jobq_t *q)
{
    if (q == NULL) {
        return;
    }
    ink_mem_set(q, 0, sizeof(*q));
}

ink_err_t ink_jobq_post(ink_jobq_t *q, const ink_job_t *job)
{
    if ((q == NULL) || (job == NULL)) {
        return INK_ERR_ARG;
    }
    if (q->count >= INK_JOBQ_CAP) {
        q->dropped++;
        return INK_ERR_OVERFLOW;
    }
    q->buf[q->tail] = *job;
    q->tail = (uint16_t)((q->tail + 1u) % INK_JOBQ_CAP);
    q->count++;
    return INK_OK;
}

ink_err_t ink_jobq_pend(ink_jobq_t *q, ink_job_t *out)
{
    if ((q == NULL) || (out == NULL)) {
        return INK_ERR_ARG;
    }
    if (q->count == 0u) {
        return INK_ERR_EMPTY;
    }
    *out = q->buf[q->head];
    q->head = (uint16_t)((q->head + 1u) % INK_JOBQ_CAP);
    q->count--;
    return INK_OK;
}

uint16_t ink_jobq_count(const ink_jobq_t *q)
{
    return (q == NULL) ? 0u : q->count;
}
