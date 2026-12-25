// SPDX-License-Identifier: GPL-2.0-or-later
#include "memory/shared_backing.hpp"
#include <cerrno>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <utility>

namespace uml::memory {
// The HarmoSail MMU receives file-backed RAM. Each view owns its mmap.
SharedBackingView::SharedBackingView(void *p, std::size_t size, bool owns) noexcept
    : data_(p), size_(size), owns_mapping_(owns) {}

SharedBackingView::SharedBackingView(SharedBackingView &&other) noexcept {
    *this = std::move(other);
}
SharedBackingView &SharedBackingView::operator=(SharedBackingView &&other) noexcept {
    if (this != &other) {
        reset();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
        owns_mapping_ = std::exchange(other.owns_mapping_, false);
    }
    return *this;
}
SharedBackingView::~SharedBackingView() { reset(); }
void SharedBackingView::reset() noexcept {
    if (owns_mapping_) munmap(data_, size_);
    data_ = nullptr;
    size_ = 0;
    owns_mapping_ = false;
}

SharedBackingView acquire_shared_backing_view(int fd, std::uint64_t offset,
        std::size_t length, int protection) noexcept {
    struct stat st{};
    if (fstat(fd, &st) < 0) return {};
    if ((protection & ~(PROT_READ | PROT_WRITE)) || !length ||
            st.st_size < 0 || offset > static_cast<std::uint64_t>(st.st_size) ||
            length > static_cast<std::uint64_t>(st.st_size) - offset) {
        errno = EINVAL;
        return {};
    }
    void *p = mmap(nullptr, length, protection, MAP_SHARED, fd, static_cast<off_t>(offset));
    return p == MAP_FAILED ? SharedBackingView{} : SharedBackingView{p, length, true};
}
} // namespace uml::memory
