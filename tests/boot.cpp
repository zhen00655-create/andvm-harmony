#include "session.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(file), {}};
    harmosail::Session session;
    try {
        session.start(nullptr, 0);
        return 3;
    } catch (const std::invalid_argument&) {}
    session.start(image.data(), image.size());
    std::string log;
    bool loggedIn = false;
    bool sent = false;
    bool shutdown = false;
    auto deadline = std::chrono::steady_clock::now() + 90s;
    while (std::chrono::steady_clock::now() < deadline && session.running()) {
        auto bytes = session.read();
        std::cout << bytes << std::flush;
        log += bytes;
        if (!loggedIn && log.find("buildroot login:") != log.npos) loggedIn = session.send("root\r");
        if (!sent && loggedIn && log.find("~ # ") != log.npos) {
            sent = session.send("uname -sm; echo GUEST_RESULT=$((6*7)); echo fs-roundtrip >/tmp/harmosail; cat /tmp/harmosail\r");
        }
        if (!shutdown && log.find("\nfs-roundtrip") != log.npos) shutdown = session.send("poweroff -f\r");
        std::this_thread::sleep_for(20ms);
    }
    auto finalBytes = session.read();
    log += finalBytes;
    std::cout << finalBytes;
    if (session.running() || log.find("Linux riscv32") == log.npos ||
        log.find("GUEST_RESULT=42") == log.npos || log.find("\nfs-roundtrip") == log.npos) return 1;
    session.start(image.data(), image.size());
    session.stop();
    return session.running() || session.send("x");
}
