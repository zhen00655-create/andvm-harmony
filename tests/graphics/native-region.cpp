// SPDX-License-Identifier: GPL-2.0-or-later
#include "device_region.h"
#include <cassert>
#include <cstdlib>
#include <thread>
#include <vector>

int main() {
    char path[] = "/tmp/harmosail-region-XXXXXX";
    assert(mkdtemp(path));
    harmosail_gpu_region_directory(path);
    char data[] = "/tmp/harmosail-region-data-XXXXXX";
    int fd = mkstemp(data);
    assert(fd >= 0 && !unlink(data) && !ftruncate(fd, 16384));
    int token = harmosail_gpu_region_publish(fd, 16384);
    assert(token >= 0);
    int alias = dup(token);
    assert(alias >= 0);
    harmosail_gpu_region_retain(alias);
    harmosail_gpu_region_release(token);
    close(token);
    int backing = -1;
    assert(harmosail_gpu_region_lookup(alias, &backing) == 16384 && backing >= 0);
    assert(pwrite(backing, "x", 1, 42) == 1);
    char result = 0;
    assert(pread(fd, &result, 1, 42) == 1 && result == 'x');
    assert(harmosail_gpu_region_lookup(fd, nullptr) < 0);
    char foreign[] = "/tmp/harmosail-region-foreign-XXXXXX";
    int other = mkstemp(foreign);
    assert(other >= 0 && !unlink(foreign));
    assert(harmosail_gpu_region_lookup(other, nullptr) < 0);
    close(other);
    assert(harmosail_gpu_region_publish(fd, 0) < 0);
    assert(harmosail_gpu_region_publish(fd, 128LL << 20) < 0);
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < 4; ++i)
        workers.emplace_back([&] {
            for (unsigned n = 0; n < 100; ++n) {
                harmosail_gpu_region_retain(alias);
                assert(harmosail_gpu_region_lookup(alias, nullptr) == 16384);
                harmosail_gpu_region_release(alias);
            }
        });
    for (auto &worker : workers) worker.join();
    harmosail_gpu_region_release(alias);
    assert(harmosail_gpu_region_lookup(alias, nullptr) < 0);
    result = 0;
    assert(pread(backing, &result, 1, 42) == 1 && result == 'x');
    close(backing);
    close(alias);
    close(fd);
    assert(!rmdir(path));
}
