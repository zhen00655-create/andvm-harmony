// SPDX-License-Identifier: GPL-2.0-only
#include "memory_resource.hpp"
#include "host_mutex.hpp"
#include "atomic_ref.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <thread>
int main() {
    alignas(64) std::byte storage[256];
    harmosail::pmr::monotonic_buffer_resource resource(storage, sizeof(storage));
    void *first = resource.allocate(32, 64);
    assert(first == storage);
    std::array<void *, 32> pointers{};
    for (std::size_t i=0; i<pointers.size(); ++i) {
        pointers[i] = resource.allocate(1024+i, 4096);
        assert(reinterpret_cast<std::uintptr_t>(pointers[i]) % 4096 == 0);
        std::fill_n(static_cast<std::byte *>(pointers[i]), 1024+i, std::byte(i));
    }
    for (std::size_t i=0; i<pointers.size(); ++i)
        assert(static_cast<std::byte *>(pointers[i])[1023+i] == std::byte(i));
    resource.release();
    assert(resource.allocate(32, 64) == first);
    std::uint64_t atomic_value=0;
    harmosail::AtomicRef<std::uint64_t> atomic(atomic_value);
    atomic.store(0xdeadbeefULL, std::memory_order_release);
    assert(atomic.load(std::memory_order_acquire)==0xdeadbeefULL);
    harmosail::HostMutex mutex;
    int value=0;
    auto increment=[&] { for(int i=0; i<10000; ++i) { mutex.lock(); ++value; mutex.unlock(); } };
    std::thread a(increment), b(increment); a.join(); b.join();
    assert(value==20000);
}
