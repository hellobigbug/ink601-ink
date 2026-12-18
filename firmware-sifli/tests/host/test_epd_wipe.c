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
static void test_row_stage(uint32_t rows, unsigned stages, int dir)
{
    for (uint32_t r = 0; r < rows; ++r) {
        unsigned st = epd_wipe_row_stage(rows, r, stages, dir);
        assert(st < stages);
        uint32_t begin, end;
        epd_wipe_rows(rows, st, stages, dir, &begin, &end);
        assert(r >= begin && r < end);
    }
    /* 相邻物理行（沿驱扫方向）的条带序号单调不减 */
    for (uint32_t i = 1; i < rows; ++i) {
        uint32_t a = dir > 0 ? (i - 1) : (rows - i);
        uint32_t b = dir > 0 ? i : (rows - 1 - i);
        assert(epd_wipe_row_stage(rows, a, stages, dir) <=
               epd_wipe_row_stage(rows, b, stages, dir));
    }
}

static void test_stagger_schedule(unsigned strips, int stagger, int dir)
{
    const uint32_t rows = 758;
    const int first = 8, last = 28;          /* 示例波形帧窗口 [first,last) */
    const int total = (last - first) + (int)(strips - 1) * stagger;
    unsigned seen[758] = {0};
    for (uint32_t r = 0; r < rows; ++r) {
        const unsigned st = epd_wipe_row_stage(rows, r, strips, dir);
        int expect = first;
        for (int g = 0; g < total; ++g) {
            int local = first + g - (int)st * stagger;
            int active = local >= first && local < last;
            if (active) {
                assert(local == expect);
                expect++;
                seen[r]++;
            }
        }
        /* 每行恰好经历一次完整局部窗口 first..last-1 */
        assert(expect == last && seen[r] == (unsigned)(last - first));
    }
    /* 右→左：物理 row 0（竖屏最右列）最先开始；左→右：最左列最先开始 */
    const uint32_t first_row = dir > 0 ? 0 : rows - 1;
    const uint32_t last_row = dir > 0 ? rows - 1 : 0;
    assert(epd_wipe_row_stage(rows, first_row, strips, dir) == 0);
    assert(epd_wipe_row_stage(rows, last_row, strips, dir) == strips - 1);
}

static void test_segmented_refresh(int direction)
{
    uint32_t rows[758], target[758];
    for (unsigned r = 0; r < 758; ++r) {
        rows[r] = (r % 16) * 0x01010101u;
        target[r] = ((r * 7 + 3) % 16) * 0x01010101u;
    }
    for (unsigned stage = 0; stage < 20; ++stage) {
        uint32_t begin, end;
        epd_wipe_rows(758, stage, 20, direction, &begin, &end);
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
            test_row_stage(n, s, 1);
            test_row_stage(n, s, -1);
        }
    test_row_stage(758, 20, 1);
    test_row_stage(758, 20, -1);
    test_stagger_schedule(20, 1, 1);
    test_stagger_schedule(20, 1, -1);
    test_stagger_schedule(20, 2, 1);
    test_transitions();
    test_segmented_refresh(1);
    test_segmented_refresh(-1);
    puts("wipe partitions, row stages and 256 gray transitions: PASS");
    return 0;
}
