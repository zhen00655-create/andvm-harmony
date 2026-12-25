// SPDX-License-Identifier: GPL-2.0-or-later
#include "virgl_resource_budget.hpp"
#include <cassert>
#include <cstdint>
int main() {
    using namespace harmosail::graphics;
    using namespace uml::gpu::protocol;
    GpuResourceCreate3d q{};
    q.target=2; q.format=static_cast<uint32_t>(GpuFormat::b8g8r8x8Unorm);
    q.width=2584; q.height=1594; q.depth=1; q.arraySize=1;
    const size_t pixels=size_t(q.width)*q.height;
    assert(virglResourceCharge(q)==pixels*4);
    for (uint32_t format : {8U, 131U, 233U, 308U}) {
        q.format=format; assert(virglResourceCharge(q)==pixels*4);
    }
    // A fold transition overlaps two generations of background, panel and
    // maximized Files buffers. A packed 10-bit format must not be charged
    // four times its storage size and falsely exhaust the 256 MiB budget.
    q.format=233;
    size_t overlap=2*virglResourceCharge(q);
    q.height=144; overlap+=2*virglResourceCharge(q);
    q.height=1450; overlap+=2*virglResourceCharge(q);
    q.width=1264; q.height=1614; overlap+=virglResourceCharge(q);
    assert(overlap<128U*1024U*1024U);
    q.width=2584; q.height=1594;
    q.lastLevel=1; assert(virglResourceCharge(q)==pixels*8);
    q.lastLevel=0; q.sampleCount=4; assert(virglResourceCharge(q)==pixels*16);
    q.sampleCount=8; assert(!virglResourceCharge(q));
    q.sampleCount=0; q.format=UINT32_MAX; assert(virglResourceCharge(q)==pixels*16);
    q.width=4096; q.height=4096; q.format=static_cast<uint32_t>(GpuFormat::r8g8b8a8Unorm);
    assert(virglResourceCharge(q)==maximumVirglResourceBytes);
    q.width=4097; assert(!virglResourceCharge(q));
    q.width=UINT32_MAX; q.height=UINT32_MAX; assert(!virglResourceCharge(q));
    q.width=0; assert(!virglResourceCharge(q));
    q.target=0; q.width=4096; q.height=1;
    assert(virglResourceCharge(q)==4096);
}
