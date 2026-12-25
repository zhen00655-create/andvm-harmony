// SPDX-License-Identifier: GPL-2.0-only
#include "uml_terminal.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

using namespace std::chrono_literals;

int main(int argc, char** argv) {
    namespace uml = harmosail::uml;
    const bool withKernel = argc == 2;
    for (int round = 0; round < 2; ++round) {
        if (uml::running() || uml::send("uname\n")) return 1;
        uml::start(withKernel ? argv[1] : "/harmosail-missing-directory");
        std::string output;
        bool sent = false;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline) {
            const bool active = uml::running();
            output += uml::read();
            if (withKernel && !sent && output.find("BusyBox v") != std::string::npos)
                sent = uml::send("echo HARMOSAIL-$((3*17))\n");
            if (output.find("HARMOSAIL-51") != std::string::npos || !active) break;
            std::this_thread::sleep_for(5ms);
        }
        uml::stop();
        const auto stopped = uml::statistics();
        if (stopped.cpuUs != -1 || stopped.scanoutUpdates != -1) return 1;
        const char* expected = withKernel ? "HARMOSAIL-51" : "ARM64 UML: ";
        if (output.find(expected) == std::string::npos || uml::running()) {
            std::fputs(output.c_str(), stderr);
            return 1;
        }
    }
    uml::stop();
    return 0;
}
