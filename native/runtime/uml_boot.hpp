#pragma once
#include <cstdint>
#include <string>

namespace harmosail {
struct UmlBootResult {
    int error = 0;
    std::string log;
    std::string commandLine;
    unsigned long ramBytes = 0;
    unsigned long stackBytes = 0;
};
// The signed kernel image holds process-lifetime boot globals. One cold boot per process.
UmlBootResult bootUml(std::uint32_t challenge);
}
