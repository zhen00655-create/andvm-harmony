// SPDX-License-Identifier: GPL-2.0-or-later
#include "device/gpu/scanout_framebuffer.hpp"
#include "device/gpu/edid_encoder.hpp"
#include "device/vhost_user/in_process_vhost_user_service.hpp"
#include "device/vhost_user/vhost_user_device.hpp"
#include "display_memory.hpp"
#include "interaction_trace.hpp"
#include "cursor_plane.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <system_error>
#include <sys/eventfd.h>
#include <unistd.h>
#ifdef HARMOSAIL_VIRGL
#include "virgl_device.hpp"
#ifdef HARMOSAIL_DESKTOP_SURFACE
#include "desktop_surface.hpp"
#include <hilog/log.h>
#endif
#endif

namespace {
using namespace uml::virtio;
using namespace uml::gpu;
using namespace uml::gpu::protocol;
constexpr unsigned initialWidth = 640, initialHeight = 480;
constexpr unsigned maximumDimension = 2880;
std::mutex modeMutex;
int modeWake = -1;
#ifdef HARMOSAIL_VIRGL
bool trimReadback = false;
#endif
#ifdef HARMOSAIL_DESKTOP_SURFACE
uint64_t requestedSurface = 0, publishedSurface = 0, surfaceFrames = 0;
#endif
unsigned requestedWidth = initialWidth, requestedHeight = initialHeight;
constexpr size_t resourceLimit = 32U << 20, budget = 128U << 20;
ScanoutFramebuffer frame(initialWidth, initialHeight);
// Both the cursor and the pixels copied to ArkUI are protected by the frame lock.
harmosail::graphics::CursorPlane cursor;
std::atomic_uint64_t generation{0};
std::mutex memoryMutex;
harmosail::graphics::DisplayMemory publishedMemory{};

struct Resource {
    unsigned w, h;
    GpuFormat format;
    std::vector<uint8_t> pixels;
    std::vector<GpuMemoryEntry> pages;
    bool contains(const GpuRectangle &r) const {
        return r.x <= w && r.y <= h && r.width <= w - r.x && r.height <= h - r.y;
    }
};

class Display final : public VhostUserDevice {
    unsigned width = initialWidth, height = initialHeight;
    uint32_t events = 0;
    bool notification = false;
    int wake = -1;
#ifdef HARMOSAIL_VIRGL
    harmosail::graphics::VirglDevice virgl;
    std::vector<uint8_t> readback;
#ifdef HARMOSAIL_DESKTOP_SURFACE
    harmosail::graphics::DesktopSurface surface;
    uint64_t activeSurface = 0, failedSurface = 0, presentedRevision = 0;
    uint64_t directPresents = 0, avoidedReadbacks = 0;
    uint64_t reportedLegacy = 0;
    bool pendingContent = false;
    bool textureInfo(uint32_t id, const GpuRectangle& b, virgl_renderer_resource_info& info) const {
        if (!virgl.owns(id) || virgl_renderer_resource_get_info(id,&info) || !info.tex_id ||
            info.depth != 1 || !b.width || !b.height || b.width > maximumDimension ||
            b.height > maximumDimension || b.x > info.width || b.width > info.width-b.x ||
            b.y > info.height || b.height > info.height-b.y) return false;
        switch (static_cast<GpuFormat>(info.virgl_format)) {
        case GpuFormat::b8g8r8a8Unorm: case GpuFormat::b8g8r8x8Unorm:
        case GpuFormat::r8g8b8a8Unorm: case GpuFormat::r8g8b8x8Unorm: return true;
        default: return false;
        }
    }
    void refreshSurface(uint64_t id) {
        auto revision = generation.load();
        if (id && activeSurface == id && presentedRevision == revision) return;
        virgl_renderer_resource_info info{};
        bool eligible = id && failedSurface != id && textureInfo(selected,viewport,info);
        if (eligible && surface.present(id,info.tex_id,info.height,(info.flags & 1U) != 0,
                viewport.x,viewport.y,viewport.width,viewport.height,cursor)) {
            if (activeSurface != id)
                OH_LOG_Print(LOG_APP,LOG_INFO,0x1000,"HarmoSailGPU","Desktop GPU surface active %{public}u x %{public}u",viewport.width,viewport.height);
            if (pendingContent) {
                harmosail::graphics::trace::mark(4);
                pendingContent = false;
            }
            ++directPresents;
            activeSurface = id;
            presentedRevision = revision;
            std::lock_guard lock(modeMutex);
            publishedSurface = id;
            ++surfaceFrames;
            return;
        }
        if (eligible) {
            failedSurface = id;
            OH_LOG_Print(LOG_APP,LOG_WARN,0x1000,"HarmoSailGPU","Desktop EGL presentation unavailable");
        } else if (id && selected && !virgl.owns(selected) && reportedLegacy != id) {
            reportedLegacy = id;
            OH_LOG_Print(LOG_APP,LOG_INFO,0x1000,"HarmoSailGPU","Desktop has a legacy 2D scanout");
        }
        if (!id) failedSurface = 0;
        if (activeSurface) {
            OH_LOG_Print(LOG_APP,LOG_INFO,0x1000,"HarmoSailGPU","Desktop GPU presents=%{public}llu skipped-readbacks=%{public}llu",
                         static_cast<unsigned long long>(directPresents), static_cast<unsigned long long>(avoidedReadbacks));
            directPresents = avoidedReadbacks = 0;
            activeSurface = 0;
            surface.close();
            if (virgl.owns(selected)) present3d(selected,viewport);
        }
        std::lock_guard lock(modeMutex);
        publishedSurface = 0;
    }
#endif
    bool present3d(uint32_t id, const GpuRectangle &box) {
#ifdef HARMOSAIL_DESKTOP_SURFACE
        virgl_renderer_resource_info info{};
        if (activeSurface && textureInfo(id,box,info)) {
            harmosail::graphics::trace::mark(3);
            pendingContent = true;
            ++avoidedReadbacks;
            frame.resize(box.width, box.height);
            ++generation;
            return true;
        }
#endif
        GpuFormat format{};
        if (!box.width || !box.height || box.width > maximumDimension || box.height > maximumDimension ||
            !virgl.snapshot(id, box, readback, format)) return false;
        frame.resize(box.width, box.height);
        (void)frame.update(readback, box.width, box.height, size_t(box.width) * 4, format,
                           0, 0, 0, 0, box.width, box.height);
        ++generation;
        return true;
    }
#endif
    GuestMapper map;
    std::unordered_map<uint32_t, Resource> resources;
    size_t allocated{};
    uint64_t refusals{};
    void publishMemory() const {
        harmosail::graphics::DisplayMemory sample{};
        sample.legacyBytes = allocated;
        sample.legacyBudget = budget;
#ifdef HARMOSAIL_VIRGL
        if (virgl.active()) {
            sample.virglBytes = virgl.resourceBytes();
            sample.virglBudget = virgl.resourceBudget;
        }
        if (virgl.venus()) {
            sample.blobBytes = virgl.blobBytes();
            sample.blobBudget = harmosail::graphics::VenusBlobs::aperture;
        }
#endif
        sample.refusals = refusals;
        std::lock_guard lock(memoryMutex);
        publishedMemory = sample;
    }
    void recordResourceReply(GpuCommand cmd, GpuResponse response) {
        if (cmd != GpuCommand::resourceCreate2d && cmd != GpuCommand::resourceCreate3d &&
            cmd != GpuCommand::resourceCreateBlob && cmd != GpuCommand::resourceUnref) return;
        if (response == GpuResponse::errorOutOfMemory) ++refusals;
        publishMemory();
    }
    uint32_t selected{};
    GpuRectangle viewport{};
    GpuResponse transfer(Resource &r, const GpuTransferToHost2d &t) {
        const auto box = t.rectangle;
        if (!r.contains(box) || !map || r.pages.empty())
            return GpuResponse::errorInvalidParameter;
        size_t page = 0;
        uint64_t base = 0;
        for (unsigned row = 0; row < box.height; ++row) {
            size_t stride = size_t(r.w) * 4, skip = size_t(row) * stride;
            if (t.offset > UINT64_MAX - skip)
                return GpuResponse::errorInvalidParameter;
            uint64_t offset = t.offset + skip;
            size_t length = size_t(box.width) * 4;
            auto dest = r.pixels.data() + (box.y + row) * stride + box.x * 4;
            while (length) {
                while (page < r.pages.size() && offset - base >= r.pages[page].length)
                    base += r.pages[page++].length;
                if (page == r.pages.size())
                    return GpuResponse::errorInvalidParameter;
                auto entry = r.pages[page];
                auto within = offset - base;
                size_t n = std::min<size_t>(length, entry.length - within);
                auto bytes = map(entry.address + within, n);
                if (bytes.size() != n)
                    return GpuResponse::errorInvalidParameter;
                std::memcpy(dest, bytes.data(), n);
                dest += n;
                offset += n;
                length -= n;
            }
        }
        return GpuResponse::okNoData;
    }
    void cursorCommand(std::span<const uint8_t> bytes) {
        if (bytes.size() < sizeof(GpuUpdateCursor)) return;
        const auto q = fromBytes<GpuUpdateCursor>(bytes);
        if (q.position.scanoutId != 0) return;
        const auto cmd = static_cast<GpuCommand>(q.header.type);
        if (cmd == GpuCommand::moveCursor || (cmd == GpuCommand::updateCursor && !q.resourceId)) {
            std::lock_guard lock(frame);
            if (!cursor.visible) return;
            cursor.x = static_cast<int32_t>(q.position.x);
            cursor.y = static_cast<int32_t>(q.position.y);
            if (cmd == GpuCommand::updateCursor) cursor.visible = false;
            ++generation;
            return;
        }
        constexpr auto side = harmosail::graphics::CursorPlane::side;
        if (cmd != GpuCommand::updateCursor || q.hotX >= side || q.hotY >= side) return;
        GpuFormat format{};
        std::span<const uint8_t> pixels;
        auto it = resources.find(uint32_t(q.resourceId));
        if (it != resources.end() && it->second.w == side && it->second.h == side) {
            pixels = it->second.pixels;
            format = it->second.format;
        }
#ifdef HARMOSAIL_VIRGL
        else if (virgl.snapshot(q.resourceId, {0, 0, side, side}, readback, format)) {
            pixels = readback;
        }
#endif
        if (pixels.size() != side * side * 4) return;
        ScanoutFramebuffer converted(side, side);
        (void)converted.update(pixels, side, side, side * 4, format, 0, 0, 0, 0, side, side);
        std::lock_guard lock(frame);
        std::memcpy(cursor.pixels.data(), converted.pixels().data(), cursor.pixels.size());
        ++cursor.shapeRevision;
        cursor.visible = true;
        cursor.x = static_cast<int32_t>(q.position.x);
        cursor.y = static_cast<int32_t>(q.position.y);
        ++generation;
    }
    GpuResponse command(GpuCommand cmd, std::span<const uint8_t> bytes) {
        constexpr auto invalid = GpuResponse::errorInvalidParameter;
        constexpr auto ok = GpuResponse::okNoData;
        if (cmd == GpuCommand::resourceCreate2d && bytes.size() >= sizeof(GpuResourceCreate2d)) {
            auto q = fromBytes<GpuResourceCreate2d>(bytes);
#ifdef HARMOSAIL_VIRGL
            if (virgl.owns(q.resourceId)) return invalid;
#endif
            if (!q.resourceId || resources.contains(uint32_t(q.resourceId)) || !q.width || !q.height ||
                q.width > 4096 || q.height > 4096)
                return invalid;
            switch (static_cast<GpuFormat>(q.format)) {
            case GpuFormat::b8g8r8a8Unorm:
            case GpuFormat::b8g8r8x8Unorm:
            case GpuFormat::r8g8b8a8Unorm:
            case GpuFormat::r8g8b8x8Unorm:
            case GpuFormat::a8r8g8b8Unorm:
            case GpuFormat::x8r8g8b8Unorm:
            case GpuFormat::a8b8g8r8Unorm:
            case GpuFormat::x8b8g8r8Unorm:
                break;
            default:
                return invalid;
            }
            size_t size = size_t(q.width) * q.height * 4;
            if (size > resourceLimit || size > budget - allocated || resources.size() >= 256)
                return GpuResponse::errorOutOfMemory;
            resources.emplace(uint32_t(q.resourceId), Resource{q.width,
                                                               q.height,
                                                               static_cast<GpuFormat>(q.format),
                                                               std::vector<uint8_t>(size),
                                                               {}});
            allocated += size;
            return ok;
        }
        if (cmd == GpuCommand::setScanoutBlob) {
            if (bytes.size() != sizeof(GpuSetScanoutBlob)) return invalid;
            const auto q = fromBytes<GpuSetScanoutBlob>(bytes);
            if (q.scanoutId != primaryScanoutId) return GpuResponse::errorInvalidScanout;
            if (q.resourceId) {
#ifdef HARMOSAIL_VIRGL
                const auto result = virgl.validateScanoutBlob(q);
                if (result != ok) return result;
                if (!present3d(q.resourceId, q.rectangle)) return invalid;
#else
                return GpuResponse::errorInvalidResource;
#endif
            } else {
                frame.clear();
                ++generation;
            }
            selected = q.resourceId;
            viewport = q.rectangle;
            return ok;
        }
        if (cmd == GpuCommand::setScanout && bytes.size() >= sizeof(GpuSetScanout)) {
            auto q = fromBytes<GpuSetScanout>(bytes);
            if (q.scanoutId)
                return GpuResponse::errorInvalidScanout;
#ifdef HARMOSAIL_VIRGL
            if (virgl.owns(q.resourceId)) {
                if (!present3d(q.resourceId, q.rectangle)) return invalid;
                viewport = q.rectangle;
                selected = q.resourceId;
                return ok;
            }
#endif
            if (q.resourceId) {
                auto i = resources.find(uint32_t(q.resourceId));
                if (i == resources.end())
                    return GpuResponse::errorInvalidResource;
                if (!i->second.contains(q.rectangle) || !q.rectangle.width || !q.rectangle.height ||
                    q.rectangle.width > maximumDimension || q.rectangle.height > maximumDimension)
                    return invalid;
                const auto& r = i->second;
                frame.resize(q.rectangle.width, q.rectangle.height);
                (void)frame.update(r.pixels, r.w, r.h, size_t(r.w) * 4, r.format,
                                   q.rectangle.x, q.rectangle.y, 0, 0,
                                   q.rectangle.width, q.rectangle.height);
            } else {
                frame.clear();
            }
            ++generation;
            selected = q.resourceId;
            viewport = q.rectangle;
            return ok;
        }
        if (cmd == GpuCommand::transferToHost2d && bytes.size() >= sizeof(GpuTransferToHost2d)) {
            auto q = fromBytes<GpuTransferToHost2d>(bytes);
            auto i = resources.find(uint32_t(q.resourceId));
            return i == resources.end() ? GpuResponse::errorInvalidResource : transfer(i->second, q);
        }
        if (cmd == GpuCommand::resourceFlush && bytes.size() >= sizeof(GpuResourceFlush)) {
            auto q = fromBytes<GpuResourceFlush>(bytes);
#ifdef HARMOSAIL_VIRGL
            if (virgl.owns(q.resourceId)) {
                if (selected == q.resourceId && !present3d(selected, viewport)) return invalid;
                return ok;
            }
#endif
            auto i = resources.find(uint32_t(q.resourceId));
            if (i == resources.end())
                return GpuResponse::errorInvalidResource;
            auto &r = i->second;
            if (!r.contains(q.rectangle))
                return invalid;
            if (selected == q.resourceId) {
                const auto &b = q.rectangle;
                unsigned x = std::max(uint32_t(b.x), uint32_t(viewport.x)),
                         y = std::max(uint32_t(b.y), uint32_t(viewport.y));
                unsigned right = std::min(b.x + b.width, viewport.x + viewport.width);
                unsigned bottom = std::min(b.y + b.height, viewport.y + viewport.height);
                if (x < right && y < bottom) {
                    (void)frame.update(r.pixels, r.w, r.h, size_t(r.w) * 4, r.format, x, y,
                                       x - viewport.x, y - viewport.y, right - x, bottom - y);
                    ++generation;
                }
            }
            return ok;
        }
        if (bytes.size() < sizeof(GpuResourceReference))
            return invalid;
        auto id = fromBytes<GpuResourceReference>(bytes).resourceId;
        auto i = resources.find(id);
        if (i == resources.end())
            return GpuResponse::errorInvalidResource;
        auto &r = i->second;
        if (cmd == GpuCommand::resourceAttachBacking) {
            auto count = fromBytes<GpuAttachBacking>(bytes).entryCount;
            if (!r.pages.empty() || count == 0 || count > maximumResourceBackingEntries ||
                count > (bytes.size() - sizeof(GpuAttachBacking)) / sizeof(GpuMemoryEntry))
                return invalid;
            std::vector<GpuMemoryEntry> pages(count);
            std::memcpy(pages.data(), bytes.data() + sizeof(GpuAttachBacking),
                        count * sizeof(GpuMemoryEntry));
            for (const auto &p : pages)
                if (!p.length || p.address > UINT64_MAX - p.length)
                    return invalid;
            r.pages = std::move(pages);
        } else if (cmd == GpuCommand::resourceDetachBacking) {
            r.pages.clear();
        } else if (cmd == GpuCommand::resourceUnref) {
            if (selected == id) {
                selected = 0;
                frame.clear();
                ++generation;
            }
            allocated -= r.pixels.size();
            resources.erase(i);
        } else
            return GpuResponse::errorUnspecified;
        return ok;
    }

