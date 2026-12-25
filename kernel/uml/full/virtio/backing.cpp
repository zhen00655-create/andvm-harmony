// SPDX-License-Identifier: GPL-2.0-or-later
#include "memory/shared_backing.hpp"
#include "device_region.h"
#include <cerrno>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <utility>

namespace uml::memory {
SharedBackingView::SharedBackingView(void* data, std::size_t size, bool owns) noexcept
    : data_(data), size_(size), owns_mapping_(owns) {}
SharedBackingView::SharedBackingView(SharedBackingView&& other) noexcept { *this = std::move(other); }
SharedBackingView& SharedBackingView::operator=(SharedBackingView&& other) noexcept {
    if (this != &other) {
        reset();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
        owns_mapping_ = std::exchange(other.owns_mapping_, false);
    }
    return *this;
}
void SharedBackingView::reset() noexcept {
    if (owns_mapping_) munmap(data_, size_);
    data_ = nullptr;
    size_ = 0;
    owns_mapping_ = false;
}
SharedBackingView::~SharedBackingView() { reset(); }
SharedBackingView acquire_gpu_backing_view(int fd, std::uint64_t offset, std::size_t length) noexcept {
#ifdef __OHOS__
    const off_t extent = harmosail_device_region_size(fd);
    if (extent < 0 || !length || offset > static_cast<std::uint64_t>(extent) ||
        length > static_cast<std::uint64_t>(extent) - offset)
        return {};
    void *view = harmosail_device_region_map(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, static_cast<off_t>(offset));
    return view == MAP_FAILED ? SharedBackingView{} : SharedBackingView(view, length, true);
#else
    return acquire_shared_backing_view(fd, offset, length, PROT_READ | PROT_WRITE);
#endif
}
SharedBackingView acquire_shared_backing_view(int fd, std::uint64_t offset, std::size_t length, int prot) noexcept {
    struct stat st{};
    if (fstat(fd, &st)) return {};
    if (!S_ISREG(st.st_mode) || st.st_size < 0 || !length || offset > static_cast<std::uint64_t>(st.st_size) ||
        length > static_cast<std::uint64_t>(st.st_size) - offset || (prot & ~(PROT_READ | PROT_WRITE))) {
        errno = EINVAL;
        return {};
    }
    void* p = mmap(nullptr, length, prot, MAP_SHARED, fd, static_cast<off_t>(offset));
    return p == MAP_FAILED ? SharedBackingView{} : SharedBackingView(p, length, true);
}
}
