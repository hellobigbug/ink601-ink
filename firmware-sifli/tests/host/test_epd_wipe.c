#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "epd_wipe.h"

static void test_partition(uint32_t rows, unsigned stages, int dir)
{
    uint32_t hits[1024] = {0};
    assert(rows <= 1024);
    for (unsigned s = 0; s < stages; ++s) {
        uint32_t begin, end;
        epd_wipe_rows(rows, s, stages, dir, &begin, &end);
        assert(begin <= end && end <= rows);
        for (uint32_t r = begin; r < end; ++r) ++hits[r];
        if (s == 0 && dir > 0) assert(begin == 0);
        if (s == 0 && dir < 0) assert(end == rows);
    }
    for (uint32_t r = 0; r < rows; ++r) assert(hits[r] == 1);
}

static void test_transitions(void)
{
    for (unsigned old = 0; old < 16; ++old)
        for (unsigned target = 0; target < 16; ++target) {
            uint32_t a = old * 0x01010101u;
            uint32_t b = target * 0x01010101u;
            uint32_t prev = 0xf0f0f0f0u | a;
            uint32_t idle = epd_wipe_transition(prev, b, 0);
            uint32_t active = epd_wipe_transition(prev, b, 1);
            assert(idle == ((a << 4) | a));
            assert(active == ((a << 4) | b));
            assert(epd_wipe_transition(active, b, 0) == ((b << 4) | b));
        }
}
static void test_segmented_refresh(int direction)
{
    uint32_t rows[758], target[758];
    for (unsigned r = 0; r < 758; ++r) {
        rows[r] = (r % 16) * 0x01010101u;
        target[r] = ((r * 7 + 3) % 16) * 0x01010101u;
    }
    for (unsigned stage = 0; stage < 2; ++stage) {
        uint32_t begin, end;
        epd_wipe_rows(758, stage, 2, direction, &begin, &end);
        for (unsigned r = 0; r < 758; ++r) {
            uint32_t before = rows[r] & 0x0f0f0f0fu;
            int active = r >= begin && r < end;
            rows[r] = epd_wipe_transition(rows[r], target[r], active);
            assert(((rows[r] >> 4) & 0x0f0f0f0fu) == before);
            assert((rows[r] & 0x0f0f0f0fu) == (active ? target[r] : before));
        }
    }
    for (unsigned r = 0; r < 758; ++r)
        assert((rows[r] & 0x0f0f0f0fu) == target[r]);
}

int main(void)
{
    for (uint32_t n = 1; n <= 758; ++n)
        for (unsigned s = 1; s <= 4; ++s) {
            test_partition(n, s, 1);
            test_partition(n, s, -1);
        }
    test_transitions();
    test_segmented_refresh(1);
    test_segmented_refresh(-1);
    puts("wipe partitions and 256 gray transitions: PASS");
    return 0;
}
