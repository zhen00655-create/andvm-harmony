#include "session.hpp"
#include "machine.hpp"
#include <chrono>
#include <memory>
#include <vector>

namespace harmosail {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
Session::~Session() { stop(); }
void Session::stop() {
    running_ = false;
    if (worker_.joinable()) worker_.join();
}
void Session::start(const uint8_t* image, size_t size) {
    stop();
    auto machine = std::make_unique<Machine>(image, size);
    std::vector<uint8_t> bootImage(image, image + size);
    {
        std::lock_guard<std::mutex> lock(io_);
        input_.clear();
        output_.clear();
    }
    running_ = true;
    try {
        worker_ = std::thread([this, vm = std::move(machine), boot = std::move(bootImage)]() mutable {
            try {
                auto last = Clock::now();
                while (running_) {
                    auto now = Clock::now();
                    auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - last);
                    last += us;
                    auto event = vm->step(static_cast<uint32_t>(us.count()));
                    auto bytes = vm->takeOutput();
                    {
                        std::lock_guard<std::mutex> lock(io_);
                        if (!input_.empty() && vm->input(input_)) input_.clear();
                        output_.append(bytes);
                        if (output_.size() > 65536) output_.erase(0, output_.size() - 65536);
                    }
                    if (event == Machine::Event::powerOff) break;
                    if (event == Machine::Event::reboot) {
                        vm.reset();
                        vm = std::make_unique<Machine>(boot.data(), boot.size());
                        last = Clock::now();
                    }
                    if (event == Machine::Event::idle) std::this_thread::sleep_for(1ms);
                }
            } catch (const std::exception& e) {
                std::lock_guard<std::mutex> lock(io_);
                output_ += std::string("\nHarmoSail: ") + e.what() + "\n";
            }
            running_ = false;
        });
    } catch (...) {
        running_ = false;
        throw;
    }
}
bool Session::send(const std::string& bytes) {
    std::lock_guard<std::mutex> lock(io_);
    if (!running_ || input_.size() + bytes.size() > 8192) return false;
    input_ += bytes;
    return true;
}
std::string Session::read() {
    std::lock_guard<std::mutex> lock(io_);
    std::string bytes;
    bytes.swap(output_);
    return bytes;
}
}
