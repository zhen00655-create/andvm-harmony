// SPDX-License-Identifier: GPL-2.0-or-later
// One unlinked file identifies each platform allocation across SCM_RIGHTS and dup.
// Only its private backing descriptor is mapped. Each live reference pins both.
#define HARMOSAIL_GPU_REGION_PROVIDER
#include "device_region.h"
#include <cstdint>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

namespace {
struct Region {
    dev_t device;
    ino_t inode;
    int anchor;
    int backing;
    off_t bytes;
    uint64_t references;
    Region *next;
};
std::mutex lock;
char directory[PATH_MAX];
Region *head;
unsigned count;
off_t used;
constexpr off_t limit = 128 << 20;

Region **find(int fd) {
    struct stat st{};
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size || !st.st_ino)
        return nullptr;
    Region **link = &head;
    while (*link && ((*link)->device != st.st_dev || (*link)->inode != st.st_ino))
        link = &(*link)->next;
    return *link ? link : nullptr;
}
}

extern "C" void harmosail_gpu_region_directory(const char *path) {
    std::lock_guard guard(lock);
    directory[0] = '\0';
    if (path && *path == '/' && strlen(path) < sizeof(directory))
        strcpy(directory, path);
}

extern "C" int harmosail_gpu_regions_ready() {
    std::lock_guard guard(lock);
    return directory[0] != '\0';
}

// backing and bytes come from the host graphics allocator.
extern "C" int harmosail_gpu_region_publish(int backing, off_t bytes) {
    std::lock_guard guard(lock);
    if (!directory[0] || bytes <= 0 || bytes > limit - used || count >= 2048) return -1;
    const int flags = fcntl(backing, F_GETFL);
    if (flags < 0 || (flags & O_ACCMODE) != O_RDWR) return -1;
    char name[PATH_MAX];
    int written = snprintf(name, sizeof(name), "%s/.harmosail-gpu-XXXXXX", directory);
    if (written < 0 || size_t(written) >= sizeof(name)) return -1;
    int anchor = mkostemp(name, O_CLOEXEC);
    if (anchor < 0) return -1;
    struct stat st{};
    if (unlink(name) || fstat(anchor, &st) || !S_ISREG(st.st_mode) || !st.st_ino) {
        close(anchor);
        return -1;
    }
    int data = fcntl(backing, F_DUPFD_CLOEXEC, 0);
    int token = data < 0 ? -1 : fcntl(anchor, F_DUPFD_CLOEXEC, 0);
    Region *region = token < 0 ? nullptr : static_cast<Region *>(malloc(sizeof(Region)));
    if (!region) {
        if (token >= 0) close(token);
        if (data >= 0) close(data);
        close(anchor);
        return -1;
    }
    *region = {st.st_dev, st.st_ino, anchor, data, bytes, 1, head};
    head = region;
    used += bytes;
    ++count;
    return token;
}

extern "C" void harmosail_gpu_region_retain(int fd) {
    std::lock_guard guard(lock);
    if (auto link = find(fd)) ++(*link)->references;
}

extern "C" void harmosail_gpu_region_release(int fd) {
    std::lock_guard guard(lock);
    auto link = find(fd);
    if (!link) return;
    Region *r = *link;
    if (--r->references) return;
    *link = r->next;
    used -= r->bytes;
    --count;
    close(r->anchor);
    close(r->backing);
    free(r);
}

extern "C" off_t harmosail_gpu_region_lookup(int token, int *backing) {
    std::lock_guard guard(lock);
    auto link = find(token);
    if (!link) return -1;
    if (backing) *backing = fcntl((*link)->backing, F_DUPFD_CLOEXEC, 0);
    return (*link)->bytes;
}
