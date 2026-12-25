#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace harmosail {
class Session {
public:
    ~Session();
    void start(const uint8_t* image, size_t size);
    void stop();
    bool send(const std::string& bytes);
    bool running() const { return running_.load(); }
    std::string read();

private:
    std::mutex io_;
    std::string input_;
    std::string output_;
    std::atomic<bool> running_{false};
    std::thread worker_;
};
}
