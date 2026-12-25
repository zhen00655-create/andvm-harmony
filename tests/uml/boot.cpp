// SPDX-License-Identifier: GPL-2.0-only
#include "uml_boot.hpp"
#include <cerrno>
#include <cstdio>
int main() {
    const auto result = harmosail::bootUml(0xa12b9876);
    std::printf("status=%d ram=%lu stack=%lu cmdline=%s\n%s", result.error, result.ramBytes,
                result.stackBytes, result.commandLine.c_str(), result.log.c_str());
    if (result.error || result.ramBytes != (48UL << 20) ||
        result.commandLine.find("harmosail.boot=a12b9876") == std::string::npos ||
        result.commandLine.find("mem=") != std::string::npos ||
        result.log.find("\nHarmoSail initramfs: /init and AArch64 /bin/busybox, ") == std::string::npos ||
        result.log.find("Linux version 6.18.60") != 0) return 1;
    return harmosail::bootUml(1).error == -EALREADY ? 0 : 1;
}
