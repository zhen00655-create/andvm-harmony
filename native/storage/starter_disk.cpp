// SPDX-License-Identifier: GPL-2.0-or-later
#include "starter_disk.hpp"
#include <zstd.h>
#include <algorithm>
#include <cerrno>
#include <limits>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
void systemFailure(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}
void appendBlock(int fd, const char* bytes, size_t size) {
    if (std::all_of(bytes, bytes + size, [](char b) { return b == 0; })) {
        if (lseek(fd, static_cast<off_t>(size), SEEK_CUR) < 0) systemFailure("lseek");
        return;
    }
    while (size) {
        const ssize_t n = write(fd, bytes, size);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) systemFailure("write");
        if (!n) throw std::runtime_error("No progress writing disk image");
        bytes += n;
        size -= static_cast<size_t>(n);
    }
}
}

int64_t harmosail::decompressStarter(int source, int destination, int64_t offset, int64_t length) {
    if (offset < 0 || length < -1 || (length < 0 && offset != 0) ||
        (length >= 0 && offset > std::numeric_limits<off_t>::max() - length))
        throw std::invalid_argument("Invalid resource extent");
    struct stat st{};
    if (fstat(destination, &st) < 0) systemFailure("fstat");
    if (!S_ISREG(st.st_mode) || st.st_size || lseek(destination, 0, SEEK_CUR) != 0)
        throw std::invalid_argument("Expected a new empty disk image");
    std::unique_ptr<ZSTD_DStream, decltype(&ZSTD_freeDStream)> stream(ZSTD_createDStream(), ZSTD_freeDStream);
    if (!stream) throw std::bad_alloc();
    // The packaging tool measures nonzero 64 KiB blocks to budget the first
    // launch. Keep these disk boundaries independent of compressed reads.
    std::vector<char> in(ZSTD_DStreamInSize()), out(64 * 1024);
    size_t buffered = 0;
    off_t size = 0;
    size_t remaining = ZSTD_initDStream(stream.get());
    if (ZSTD_isError(remaining)) throw std::runtime_error(ZSTD_getErrorName(remaining));
    while (true) {
        if (length == 0) break;
        const ssize_t n = length < 0 ? read(source, in.data(), in.size())
            : pread(source, in.data(), static_cast<size_t>(std::min<int64_t>(length, in.size())), offset);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) systemFailure("read");
        if (!n) {
            if (length > 0) throw std::runtime_error("Truncated resource extent");
            break;
        }
        if (length > 0) { offset += n; length -= n; }
        ZSTD_inBuffer input{in.data(), static_cast<size_t>(n), 0};
        while (true) {
            ZSTD_outBuffer output{out.data(), out.size(), buffered};
            const size_t previous = input.pos;
            remaining = ZSTD_decompressStream(stream.get(), &output, &input);
            if (ZSTD_isError(remaining)) throw std::runtime_error(ZSTD_getErrorName(remaining));
            const auto produced = output.pos - buffered;
            if (!produced && input.pos == previous && input.pos < input.size)
                throw std::runtime_error("Stalled zstd stream");
            if (std::numeric_limits<off_t>::max() - size < static_cast<off_t>(produced))
                throw std::length_error("Disk image exceeds file offset range");
            buffered = output.pos;
            if (buffered == out.size()) {
                appendBlock(destination, out.data(), buffered);
                buffered = 0;
            }
            size += static_cast<off_t>(produced);
            if (input.pos == input.size && (remaining == 0 || output.pos < output.size)) break;
        }
    }
    if (remaining || !size) throw std::runtime_error("Incomplete or empty zstd disk image");
    if (buffered) appendBlock(destination, out.data(), buffered);
    if (ftruncate(destination, size) < 0) systemFailure("ftruncate");
    if (fsync(destination) < 0) systemFailure("fsync");
    if (fstat(destination, &st) < 0) systemFailure("fstat");
    return static_cast<int64_t>(st.st_blocks) * 512;
}
