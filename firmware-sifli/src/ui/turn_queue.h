#pragma once
/*
 * turn_queue — 阅读翻页预排队（纯逻辑，无 RT-Thread 依赖，可主机测试）。
 *
 * 刷新/扫描忙时用户再点翻页，以前触摸在驱动层被整批丢弃，连点翻页必须
 * 等每一页刷完再点。现在忙时把翻页意图记在这里，刷新一结束主循环立即
 * 执行一页（1 深度执行），其余继续排队等下一轮刷新结束。
 *
 * 规则：
 *   - 同方向连点合并计数，上限 kMaxQueued 页（多点的不再累积，避免
 *     刷完后不受控地连翻很多页）；
 *   - 反方向抵消一页（用户改主意，先撤销已排的）；
 *   - 超过 kExpireMs 没被执行就过期丢弃（期间用户可能已开菜单/休眠，
 *     迟到的翻页只会让人困惑）；
 *   - 只记方向，不记坐标：菜单等非翻页触摸不进这个队列。
 */
#include <stdint.h>

struct TurnQueue
{
  static const int kMaxQueued = 2;
  static const uint32_t kExpireMs = 3000;

  int pending = 0;        /* 带符号页数：正 = 下一页，负 = 上一页 */
  uint32_t queued_ms = 0; /* 最近一次入队时刻（过期判断） */

  /* 入队一页。direction 只看符号。返回入队后 pending。 */
  int push(int direction, uint32_t now_ms)
  {
    if (direction == 0) return pending;
    expire(now_ms);
    const int step = direction > 0 ? 1 : -1;
    int next = pending + step;
    if (next > kMaxQueued) next = kMaxQueued;
    if (next < -kMaxQueued) next = -kMaxQueued;
    pending = next;
    queued_ms = now_ms;
    return pending;
  }

  /* 取出一页执行（1 深度）：返回 +1/-1，无可执行返回 0。 */
  int pop(uint32_t now_ms)
  {
    expire(now_ms);
    if (pending == 0) return 0;
    const int step = pending > 0 ? 1 : -1;
    pending -= step;
    return step;
  }

  void clear() { pending = 0; }

  bool empty(uint32_t now_ms)
  {
    expire(now_ms);
    return pending == 0;
  }

private:
  void expire(uint32_t now_ms)
  {
    /* 无符号差值天然处理 tick 回绕；queued_ms=0 且 pending=0 时无事发生。 */
    if (pending != 0 && (uint32_t)(now_ms - queued_ms) > kExpireMs)
      pending = 0;
  }
};
