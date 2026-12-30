// Host test: bookmark delete-undo snapshot (order restore, latest-only, expiry).
// Build (from firmware-sifli/):
//   g++ -std=c++17 -I tests/host/include -I src -I src/ui
//     -DBOOKMARKS_CFG_PATH='"/tmp/test_bookmarks.cfg"'
//     tests/host/test_bookmarks_undo.cpp src/ui/bookmarks.cpp -o /tmp/test_bookmarks_undo
// tests/host/include provides rtthread.h / dfs_posix.h host stubs; the tick
// source and fs_guard_room are stubbed below so expiry is deterministic.
#include <cassert>
#include <cstdio>
#include <cstring>

#include "bookmarks.h"

static unsigned long s_now_ms = 0;
extern "C" unsigned long rt_tick_get_millisecond(void) { return s_now_ms; }
extern "C" bool fs_guard_room(size_t, size_t) { return true; }

static void add(const char *title, int section)
{
  int rc = bookmarks_toggle("/sdcard/book.epub", title, section, 0,
                            (uint32_t)(section * 1000 + 1), (uint16_t)(section * 100));
  assert(rc == 1);
}

static void expect_titles(const char *a, const char *b, const char *c)
{
  const char *want[3] = {a, b, c};
  int n = 0;
  while (n < 3 && want[n]) n++;
  assert(bookmarks_count() == n);
  for (int i = 0; i < n; i++) assert(!strcmp(bookmark_at(i).title, want[i]));
}

int main()
{
  remove("/tmp/test_bookmarks.cfg");
  add("A", 1);
  add("B", 2);
  add("C", 3);
  expect_titles("A", "B", "C");

  // Delete middle, undo restores original index/order.
  assert(bookmarks_remove_undoable(1));
  expect_titles("A", "C", nullptr);
  assert(bookmarks_undo_pending());
  assert(!bookmarks_undo_only_latest());
  assert(bookmarks_undo_remove());
  expect_titles("A", "B", "C");
  assert(!bookmarks_undo_pending());
  assert(!bookmarks_undo_remove());

  // Consecutive deletes: only the latest is undoable, and it says so.
  assert(bookmarks_remove_undoable(0));   // A gone
  assert(bookmarks_remove_undoable(0));   // B gone, A is final
  expect_titles("C", nullptr, nullptr);
  assert(bookmarks_undo_only_latest());
  assert(bookmarks_undo_remove());        // restores B at index 0
  expect_titles("B", "C", nullptr);

  // Expiry: after the 5 s window the snapshot is void.
  assert(bookmarks_remove_undoable(0));
  s_now_ms += 5000;
  assert(!bookmarks_undo_pending());
  assert(!bookmarks_undo_remove());
  expect_titles("C", nullptr, nullptr);

  // Toggle-off (取消标记) is also undoable.
  s_now_ms += 1000;
  int rc = bookmarks_toggle("/sdcard/book.epub", "C", 3, 0, 3001, 300);
  assert(rc == 0);
  assert(bookmarks_count() == 0);
  assert(bookmarks_undo_pending());
  assert(bookmarks_undo_remove());
  expect_titles("C", nullptr, nullptr);

  // Clear (page turn / leaving) voids the snapshot; deletion stays persisted.
  assert(bookmarks_remove_undoable(0));
  bookmarks_undo_clear();
  assert(!bookmarks_undo_pending());
  assert(bookmarks_count() == 0);

  // Removing the whole book's bookmarks voids a pending snapshot for it.
  add("D", 4);
  add("E", 5);
  assert(bookmarks_remove_undoable(0));
  bookmarks_remove_path("/sdcard/book.epub");
  assert(!bookmarks_undo_pending());
  assert(bookmarks_count() == 0);

  printf("test_bookmarks_undo: OK\n");
  return 0;
}
