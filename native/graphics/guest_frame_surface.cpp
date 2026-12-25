// SPDX-License-Identifier: GPL-2.0-only
#include "guest_frame_surface.hpp"
#include "uml_terminal.hpp"
#include "scanout_buffer.hpp"
#include <native_buffer/native_buffer.h>
#include <native_window/external_window.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <unistd.h>
#include <vector>

namespace harmosail::graphics {
namespace {
using Window = std::unique_ptr<OHNativeWindow, decltype(&OH_NativeWindow_DestroyNativeWindow)>;

bool present(OHNativeWindow* window, const uint32_t* pixels, int width, int height) {
    OHNativeWindowBuffer* buffer = nullptr;
    int fenceFd = -1;
    if (OH_NativeWindow_NativeWindowRequestBuffer(window, &buffer, &fenceFd) != 0) return false;
    // The PiP transfer can resize the buffer independently of its requested size.
    auto* handle = OH_NativeWindow_GetBufferHandleFromNative(buffer);
    const bool copied = handle && handle->virAddr &&
        handle->format == NATIVEBUFFER_PIXEL_FMT_BGRA_8888 &&
        copyScanout(pixels, static_cast<uint32_t*>(handle->virAddr), handle->width, handle->height,
                    handle->stride, handle->size, width, height);
    if (!copied) {
        OH_NativeWindow_NativeWindowAbortBuffer(window, buffer);
        if (fenceFd >= 0) ::close(fenceFd);
        return false;
    }
    Region region{nullptr, 0};
    return OH_NativeWindow_NativeWindowFlushBuffer(window, buffer, fenceFd, region) == 0;
}

// The UI thread owns the producer. Only its worker touches the buffer queue.
class FrameSurface {
public:
    FrameSurface(Window window, uint64_t id) : id(id), window_(std::move(window)),
        pixels_(scanoutWidth * scanoutHeight), worker_([this] { run(); }) {}
    ~FrameSurface() {
        stopping_ = true;
        worker_.join();
    }
    const uint64_t id;

private:
    void run() {
        int64_t revision = -1;
        using Clock = std::chrono::steady_clock;
        auto redraw = Clock::now();
        uint32_t dimensions = 0;
        while (!stopping_) {
            const auto current = uml::displayDimensions();
            const int width = int(current >> 16), height = int(current & 65535);
            if (current != dimensions) {
                if (width <= 0 || height <= 0 || width > 2880 || height > 2880) return;
                pixels_.resize(size_t(width) * height);
                dimensions = current;
                revision = -1;
            }
            const auto next = uml::readFrame(revision, pixels_.data(), pixels_.size() * sizeof(uint32_t));
            if (next >= 0 && (next != revision || Clock::now() >= redraw) && present(window_.get(), pixels_.data(), width, height)) {
                revision = next;
                redraw = Clock::now() + std::chrono::seconds(1);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(67));
        }
    }
    Window window_;
    std::vector<uint32_t> pixels_;
    std::atomic<bool> stopping_{false};
    std::thread worker_;
};
std::unique_ptr<FrameSurface> surface;
}

bool startFrameSurface(uint64_t id) {
    if (surface && surface->id == id) return true;
    OHNativeWindow* raw = nullptr;
    if (OH_NativeWindow_CreateNativeWindowFromSurfaceId(id, &raw) != 0) return false;
    Window window(raw, OH_NativeWindow_DestroyNativeWindow);
    if (OH_NativeWindow_NativeWindowHandleOpt(raw, SET_BUFFER_GEOMETRY, scanoutWidth, scanoutHeight) ||
        OH_NativeWindow_NativeWindowHandleOpt(raw, SET_FORMAT, NATIVEBUFFER_PIXEL_FMT_BGRA_8888) ||
        OH_NativeWindow_NativeWindowHandleOpt(raw, SET_USAGE, uint64_t(NATIVEBUFFER_USAGE_CPU_WRITE |
            NATIVEBUFFER_USAGE_CPU_READ | NATIVEBUFFER_USAGE_MEM_DMA)) ||
        OH_NativeWindow_NativeWindowHandleOpt(raw, SET_TIMEOUT, 50)) return false;
    surface.reset();
    surface = std::make_unique<FrameSurface>(std::move(window), id);
    return true;
}

void stopFrameSurface(uint64_t id) {
    if (surface && surface->id == id) surface.reset();
}
}