  public:
    Display() {
        { std::lock_guard lock(frame); cursor.visible = false; }
        frame.resize(width, height);
        publishMemory();
        wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (wake < 0) throw std::system_error(errno, std::generic_category(), "display eventfd");
        std::lock_guard lock(modeMutex);
        requestedWidth = width;
        requestedHeight = height;
        modeWake = wake;
    }
    ~Display() override {
        {
            std::lock_guard lock(modeMutex);
            modeWake = -1;
#ifdef HARMOSAIL_DESKTOP_SURFACE
            requestedSurface = publishedSurface = surfaceFrames = 0;
#endif
            close(wake);
        }
        std::lock_guard lock(memoryMutex);
        publishedMemory = {};
    }
    const char *name() const noexcept override { return "HarmoSail Virtio GPU"; }
    uint64_t features() const noexcept override {
#ifdef HARMOSAIL_VIRGL
        if (virgl.active()) return virtioGpuFeatureEdid | virtioGpuFeatureVirgl | virtioGpuFeatureContextInit |
            (virgl.venus() ? virtioGpuFeatureResourceBlob : 0);
#endif
        return virtioGpuFeatureEdid;
    }
#ifdef HARMOSAIL_VIRGL
    std::optional<VhostUserSharedMemoryRegion> sharedMemoryRegion() const noexcept override {
        if (!virgl.venus()) return {};
        return VhostUserSharedMemoryRegion{hostVisibleSharedMemoryRegionId, harmosail::graphics::VenusBlobs::aperture};
    }
    bool takeSharedMemoryAction(VhostUserSharedMemoryAction &action) override { return virgl.takeMapping(action); }
    void completeSharedMemoryAction(uint64_t id, bool success) noexcept override { virgl.completeMapping(id, success); }
#endif
    size_t queueCount() const noexcept override { return gpuQueueCount; }
    std::vector<uint8_t> configuration() const override { return toBytes(GpuConfig{events, 0, 1, features() & virtioGpuFeatureResourceBlob ? 3U : features() & virtioGpuFeatureVirgl ? 2U : 0U}); }
    int eventDescriptor() const noexcept override { return wake; }
    void drainEventSource() override {
        uint64_t count;
        while (read(wake, &count, sizeof(count)) < 0 && errno == EINTR) {}
        unsigned w, h;
        {
            std::lock_guard lock(modeMutex);
#ifdef HARMOSAIL_VIRGL
            if (trimReadback) {
                std::vector<uint8_t>().swap(readback);
                trimReadback = false;
            }
#endif
            w = requestedWidth;
            h = requestedHeight;
        }
#ifdef HARMOSAIL_DESKTOP_SURFACE
        uint64_t surfaceId;
        { std::lock_guard lock(modeMutex); surfaceId = requestedSurface; }
        refreshSurface(surfaceId);
#endif
        if (width == w && height == h) return;
        // A hotplug advertises a preferred mode. Plasma can keep scanning out
        // the previous mode; continue presenting its actual size until modeset.
        if (!selected) frame.resize(w, h);
        width = w;
        height = h;
        ++generation;
        events |= 1;  // VIRTIO_GPU_EVENT_DISPLAY
        notification = true;
    }
    bool configChangePending() const noexcept override { return notification; }
    void clearConfigChange() noexcept override { notification = false; }
    void writeConfiguration(uint32_t offset, uint32_t, std::span<const uint8_t> data) override {
        if (offset == offsetof(GpuConfig, eventsClear) && data.size() == sizeof(uint32_t)) {
            uint32_t clear;
            std::memcpy(&clear, data.data(), sizeof(clear));
            events &= ~clear;
        }
    }
    void setGuestMapper(GuestMapper m) override { map = std::move(m); }
    void reset() noexcept override {
#ifdef HARMOSAIL_DESKTOP_SURFACE
        // Virgl reset destroys and recreates context zero. Release objects in
        // its original share group before the same GL names can be reused.
        surface.close();
        activeSurface = failedSurface = presentedRevision = 0;
        directPresents = avoidedReadbacks = 0;
        { std::lock_guard lock(modeMutex); publishedSurface = 0; }
#endif
#ifdef HARMOSAIL_VIRGL
        virgl.reset();
        readback.clear();
#endif
        { std::lock_guard lock(frame); cursor.visible = false; }
        selected = 0;
        resources.clear();
        allocated = 0;
        publishMemory();
        frame.clear();
        ++generation;
    }
    VhostUserQueueResult processQueue(uint32_t index, uint64_t, std::span<const uint8_t> request,
                                      size_t capacity) override {
        constexpr auto done = VhostUserQueueAction::complete;
        if (index == gpuCursorQueue) {
            try { cursorCommand(request); } catch (const std::bad_alloc&) {}
            return {done, {}};
        }
        if (index != gpuControlQueue || request.size() < sizeof(GpuControlHeader) ||
            capacity < sizeof(GpuControlHeader))
            return {done, {}};
        auto header = fromBytes<GpuControlHeader>(request);
        auto cmd = static_cast<GpuCommand>(header.type);
        header.flags &= gpuFlagFence | gpuFlagInfoRingIndex;
        if (cmd == GpuCommand::getDisplayInfo && capacity >= sizeof(GpuDisplayInfo)) {
            header.type = static_cast<uint32_t>(GpuResponse::okDisplayInfo);
            GpuDisplayInfo info{header, {}};
            info.modes[0] = {{0, 0, width, height}, 1, 0};
            return {done, toBytes(info)};
        }
        if (cmd == GpuCommand::getEdid) {
            auto error = GpuResponse::errorInvalidParameter;
            if (request.size() >= sizeof(GpuGetEdid)) {
                if (fromBytes<GpuGetEdid>(request).scanoutId != primaryScanoutId) {
                    error = GpuResponse::errorInvalidScanout;
                } else if (capacity >= sizeof(GpuEdid)) {
                    header.type = static_cast<uint32_t>(GpuResponse::okEdid);
                    GpuEdid info{header, baseEdidSize, 0, {}};
                    const auto edid = makeEdid(width, height, 160, 60);
                    std::copy(edid.begin(), edid.end(), info.edid.begin());
                    return {done, toBytes(info)};
                }
            }
            header.type = static_cast<uint32_t>(error);
            return {done, toBytes(header)};
        }
        try {
#ifdef HARMOSAIL_VIRGL
            if (virgl.active()) {
                const auto id = request.size() >= sizeof(GpuResourceReference)
                    ? uint32_t(fromBytes<GpuResourceReference>(request).resourceId) : 0;
                auto result = virgl.dispatch(header, request, capacity, map, resources.contains(id));
                if (result) {
                    auto reply = fromBytes<GpuControlHeader>(*result);
                    if (reply.type == static_cast<uint32_t>(GpuResponse::okNoData)) {
                        if (cmd == GpuCommand::resourceUnref && selected == id) {
                            selected = 0;
                            frame.clear();
                            ++generation;
                        }
                        // Submissions and transfers can still be in flight after the
                        // command returns. The guest owns the fence ID in the reply.
                        if ((cmd == GpuCommand::submit3d || cmd == GpuCommand::transferToHost3d ||
                             cmd == GpuCommand::transferFromHost3d) && !virgl.wait(header)) {
                            reply.type = static_cast<uint32_t>(GpuResponse::errorUnspecified);
                            return {done, toBytes(reply)};
                        }
                    }
                    recordResourceReply(cmd, static_cast<GpuResponse>(uint32_t(reply.type)));
                    return {done, std::move(*result)};
                }
            }
#endif
            header.type = static_cast<uint32_t>(command(cmd, request));
        } catch (const std::bad_alloc &) {
            header.type = static_cast<uint32_t>(GpuResponse::errorOutOfMemory);
        }
        recordResourceReply(cmd, static_cast<GpuResponse>(uint32_t(header.type)));
        return {done, toBytes(header)};
    }
};
std::unique_ptr<InProcessVhostUserService> display;
} // namespace

