/* SPDX-License-Identifier: GPL-2.0-only */
#include "code_stamp.h"
#include <assert.h>
#include <stdint.h>

static int backing = 12;
int harmosail_live_backing(const void *address, unsigned long long *offset)
{
    *offset = (uintptr_t)address;
    return backing;
}

/* Each offset has the same original 15-bit frame hash. VAs use
 * separate binding slots, and the physical addresses are never read. */
static void check_frame_collisions(void)
{
    uintptr_t offsets[4];
    uint64_t stamps[4];
    const unsigned long va = 0x70000;
    harmosail_track_immutable(1);
    for (unsigned i = 0; i < 4; ++i)
        offsets[i] = (uintptr_t)(i + 1) * 0x8002000;
    for (unsigned i = 0; i < 2; ++i) {
        harmosail_map_code(7, va + 4096*i, backing, offsets[i], 4096, 1);
        stamps[i] = harmosail_code_stamp(7, va + 4096*i, (void *)offsets[i]);
        assert(stamps[i]);
    }
#ifdef HARMOSAIL_ASSOCIATIVE_FRAMES
    assert(harmosail_code_stamp(7, va, (void *)offsets[0]) == stamps[0]);
#else
    assert(!harmosail_code_stamp(7, va, (void *)offsets[0]));
#endif
    assert(harmosail_map_code(17, va + 0x9000, backing, offsets[1], 4096, 0));
    assert(!harmosail_code_stamp(7, va + 4096, (void *)offsets[1]));
#ifdef HARMOSAIL_ASSOCIATIVE_FRAMES
    assert(harmosail_code_stamp(7, va, (void *)offsets[0]) == stamps[0]);
#endif
    harmosail_map_code(7, va + 4096, backing, offsets[1], 4096, 1);
    assert(harmosail_code_stamp(7, va + 4096, (void *)offsets[1]) != stamps[1]);
    for (unsigned i = 2; i < 4; ++i) {
        harmosail_map_code(7, va + 4096*i, backing, offsets[i], 4096, 1);
        assert(harmosail_code_stamp(7, va + 4096*i, (void *)offsets[i]));
    }
    assert(!harmosail_code_stamp(7, va, (void *)offsets[0]));
    assert(!harmosail_code_stamp(7, va + 4096, (void *)offsets[1]));
    harmosail_forget_frames(backing, offsets[2], offsets[3] - offsets[2] + 4096);
    assert(!harmosail_code_stamp(7, va + 8192, (void *)offsets[2]));
    assert(!harmosail_code_stamp(7, va + 12288, (void *)offsets[3]));
}

static void check_binding_collisions(void)
{
    const unsigned long page = 0x45000;
    const void *a = (void *)(uintptr_t)0x11000, *b = (void *)(uintptr_t)0x12000;
    const unsigned long first = 4, second = first + 32768;
    harmosail_track_immutable(1);
    harmosail_map_code(first, page, backing, (uintptr_t)a, 4096, 1);
    uint64_t left = harmosail_code_stamp(first, page, a);
    harmosail_map_code(second, page, backing, (uintptr_t)b, 4096, 1);
    uint64_t right = harmosail_code_stamp(second, page, b);
    assert(left && right && left != right);
    assert(!harmosail_code_stamp(first, page, b));
#ifdef HARMOSAIL_ASSOCIATIVE_BINDINGS
    assert(harmosail_code_stamp(first, page, a) == left);
    assert(harmosail_unmap_code(first, page, 4096));
#else
    assert(!harmosail_code_stamp(first, page, a));
    assert(!harmosail_unmap_code(first, page, 4096));
#endif
    assert(!harmosail_code_stamp(first, page, a));
    assert(harmosail_code_stamp(second, page, b) == right);
    harmosail_forget_space(second);
    assert(!harmosail_code_stamp(second, page, b));
}

