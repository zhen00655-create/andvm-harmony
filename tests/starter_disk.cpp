// SPDX-License-Identifier: GPL-2.0-or-later
#include "starter_disk.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using File = std::unique_ptr<FILE, decltype(&fclose)>;
File temporary() {
    File f(tmpfile(), fclose);
    if (!f) throw std::runtime_error("tmpfile failed");
    return f;
}
bool rejects(int input) {
    auto out = temporary();
    try { harmosail::decompressStarter(input, fileno(out.get())); }
    catch (const std::exception&) { return true; }
    return false;
}
}
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    File source(fopen(argv[1], "rb"), fclose);
    if (!source) return 1;
    auto disk = temporary();
    auto copy = temporary();
    harmosail::decompressStarter(fileno(source.get()), fileno(disk.get()));
    struct stat st{};
    if (fstat(fileno(disk.get()), &st) || st.st_size != 1048584) return 1;
    rewind(disk.get());
    std::array<unsigned char, 8192> block{};
    if (fread(block.data(), 1, 8, disk.get()) != 8 || memcmp(block.data(), "EFI PART", 8)) return 1;
    size_t n;
    while ((n = fread(block.data(), 1, block.size(), disk.get())) != 0)
        for (size_t i = 0; i < n; ++i) if (block[i]) return 1;
    if (!feof(disk.get()) || !rejects(fileno(copy.get()))) return 1;
    rewind(source.get());
    n = fread(block.data(), 1, block.size(), source.get());
    if (n < 2 || !feof(source.get()) || fwrite(block.data(), 1, n-1, copy.get()) != n-1) return 1;
    rewind(copy.get());
    if (!rejects(fileno(copy.get()))) return 1;
    auto package = temporary();
    auto bundled = temporary();
    if (fputc(1, package.get()) == EOF || fwrite(block.data(), 1, n, package.get()) != n ||
        fputc(2, package.get()) == EOF || fflush(package.get())) return 1;
    harmosail::decompressStarter(fileno(package.get()), fileno(bundled.get()), 1, n);
    if (fstat(fileno(bundled.get()), &st) || st.st_size != 1048584) return 1;
    auto truncated = temporary();
    try { harmosail::decompressStarter(fileno(package.get()), fileno(truncated.get()), 1, n - 1); }
    catch (const std::exception&) { return 0; }
    return 1;
}
