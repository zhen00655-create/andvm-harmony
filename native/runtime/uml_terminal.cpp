// SPDX-License-Identifier: GPL-2.0-only
#include "uml_terminal.hpp"
#include "../../kernel/uml/full/port/host.h"
#include <atomic>
#include <array>
#include <cerrno>
#include <chrono>
#include <pthread.h>
#include <time.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace harmosail::uml {
namespace {
struct Pipe {
    int ends[2] = {-1, -1};
    void closeBoth() {
        for (int& fd : ends) {
            if (fd >= 0) close(fd);
            fd = -1;
        }
    }
    void openBoth() {
#ifdef __APPLE__
        if (pipe(ends) != 0)
            throw std::system_error(errno, std::generic_category(), "pipe");
        for (int fd : ends) {
            if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
                throw std::system_error(errno, std::generic_category(), "fcntl");
        }
#else
        if (pipe2(ends, O_CLOEXEC) != 0)
            throw std::system_error(errno, std::generic_category(), "pipe2");
#endif
    }
};
void nonBlocking(int fd) {
    int mode = fcntl(fd, F_GETFL);
    if (mode < 0 || fcntl(fd, F_SETFL, mode | O_NONBLOCK) < 0)
        throw std::system_error(errno, std::generic_category(), "fcntl");
}
struct Terminal {
    std::thread thread;
    std::atomic<bool> stopping{false}, active{false};
    std::atomic<const char*> endReason{"stopped"};
    Pipe input, output;
    std::mutex logMutex;
    std::string earlyLog;
    ~Terminal() {
        stopping.store(true);
        if (thread.joinable()) thread.join();
        input.closeBoth();
        output.closeBoth();
    }
};
Terminal terminal;
using ReadFrame = uint64_t (*)(uint64_t, void*, size_t);
std::mutex displayMutex;
int sessionRamFd = -1;
#ifndef __APPLE__
clockid_t carrierClock;
long long (*secondaryCpuUs)() = nullptr;
bool haveCarrierClock = false;
#endif
ReadFrame copyFrame = nullptr;
uint64_t (*surfaceTick)(uint64_t, bool) = nullptr;
void (*notifyDesktop)(int) = nullptr;
uint32_t (*readDimensions)() = nullptr;
bool (*requestMode)(unsigned, unsigned) = nullptr;
decltype(&harmosail_display_memory_v1) readDisplayMemory = nullptr;
decltype(&harmosail_virgl_holders_v1) readHolders = nullptr;
decltype(&harmosail_venus_holders_v1) readVenusHolders = nullptr;
int (*guestAsleep)() = nullptr;
void (*wakeGuest)() = nullptr;
int (*resumeSpace)() = nullptr;
void (*changeBackground)(int) = nullptr;
bool hiddenDuringBoot = false;
bool sessionVisible = true;
// An event received during boot can be replayed without extending its lifetime.
int64_t pressureDeadlineNs = 0;
void (*guestPressure)(int64_t) = nullptr;
void (*trimGraphics)() = nullptr;
void (*changeVisibility)(int) = nullptr;
int (*takeRestart)() = nullptr;
using TouchEvent = void (*)(unsigned, unsigned, unsigned, unsigned);
TouchEvent touchEvent = nullptr;
using KeyEvent = bool (*)(unsigned, bool);
KeyEvent keyEvent = nullptr;
using MouseEvent = bool (*)(int, int, unsigned, int, int);
MouseEvent mouseEvent = nullptr;
using ContextClick = bool (*)(unsigned, unsigned);
ContextClick contextClick = nullptr;
int (*receiverPower)() = nullptr;
void (*receiverClear)() = nullptr;
void (*receiverReport)(double, double, double, int64_t, bool) = nullptr;
bool (*microphoneEnable)(bool) = nullptr;
void (*captureAllowed)(int) = nullptr;
int (*sshForward)(int) = nullptr;
std::atomic<unsigned> ramLimit{0}, cpuLimit{0};
std::atomic<bool> rootGrowthAvailable{false};
std::atomic<bool> starterAvailable{false};

// The UI owns the pipe handles. The vCPU writes boot diagnostics to this
// buffer and uses the two guest pipe ends for the real tty0 channel.
void log(const char* s, size_t n) {
    std::lock_guard<std::mutex> lock(terminal.logMutex);
    terminal.earlyLog.append(s, n);
    if (terminal.earlyLog.size() > 65536)
        terminal.earlyLog.erase(0, terminal.earlyLog.size() - 65536);
}
int stopping() { return terminal.stopping.load(); }

void boot(std::string filesDir, unsigned requestedMiB, unsigned rootMiB, std::string image, bool spaceTest, unsigned requestedCpus) {
    void* lib = nullptr;
    int ram = -1;
    try {
        const bool android = image.size() >= 8 && image.compare(image.size() - 8, 8, ".android") == 0;
        lib = dlopen(android ? "libharmosail_android.so" :
                     "libharmosail_linux.so",
                     RTLD_NOW | RTLD_LOCAL);
        if (!lib) throw std::runtime_error(dlerror());
        if (!android) {
            auto identity = reinterpret_cast<const char* (*)()>(dlsym(lib, "harmosail_user_backend"));
            auto setAot = reinterpret_cast<void (*)(int)>(dlsym(lib, "harmosail_set_aot_enabled"));
            const std::string expected = "kernarium";
            if (!identity || identity() != expected || !setAot)
                throw std::runtime_error("Userspace backend identity/control mismatch");
            setAot(0);
            const std::string message = "Userspace backend: " + expected +
                "; AOT: off\n";
            log(message.data(), message.size());
        }
        auto run = reinterpret_cast<decltype(&harmosail_native_run)>(dlsym(lib, "harmosail_native_run"));
        if (!run) throw std::runtime_error(dlerror());
        std::string name = filesDir + "/uml-ram-XXXXXX";
        ram = mkstemp(name.data());
        if (ram < 0) throw std::system_error(errno, std::generic_category(), "guest RAM");
        if (unlink(name.c_str()) < 0) throw std::system_error(errno, std::generic_category(), "unlink RAM");
        auto runDisk = reinterpret_cast<decltype(&harmosail_native_run_v2)>(dlsym(lib, "harmosail_native_run_v2"));
        auto runVolume = reinterpret_cast<decltype(&harmosail_native_run_v3)>(dlsym(lib, "harmosail_native_run_v3"));
        auto runStarter = reinterpret_cast<decltype(&harmosail_native_run_v4)>(dlsym(lib, "harmosail_native_run_v4"));
        {
            std::lock_guard<std::mutex> lock(displayMutex);
            sessionRamFd = ram;
            notifyDesktop = android ? nullptr : reinterpret_cast<decltype(notifyDesktop)>(dlsym(lib, "harmosail_set_desktop_requested"));
            if (notifyDesktop) notifyDesktop(0);
            surfaceTick = reinterpret_cast<decltype(surfaceTick)>(dlsym(lib,"harmosail_desktop_surface"));
            readHolders = reinterpret_cast<decltype(readHolders)>(dlsym(lib, "harmosail_virgl_holders_v1"));
            readVenusHolders = reinterpret_cast<decltype(readVenusHolders)>(dlsym(lib, "harmosail_venus_holders_v1"));
            readDisplayMemory = reinterpret_cast<decltype(readDisplayMemory)>(dlsym(lib, "harmosail_display_memory_v1"));
#ifndef __APPLE__
            // The caller is CPU0. SMP kernels expose the other carriers' clocks.
            secondaryCpuUs = reinterpret_cast<decltype(secondaryCpuUs)>(dlsym(lib, "harmosail_secondary_cpu_us"));
            haveCarrierClock = pthread_getcpuclockid(pthread_self(), &carrierClock) == 0;
#endif
            auto enableSpaceMonitor = reinterpret_cast<void (*)(int)>(dlsym(lib, "harmosail_space_monitor_enable"));
            if (enableSpaceMonitor) enableSpaceMonitor(spaceTest);
            changeBackground = android ? nullptr : reinterpret_cast<decltype(changeBackground)>(dlsym(lib, "harmosail_guest_background"));
            if (changeBackground) changeBackground(hiddenDuringBoot);
            changeVisibility = android ? nullptr : reinterpret_cast<decltype(changeVisibility)>(dlsym(lib, "harmosail_session_visible"));
            guestPressure = android ? nullptr : reinterpret_cast<decltype(guestPressure)>(dlsym(lib, "harmosail_pressure_deadline"));
            trimGraphics = android ? nullptr : reinterpret_cast<decltype(trimGraphics)>(dlsym(lib, "harmosail_trim_graphics"));
            if (guestPressure) guestPressure(pressureDeadlineNs);
            takeRestart = android ? nullptr : reinterpret_cast<decltype(takeRestart)>(dlsym(lib, "harmosail_take_restart_notice"));
            if (changeVisibility) changeVisibility(sessionVisible);
            resumeSpace = reinterpret_cast<decltype(resumeSpace)>(dlsym(lib, "harmosail_space_resume"));
            guestAsleep = reinterpret_cast<decltype(guestAsleep)>(dlsym(lib, "harmosail_guest_asleep"));
            wakeGuest = reinterpret_cast<decltype(wakeGuest)>(dlsym(lib, "harmosail_guest_wake"));
            keyEvent = reinterpret_cast<KeyEvent>(dlsym(lib, "harmosail_keyboard_event"));
            contextClick = reinterpret_cast<ContextClick>(dlsym(lib, "harmosail_context_click"));
            mouseEvent = reinterpret_cast<MouseEvent>(dlsym(lib, "harmosail_mouse_event"));
            receiverPower = reinterpret_cast<decltype(receiverPower)>(dlsym(lib, "harmosail_gnss_power"));
            receiverClear = reinterpret_cast<decltype(receiverClear)>(dlsym(lib, "harmosail_gnss_clear"));
            receiverReport = reinterpret_cast<decltype(receiverReport)>(dlsym(lib, "harmosail_gnss_report"));
            captureAllowed = reinterpret_cast<decltype(captureAllowed)>(dlsym(lib, "harmosail_set_capture_allowed"));
            sshForward = reinterpret_cast<decltype(sshForward)>(dlsym(lib, "harmosail_ssh_forward"));
            if (captureAllowed) captureAllowed(0);
            microphoneEnable = reinterpret_cast<decltype(microphoneEnable)>(dlsym(lib, "harmosail_microphone_enable"));
            touchEvent = reinterpret_cast<TouchEvent>(dlsym(lib, "harmosail_touch_event"));
            readDimensions = reinterpret_cast<decltype(readDimensions)>(dlsym(lib, "harmosail_display_dimensions"));
            requestMode = reinterpret_cast<decltype(requestMode)>(dlsym(lib, "harmosail_display_request_mode"));
            copyFrame = reinterpret_cast<ReadFrame>(dlsym(lib, "harmosail_display_frame"));
        }
        rootGrowthAvailable.store(runVolume != nullptr);
        starterAvailable.store(runStarter != nullptr);
        auto ramMiB = reinterpret_cast<unsigned (*)()>(dlsym(lib, "harmosail_guest_ram_mib"));
        unsigned size = ramMiB ? ramMiB() : 96;
        auto maxRam = reinterpret_cast<unsigned (*)()>(dlsym(lib, "harmosail_guest_max_ram_mib"));
        unsigned limit = maxRam ? maxRam() : (size == 256 ? 384 : size);
        ramLimit.store(limit);
        if (requestedMiB && requestedMiB <= limit) size = requestedMiB;
        std::string memory = "mem=" + std::to_string(size) + "M";
        std::array<std::string, 9> cmd = {"linux", memory, "rdinit=/init", "console=tty0",
            "con0=fd:" + std::to_string(terminal.input.ends[0]) + ",fd:" + std::to_string(terminal.output.ends[1]),
            "con=null", "lpj=1000000", "earlyprintk", "ubd0=harmosail-data"};
        auto maxCpus = reinterpret_cast<decltype(&harmosail_guest_max_cpus)>(dlsym(lib, "harmosail_guest_max_cpus"));
        unsigned available = maxCpus ? maxCpus() : 1;
        cpuLimit.store(available);
        std::string cpus;
        int argc = static_cast<int>(cmd.size());
        std::array<char*, 12> argv{};
        for (size_t i = 0; i < cmd.size(); ++i) argv[i] = cmd[i].data();
        if (runStarter && maxCpus && requestedCpus) {
            cpus = "ncpus=" + std::to_string(requestedCpus < available ? requestedCpus : available);
            argv[argc++] = cpus.data();
        }
        char deferredDesktop[] = "harmosail_desktop=on-demand";
        if (!android && !image.empty() && notifyDesktop) argv[argc++] = deferredDesktop;
        harmosail_host hooks{ram, log, stopping};
        int rc;
        if (runStarter) {
            rc = runStarter(&hooks, argc, argv.data(), filesDir.c_str(), rootMiB, image.c_str());
        } else if (runVolume) {
            rc = runVolume(&hooks, static_cast<int>(cmd.size()), argv.data(), filesDir.c_str(), rootMiB);
        } else if (runDisk) {
            rc = runDisk(&hooks, static_cast<int>(cmd.size()), argv.data(), filesDir.c_str());
        } else {
            argv[cmd.size() - 1] = nullptr;
            rc = run(&hooks, static_cast<int>(cmd.size() - 1), argv.data());
        }
        auto endKind = reinterpret_cast<decltype(&harmosail_guest_end_kind)>(dlsym(lib, "harmosail_guest_end_kind"));
        const auto kind = endKind ? endKind() : HARMOSAIL_END_UNKNOWN;
        if (kind == HARMOSAIL_END_RESTART && rc == 1) terminal.endReason.store("restart");
        else if (kind == HARMOSAIL_END_BOOTLOADER) terminal.endReason.store("bootloader");
        else if (rc && rc != -ECANCELED) throw std::runtime_error("kernel status " + std::to_string(rc));
        else if (!rc && kind == HARMOSAIL_END_POWER_OFF) terminal.endReason.store("poweroff");
        else if (!rc && kind == HARMOSAIL_END_HALT) terminal.endReason.store("halt");
    } catch (const std::exception& ex) {
        terminal.endReason.store("error");
        auto message = std::string("\nARM64 UML: ") + ex.what() + "\n";
        log(message.data(), message.size());
    }
    {
        std::lock_guard<std::mutex> lock(displayMutex);
        sessionRamFd = -1;
#ifndef __APPLE__
        haveCarrierClock = false;
        secondaryCpuUs = nullptr;
#endif
        copyFrame = nullptr;
        surfaceTick = nullptr;
        notifyDesktop = nullptr;
        readDimensions = nullptr;
        requestMode = nullptr;
        readDisplayMemory = nullptr;
        readHolders = nullptr;
        readVenusHolders = nullptr;
        takeRestart = nullptr;
        guestPressure = nullptr;
        trimGraphics = nullptr;
        changeVisibility = nullptr;
        changeBackground = nullptr;
        hiddenDuringBoot = false;
        resumeSpace = nullptr;
        guestAsleep = nullptr;
        wakeGuest = nullptr;
        touchEvent = nullptr;
        keyEvent = nullptr;
        contextClick = nullptr;
        mouseEvent = nullptr;
        if (microphoneEnable) microphoneEnable(false);
        microphoneEnable = nullptr;
        captureAllowed = nullptr;
        sshForward = nullptr;
        receiverPower = nullptr;
        receiverClear = nullptr;
        receiverReport = nullptr;
    }
    if (lib) dlclose(lib);
    if (ram >= 0) close(ram);
    terminal.active.store(false);
}
}