int main(void)
{
    const unsigned long va = 0x41000;
    const void *frame = (void *)(uintptr_t)0x8000;
    harmosail_track_immutable(1);
    assert(!harmosail_code_stamp(10, va, frame));
    harmosail_map_code(10, va, 12, 0x8000, 4096, 1);
    uint64_t stamp = harmosail_code_stamp(10, va, frame);
    assert(stamp && stamp == harmosail_code_stamp(10, va, frame));
    assert(!harmosail_code_stamp(11, va, frame));
    assert(!harmosail_code_stamp(10, va, (void *)(uintptr_t)0x9000));
    backing = 14;
    assert(!harmosail_code_stamp(10, va, frame));
    backing = 12;
    /* Unrelated data faults and unmaps must not throw away executable
     * proofs. Coalesced immutable PTE runs still certify each page. */
    assert(!harmosail_map_code(10, va + 4096, 12, 0x19000, 8192, 0));
    assert(!harmosail_unmap_code(11, va, 4096));
    assert(stamp == harmosail_code_stamp(10, va, frame));
    harmosail_map_code(20, va + 0x50000, 12, 0x30000, 8192, 1);
    assert(harmosail_code_stamp(20, va+0x51000, (void *)(uintptr_t)0x31000));
    assert(harmosail_unmap_code(20, va + 0x50000, 0x50000));
    assert(!harmosail_code_stamp(20, va+0x51000, (void *)(uintptr_t)0x31000));
    assert(stamp == harmosail_code_stamp(10, va, frame));
    /* Writable alias at another VA or in another mm. */
    assert(harmosail_map_code(11, va + 4096, 12, 0x8000, 4096, 0));
    assert(!harmosail_code_stamp(10, va, frame));
    harmosail_map_code(10, va, 12, 0x8000, 4096, 1);
    assert(harmosail_code_stamp(10, va, frame) != stamp);
    /* Immutable executable aliases share a frame lifetime, but permissions
     * and address-space identity are still checked separately. */
    harmosail_map_code(11, va+0x2000, 12, 0x8000, 4096, 1);
    stamp = harmosail_code_stamp(10, va, frame);
    assert(stamp && stamp == harmosail_code_stamp(11, va+0x2000, frame));
    harmosail_forget_space(11);
    assert(!harmosail_code_stamp(11, va+0x2000, frame));
    assert(stamp == harmosail_code_stamp(10, va, frame));
    harmosail_map_code(11, va+0x2000, 12, 0x8000, 4096, 1);
    harmosail_forget_frames(12, 0x9000, 4096);
    assert(stamp == harmosail_code_stamp(10, va, frame));
    harmosail_forget_frames(12, 0x8000, 4096);
    assert(!harmosail_code_stamp(10, va, frame));
    assert(!harmosail_code_stamp(11, va+0x2000, frame));
    harmosail_map_code(11, va+0x2000, 12, 0x8000, 4096, 1);
    assert(harmosail_code_stamp(11, va+0x2000, frame) != stamp);
    assert(harmosail_map_code(12, va-4096, 12, 0x7000, 8192, 0));
    assert(!harmosail_code_stamp(11, va+0x2000, frame));
    harmosail_map_code(10, va, 12, 0x8000, 4096, 1);
    assert(harmosail_revoke_code());
    assert(!harmosail_code_stamp(10, va, frame));
    /* Retiring the last holder ends the verdict, even if the same VA
     * and physical address are immediately recycled. */
    harmosail_forget_space(10);
    assert(!harmosail_code_stamp(10, va, frame));
    harmosail_map_code(10, va, 12, 0x8000, 4096, 1);
    stamp = harmosail_code_stamp(10, va, frame);
    assert(stamp);
    harmosail_unmap_code(10, va, 4096);
    harmosail_map_code(10, va, 12, 0x8000, 4096, 1);
    assert(harmosail_code_stamp(10, va, frame) != stamp);
    harmosail_forget_frames(-1, 0, 4096);
    assert(!harmosail_code_stamp(10, va, frame));
    check_frame_collisions();
    check_binding_collisions();
    harmosail_track_immutable(0);
    harmosail_map_code(10, va, 12, 0x8000, 4096, 1);
    assert(!harmosail_code_stamp(10, va, frame));
}
