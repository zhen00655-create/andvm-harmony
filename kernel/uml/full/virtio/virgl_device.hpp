// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "device/gpu/protocol.hpp"
#include "device/vhost_user/vhost_user_device.hpp"
#include "virgl_host.hpp"
#include "venus_blobs.hpp"
#include <sys/uio.h>
#include <unordered_map>
#include <unordered_set>

namespace harmosail::graphics {
namespace gpu = uml::gpu::protocol;
class VirglDevice {
public:
    using Mapper = uml::virtio::VhostUserDevice::GuestMapper;
    VirglDevice();
    ~VirglDevice();
    static constexpr size_t resourceBudget = 256U << 20;
    size_t resourceBytes() const { return charged_; }
    uint64_t blobBytes() const { return blobs_.allocatedBytes(); }
    bool active() const { return host_.active(); }
    bool owns(uint32_t id) const { return resources_.contains(id) || blobs_.owns(id); }
    bool venus() const { return host_.venus(); }
    bool takeMapping(VenusBlobs::Action &action) { return blobs_.take(action); }
    void completeMapping(uint64_t id, bool success) noexcept { blobs_.complete(id, success); }
    void reset();
    // A missing reply means the ordinary 2D path owns this command.
    std::optional<std::vector<uint8_t>> dispatch(gpu::GpuControlHeader, std::span<const uint8_t>,
        size_t capacity, const Mapper &, bool legacyResource);
    bool snapshot(uint32_t, const gpu::GpuRectangle &, std::vector<uint8_t> &, gpu::GpuFormat &);
    gpu::GpuResponse validateScanoutBlob(const gpu::GpuSetScanoutBlob &) const;
    bool wait(const gpu::GpuControlHeader &);
private:
    struct Resource {
        uint32_t width, height, format;
        size_t charge;
        std::vector<iovec> pages;
    };
    std::unordered_set<uint32_t> contexts_;
    std::unordered_map<uint32_t, Resource> resources_;
    size_t charged_{};
    VenusBlobs blobs_;
    VirglHost host_;
};
}