bool supportsRamMiB(double size) {
    return size == 0 || size == 128 || size == 256 || size == 384 || size == 512 ||
           size == 768 || size == 1024 || size == 1536 || size == 2048;
}

void start(const std::string& filesDir, unsigned memoryMiB, unsigned rootMiB, const std::string& image, bool spaceTest, unsigned requestedCpus) {
    if (requestedCpus > 2) throw std::invalid_argument("Unsupported vCPU count");
    if (!supportsRamMiB(memoryMiB)) throw std::invalid_argument("Unsupported guest RAM size");
    if (rootMiB != 0 && rootMiB != 1024 && rootMiB != 2048 && rootMiB != 4096 && rootMiB != 8192) throw std::invalid_argument("Unsupported root disk capacity");
    if (running()) return;
    stop();
    terminal.earlyLog.clear();
    try {
        terminal.input.openBoth();
        terminal.output.openBoth();
        nonBlocking(terminal.input.ends[1]);
        nonBlocking(terminal.output.ends[0]);
        nonBlocking(terminal.output.ends[1]);
        terminal.stopping.store(false);
        terminal.endReason.store("stopped");
        terminal.active.store(true);
        terminal.thread = std::thread(boot, filesDir, memoryMiB, rootMiB, image, spaceTest, requestedCpus);
    } catch (...) {
        terminal.active.store(false);
        terminal.input.closeBoth();
        terminal.output.closeBoth();
        throw;
    }
}
int sleepState() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return guestAsleep ? guestAsleep() : 0;
}
void setMemoryPressure(bool critical) {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return;
    std::lock_guard<std::mutex> lock(displayMutex);
    pressureDeadlineNs = critical ? (static_cast<int64_t>(now.tv_sec) + 240) * 1000000000 + now.tv_nsec : 0;
    if (guestPressure) guestPressure(pressureDeadlineNs);
    if (critical && trimGraphics) trimGraphics();
}
void setSessionVisible(bool visible) {
    std::lock_guard<std::mutex> lock(displayMutex);
    sessionVisible = visible;
    if (changeVisibility) changeVisibility(visible);
}
bool takeRestartNotice() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return takeRestart && takeRestart();
}
bool setBackground(bool hidden) {
    std::lock_guard<std::mutex> lock(displayMutex);
    hiddenDuringBoot = hidden && terminal.active.load();
    if (!changeBackground) return false;
    changeBackground(hiddenDuringBoot);
    return true;
}
bool resumeForSpace() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return resumeSpace && resumeSpace();
}
void wake() {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (wakeGuest) wakeGuest();
}
void stop() {
    terminal.stopping.store(true);
    wake();
    if (terminal.thread.joinable()) terminal.thread.join();
    terminal.input.closeBoth();
    terminal.output.closeBoth();
}
bool running() { return terminal.active.load(); }
const char* endReason() { return terminal.endReason.load(); }
unsigned maxCpus() { return cpuLimit.load(); }
unsigned maxRamMiB() { return ramLimit.load(); }
RamBacking ramBacking() {
    std::lock_guard<std::mutex> lock(displayMutex);
    struct stat info{};
    if (sessionRamFd < 0 || fstat(sessionRamFd, &info) < 0 || !info.st_size) return {};
    return {info.st_size, static_cast<int64_t>(info.st_blocks) * 512};
}
Statistics statistics() {
    std::lock_guard<std::mutex> lock(displayMutex);
    int64_t cpuUs = -1;
#ifndef __APPLE__
    timespec cpu{};
    if (haveCarrierClock && clock_gettime(carrierClock, &cpu) == 0) {
        auto extra = secondaryCpuUs ? secondaryCpuUs() : 0;
        if (extra >= 0) cpuUs = static_cast<int64_t>(cpu.tv_sec) * 1000000 + cpu.tv_nsec / 1000 + extra;
    }
#endif
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    // A null destination reads the generation without copying or allocating a frame.
    const auto updates = copyFrame ? static_cast<int64_t>(copyFrame(0, nullptr, 0)) : -1;
    graphics::DisplayMemory memory{};
    if (readDisplayMemory) readDisplayMemory(&memory);
    graphics::GraphicsHolders holders{}, venusHolders{};
    if (readHolders) readHolders(&holders);
    if (readVenusHolders) readVenusHolders(&venusHolders);
    return {std::chrono::duration_cast<std::chrono::microseconds>(now).count(), cpuUs, updates, memory, holders, venusHolders};
}
bool canGrowRoot() { return rootGrowthAvailable.load(); }
bool canBootStarter() { return starterAvailable.load(); }
bool canDisplay() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return copyFrame != nullptr;
}
bool sendKey(unsigned usage, bool pressed) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return keyEvent && keyEvent(usage, pressed);
}
bool canMouse() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return mouseEvent != nullptr;
}
int gnssPower() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return receiverPower && receiverClear && receiverReport ? receiverPower() : -1;
}
void clearLocation() {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (receiverClear) receiverClear();
}
void reportLocation(double latitude, double longitude, double accuracy, int64_t utcMillis, bool approximate) {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (receiverReport) receiverReport(latitude, longitude, accuracy, utcMillis, approximate);
}
bool canMicrophone() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return microphoneEnable != nullptr;
}
bool setMicrophone(bool enabled) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return microphoneEnable && microphoneEnable(enabled);
}
bool setCaptureAllowed(bool enabled) {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (!captureAllowed) return false;
    captureAllowed(enabled);
    return true;
}
bool setSshForward(bool enabled) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return sshForward && sshForward(enabled) == 0;
}
bool sendContextClick(unsigned x, unsigned y) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return contextClick && contextClick(x, y);
}
bool sendMouse(int dx, int dy, unsigned buttons, int wheel, int horizontal) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return mouseEvent && mouseEvent(dx, dy, buttons, wheel, horizontal);
}
void sendTouch(unsigned slot, unsigned x, unsigned y, unsigned action) {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (touchEvent) touchEvent(slot, x, y, action);
}
bool requestDesktop() {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (!notifyDesktop) return false;
    notifyDesktop(1);
    return true;
}
uint32_t displayDimensions() {
    std::lock_guard<std::mutex> lock(displayMutex);
    return readDimensions ? readDimensions() : (640u << 16 | 480u);
}
uint64_t desktopSurface(uint64_t id, bool attach) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return surfaceTick ? surfaceTick(id,attach) : 0;
}
bool setDisplayMode(unsigned w, unsigned h) {
    std::lock_guard<std::mutex> lock(displayMutex);
    return requestMode && requestMode(w, h);
}
int64_t readFrame(int64_t revision, void* dest, size_t length) {
    std::lock_guard<std::mutex> lock(displayMutex);
    if (!copyFrame || !dest || (!readDimensions && length != 640 * 480 * 4)) return -1;
    return static_cast<int64_t>(copyFrame(static_cast<uint64_t>(revision), dest, length));
}
bool send(const std::string& line) {
    if (!running() || line.size() > 4096) return false;
    return write(terminal.input.ends[1], line.data(), line.size()) == static_cast<ssize_t>(line.size());
}
std::string read() {
    std::string text;
    {
        std::lock_guard<std::mutex> lock(terminal.logMutex);
        text.swap(terminal.earlyLog);
    }
    char bytes[4096];
    while (terminal.output.ends[0] >= 0 && text.size() < 131072) {
        auto n = ::read(terminal.output.ends[0], bytes, sizeof(bytes));
        if (n <= 0) break;
        text.append(bytes, static_cast<size_t>(n));
    }
    return text;
}
}
