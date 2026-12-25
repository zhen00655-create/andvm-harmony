#include "machine.hpp"
#include "default64mbdtc.h"
#include <cstring>
#include <deque>
#include <stdexcept>
#include <vector>

namespace {
constexpr uint32_t ramSize = 64u << 20;
constexpr uint32_t ramBase = 0x80000000;
constexpr uint32_t uart = 0x10000000;
constexpr uint32_t syscon = 0x11100000;

struct Serial {
    std::deque<uint8_t> input;
    std::string output;
    uint8_t lineControl = 0;
    uint8_t divisor[2]{};

    void write(uint32_t addr, uint8_t value) {
        if (addr == uart + 3) lineControl = value;
        if ((lineControl & 0x80) && (addr == uart || addr == uart + 1)) {
            divisor[addr - uart] = value;
        } else if (addr == uart) {
            output.push_back(static_cast<char>(value));
        }
    }

    uint32_t read(uint32_t addr) {
        if (addr == uart + 3) return lineControl;
        if ((lineControl & 0x80) && (addr == uart || addr == uart + 1)) return divisor[addr - uart];
        if (addr == uart + 5) return 0x60 | !input.empty();
        if (addr != uart || input.empty()) return 0;
        auto value = input.front();
        input.pop_front();
        return value;
    }
};

template<class T> T load(const uint8_t* data) {
    T value;
    std::memcpy(&value, data, sizeof value);
    return value;
}
template<class T> void store(uint8_t* data, T value) {
    std::memcpy(data, &value, sizeof value);
}

#define MINIRV32_CUSTOM_MEMORY_BUS
#define MINIRV32_LOAD4(ofs) load<uint32_t>(image + (ofs))
#define MINIRV32_LOAD2(ofs) load<uint16_t>(image + (ofs))
#define MINIRV32_LOAD1(ofs) image[(ofs)]
#define MINIRV32_LOAD2_SIGNED(ofs) load<int16_t>(image + (ofs))
#define MINIRV32_LOAD1_SIGNED(ofs) load<int8_t>(image + (ofs))
#define MINIRV32_STORE4(ofs,val) store<uint32_t>(image + (ofs), val)
#define MINIRV32_STORE2(ofs,val) store<uint16_t>(image + (ofs), val)
#define MINIRV32_STORE1(ofs,val) image[(ofs)] = val
#define MINI_RV32_RAM_SIZE ramSize
#define MINIRV32_IMPLEMENTATION
#define MINIRV32_STEPPROTO static int32_t stepCpu(MiniRV32IMAState* state, uint8_t* image, Serial& serial, uint32_t elapsedUs, int count)
#define MINIRV32_HANDLE_MEM_LOAD_CONTROL(addr,val) do { \
    if ((addr) == 0x1100bffc) (val) = state->timerh; \
    else if ((addr) == 0x1100bff8) (val) = state->timerl; \
    else (val) = serial.read(addr); \
} while (false)
#define MINIRV32_HANDLE_MEM_STORE_CONTROL(addr,val) do { \
    if ((addr) >= uart && (addr) <= uart + 7) serial.write((addr), (val)); \
    if ((addr) == 0x11004004) state->timermatchh = (val); \
    if ((addr) == 0x11004000) state->timermatchl = (val); \
    if ((addr) == syscon && ((val) == 0x5555 || (val) == 0x7777)) return (val); \
} while (false)
#include "mini-rv32ima.h"
}

namespace harmosail {
struct Machine::Impl {
    MiniRV32IMAState cpu{};
    std::vector<uint8_t> ram = std::vector<uint8_t>(ramSize);
    Serial serial;
};

Machine::Machine(const uint8_t* image, size_t size) {
    // The supplied DTS advertises the first 64 MiB minus 16 KiB as usable.
    constexpr uint32_t dtbOffset = ramSize - 0x4000;
    static_assert(sizeof(default64mbdtb) <= 0x4000);
    if (!image || size < 64 || size > dtbOffset || std::memcmp(image + 48, "RISCV", 5) != 0)
        throw std::invalid_argument("Expected an uncompressed RISC-V Linux Image");
    impl_ = std::make_unique<Impl>();
    auto& m = *impl_;
    std::memcpy(m.ram.data(), image, size);
    std::memcpy(m.ram.data() + dtbOffset, default64mbdtb, sizeof(default64mbdtb));
    m.cpu.pc = ramBase;
    m.cpu.regs[11] = ramBase + dtbOffset;
    m.cpu.extraflags = 3;
}
Machine::~Machine() = default;

Machine::Event Machine::step(uint32_t microseconds) {
    auto& m = *impl_;
    switch (stepCpu(&m.cpu, m.ram.data(), m.serial, microseconds, 4096)) {
        case 1: return Event::idle;
        case 0x5555: return Event::powerOff;
        case 0x7777: return Event::reboot;
        default: return Event::running;
    }
}
bool Machine::input(const std::string& bytes) {
    auto& queue = impl_->serial.input;
    if (queue.size() + bytes.size() > 16384) return false;
    queue.insert(queue.end(), bytes.begin(), bytes.end());
    return true;
}
std::string Machine::takeOutput() {
    std::string bytes;
    bytes.swap(impl_->serial.output);
    return bytes;
}
}
