// Host test: refresh preset params + legacy migration mapping.
// Build: g++ -std=c++17 -I src/ui tests/host/test_refresh_preset.cpp -o /tmp/test_refresh_preset
#include <cassert>
#include <cstdio>

#include "refresh_preset.h"

static void test_params()
{
  RefreshPresetParams clear = refresh_preset_params(REFRESH_PRESET_CLEAR);
  assert(clear.wipe_interval == 1 && clear.ripple_every_page == 0 &&
         clear.full_period == 40);
  RefreshPresetParams balanced = refresh_preset_params(REFRESH_PRESET_BALANCED);
  assert(balanced.wipe_interval == 5 && balanced.ripple_every_page == 0 &&
         balanced.full_period == 40);
  RefreshPresetParams fast = refresh_preset_params(REFRESH_PRESET_FAST);
  assert(fast.wipe_interval == 20 && fast.ripple_every_page == 0 &&
         fast.full_period == -1);
  // Out-of-range clamps / falls back to balanced params.
  assert(refresh_preset_clamp(-1) == REFRESH_PRESET_CLEAR);
  assert(refresh_preset_clamp(9) == REFRESH_PRESET_FAST);
  assert(refresh_preset_params(9).wipe_interval == 5);
}

static void test_migrate()
{
  const int C = REFRESH_PRESET_CLEAR, B = REFRESH_PRESET_BALANCED,
            F = REFRESH_PRESET_FAST;
  // Untouched defaults (wipe 1 + ripple on + fast-or-unselected) -> balanced.
  assert(refresh_preset_migrate(1, 1, -1, 1) == B);
  assert(refresh_preset_migrate(1, 1, -1, 0) == B);
  // Explicit fast B/W waveform wins over interval.
  assert(refresh_preset_migrate(1, 0, -1, 1) == F);
  assert(refresh_preset_migrate(5, 0, -1, 1) == F);
  assert(refresh_preset_migrate(20, 0, -1, 1) == F);
  assert(refresh_preset_migrate(20, 1, -1, 1) == F);
  // Explicit every-page GC16 -> clear.
  assert(refresh_preset_migrate(5, 0, 0, 1) == C);
  assert(refresh_preset_migrate(30, 0, 0, 1) == C);
  // Gray waveform: effective clean interval decides, never flips to fast.
  assert(refresh_preset_migrate(1, 0, 40, 1) == C);
  assert(refresh_preset_migrate(5, 1, 40, 1) == C);  // ripple = clean every page
  assert(refresh_preset_migrate(1, 1, 40, 1) == C);
  assert(refresh_preset_migrate(5, 0, 40, 1) == B);
  assert(refresh_preset_migrate(10, 0, 40, 1) == B);
  assert(refresh_preset_migrate(20, 0, 40, 1) == B);
  assert(refresh_preset_migrate(30, 0, 40, 1) == B);
  assert(refresh_preset_migrate(0, 0, 40, 1) == B);  // never -> balanced
  assert(refresh_preset_migrate(5, 0, 5, 1) == B);   // old gray periods
  assert(refresh_preset_migrate(5, 0, 10, 1) == B);
  // No refresh.cfg (never picked a mode): migrate by interval only.
  assert(refresh_preset_migrate(5, 0, -1, 0) == B);
  assert(refresh_preset_migrate(1, 0, -1, 0) == C);
  assert(refresh_preset_migrate(10, 1, -1, 0) == C);
  assert(refresh_preset_migrate(20, 0, -1, 0) == B);
}

int main()
{
  test_params();
  test_migrate();
  std::printf("refresh_preset: all tests passed\n");
  return 0;
}
