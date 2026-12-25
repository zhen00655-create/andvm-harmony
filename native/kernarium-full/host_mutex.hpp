// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdlib>
#include <pthread.h>
namespace harmosail {
class HostMutex {
public:
    HostMutex() noexcept = default;
    HostMutex(const HostMutex &) = delete;
    HostMutex &operator=(const HostMutex &) = delete;
    ~HostMutex() { if (pthread_mutex_destroy(&mutex_)) std::abort(); }
    void lock() noexcept { if (pthread_mutex_lock(&mutex_)) std::abort(); }
    void unlock() noexcept { if (pthread_mutex_unlock(&mutex_)) std::abort(); }
private:
    pthread_mutex_t mutex_ = PTHREAD_MUTEX_INITIALIZER;
};
}
