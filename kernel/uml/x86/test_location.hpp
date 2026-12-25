// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#if __has_include(<source_location>)
#include <source_location>
#endif
namespace harmosail::x86 {
#ifdef __cpp_lib_source_location
using std::source_location;
#else
struct source_location {
    const char* file;
    unsigned number;
    static constexpr source_location current(const char* file = __builtin_FILE(),
                                             unsigned line = __builtin_LINE()) noexcept
    {
        return {file, line};
    }
    constexpr const char* file_name() const noexcept { return file; }
    constexpr unsigned line() const noexcept { return number; }
};
#endif
}
