#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace harmosail {
// Single-threaded machine. Session owns scheduling and cross-thread I/O.
class Machine {
public:
    enum class Event { running, idle, powerOff, reboot };
    Machine(const uint8_t* image, size_t size);
    ~Machine();
    Event step(uint32_t microseconds);
    bool input(const std::string& bytes);
    std::string takeOutput();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
