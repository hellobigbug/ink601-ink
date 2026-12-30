// Host test: reader page-turn pre-queue merge/cancel/cap/expire logic.
// Build: g++ -std=c++17 -I src/ui tests/host/test_turn_queue.cpp -o /tmp/test_turn_queue
#include <cassert>
#include <cstdio>

#include "turn_queue.h"

int main()
{
  TurnQueue q;
  assert(q.empty(0));
  assert(q.pop(0) == 0);

  // Same-direction taps merge, capped at kMaxQueued.
  assert(q.push(1, 100) == 1);
  assert(q.push(1, 200) == 2);
  assert(q.push(1, 300) == 2);   // cap: extra taps do not accumulate
  assert(q.push(1, 400) == 2);

  // Opposite direction cancels one queued page.
  assert(q.push(-1, 500) == 1);
  assert(q.push(-1, 600) == 0);
  assert(q.push(-1, 700) == -1); // then queues the other way
  assert(q.push(-1, 800) == -2);
  assert(q.push(-1, 900) == -2); // cap both ways

  // Pop executes one page at a time (1-deep execution).
  assert(q.pop(1000) == -1);
  assert(q.pop(1100) == -1);
  assert(q.pop(1200) == 0);

  // Zero direction is ignored.
  assert(q.push(0, 1300) == 0);

  // Expiry: queued longer than kExpireMs is dropped, not executed late.
  q.push(1, 2000);
  assert(q.pop(2000 + TurnQueue::kExpireMs) == 1);      // boundary: still valid
  q.push(1, 10000);
  assert(q.pop(10000 + TurnQueue::kExpireMs + 1) == 0); // expired
  assert(q.empty(20000));

  // A fresh push after expiry starts from zero, not from the stale count.
  q.push(1, 30000);
  q.push(1, 30100);
  assert(q.push(-1, 30000 + TurnQueue::kExpireMs + 500) == -1);

  // Clear (menu opened / sleep / left reader).
  q.clear();
  assert(q.pop(40000) == 0);

  // Tick wraparound: queued just before wrap, popped just after.
  q.push(1, 0xFFFFFF00u);
  assert(q.pop(0x00000100u) == 1);

  std::printf("test_turn_queue: all passed\n");
  return 0;
}
