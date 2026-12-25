// SPDX-License-Identifier: GPL-2.0-only
#include "uml_boot.hpp"
#include "../../kernel/uml/bootstrap/boot.h"
#include <atomic>
#include <cerrno>
#include <csetjmp>
#include <cstdio>
#include <exception>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

namespace harmosail {
namespace {
constexpr unsigned long ramBytes = 48UL << 20;
std::atomic<bool> started{false};
struct Worker {
    harmosail_boot boot{};
    UmlBootResult result;
    std::jmp_buf completion;
    char challenge[32];
};
thread_local Worker *current = nullptr;

void receive(const char *data, unsigned int count) {
    current->result.log.append(data, count);
}
void commandLine(const char *line) {
    current->result.commandLine = line;
}
void finish(int status) {
    current->result.error = status;
    std::longjmp(current->completion, 1);
}
void *run(void *arg) {
    auto &worker = *static_cast<Worker *>(arg);
    current = &worker;
    char name[] = "linux", memory[] = "mem=48M", console[] = "console=tty0";
    char *argv[] = {name, memory, console, worker.challenge, nullptr};
    if (setjmp(worker.completion) == 0) {
        int status = harmosail_enter(&worker.boot, 4, argv);
        worker.result.error = status ? status : -EPROTO;
    }
    current = nullptr;
    return nullptr;
}
}

UmlBootResult bootUml(std::uint32_t challenge) {
    Worker worker;
    const auto stack = harmosail_stack_bytes();
    const auto page = sysconf(_SC_PAGESIZE);
    const auto minStack = sysconf(_SC_THREAD_STACK_MIN);
    if (page <= 0 || !stack || (stack & (stack - 1)) || stack < static_cast<unsigned long>(page) ||
        stack >= ramBytes || (minStack > 0 && stack < static_cast<unsigned long>(minStack))) {
        worker.result.error = -EINVAL;
        return worker.result;
    }
    const auto length = ramBytes + 2 * page + stack;
    void *mapping = mmap(nullptr, length, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (mapping == MAP_FAILED) {
        worker.result.error = -errno;
        return worker.result;
    }
    const auto base = (reinterpret_cast<uintptr_t>(mapping) + page + stack - 1) & ~(stack - 1);
    if (mprotect(reinterpret_cast<void *>(base), ramBytes, PROT_READ | PROT_WRITE) == -1) {
        worker.result.error = -errno;
    } else {
        worker.boot = {base, ramBytes, stack, receive, commandLine, finish};
        std::snprintf(worker.challenge, sizeof(worker.challenge), "harmosail.boot=%08x", challenge);
        pthread_attr_t attr;
        int err = pthread_attr_init(&attr);
        if (!err) {
            err = pthread_attr_setstack(&attr, reinterpret_cast<void *>(base), stack);
            if (!err) {
                if (started.exchange(true)) {
                    err = EALREADY;
                } else {
                    pthread_t thread;
                    err = pthread_create(&thread, &attr, run, &worker);
                    if (err) started.store(false);
                    else if (pthread_join(thread, nullptr) != 0) std::terminate();
                }
            }
            pthread_attr_destroy(&attr);
        }
        if (err) {
            worker.result.error = -err;
            worker.result.log = "pthread boot setup failed with errno " + std::to_string(err);
        }
        worker.result.ramBytes = ramBytes;
        worker.result.stackBytes = stack;
    }
    munmap(mapping, length);
    return worker.result;
}
}