extern "C" int harmosail_display_start(char *option, size_t length) {
    if (!option || length < 64 || display)
        return -EINVAL;
    try {
        display = std::make_unique<InProcessVhostUserService>(
            "Virtio GPU", "harmosail-display", [] { return std::make_unique<Display>(); });
        auto name = display->takeConnectionName();
        std::snprintf(option, length, "virtio_uml.device=%s:16", name.c_str());
        return 1;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "HarmoSail display: %s\n", e.what());
        display.reset();
        return -EIO;
    }
}
extern "C" bool harmosail_display_memory_v1(harmosail::graphics::DisplayMemory* result) {
    if (!result) return false;
    std::lock_guard lock(memoryMutex);
    *result = publishedMemory;
    return result->legacyBudget != 0;
}
extern "C" void harmosail_display_stop() { display.reset(); }
extern "C" void harmosail_trim_graphics() {
#ifdef HARMOSAIL_VIRGL
    std::lock_guard lock(modeMutex);
    if (modeWake < 0 || trimReadback) return;
    trimReadback = true;
    uint64_t one = 1;
    // The vhost thread owns the staging buffer and releases it between commands.
    while (write(modeWake, &one, sizeof(one)) < 0 && errno == EINTR) {}
#endif
}
extern "C" bool harmosail_display_request_mode(unsigned w, unsigned h) {
    if (w < 480 || h < 480 || w > maximumDimension || h > maximumDimension || (w % 2) || (h % 2)) return false;
    std::lock_guard lock(modeMutex);
    if (modeWake < 0) return false;
    if (requestedWidth == w && requestedHeight == h) return true;
    requestedWidth = w;
    requestedHeight = h;
    const uint64_t tick = 1;
    ssize_t result;
    do { result = write(modeWake, &tick, sizeof(tick)); } while (result < 0 && errno == EINTR);
    return result == sizeof(tick) || (result < 0 && errno == EAGAIN);
}
extern "C" uint32_t harmosail_display_dimensions() {
    std::lock_guard lock(frame);
    return (frame.width() << 16) | frame.height();
}
#ifdef HARMOSAIL_DESKTOP_SURFACE
// Nonblocking request. Only the vhost thread touches EGL and the guest texture.
extern "C" uint64_t harmosail_desktop_surface(uint64_t id, bool attach) {
    std::lock_guard lock(modeMutex);
    if (modeWake < 0 || !id) return 0;
    if (attach) requestedSurface = id;
    else if (requestedSurface == id) requestedSurface = 0;
    else return 0;
    uint64_t one = 1;
    (void)write(modeWake,&one,sizeof(one));
    return attach && publishedSurface == id ? surfaceFrames : 0;
}
#endif
extern "C" uint64_t harmosail_display_frame(uint64_t previous, void *dest, size_t size) {
    std::lock_guard lock(frame);
    uint64_t revision = generation.load();
    if (revision == previous || !dest) return revision;
    if (size != size_t(frame.width()) * frame.height() * 4) return previous;
    auto bytes = frame.pixels();
    if (bytes.empty())
        std::memset(dest, 0, size);
    else
        std::memcpy(dest, bytes.data(), size);
    cursor.composite(static_cast<uint8_t*>(dest), frame.width(), frame.height());
    return revision;
}
