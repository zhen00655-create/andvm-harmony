// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "device/gpu/protocol.hpp"
#include "device/vhost_user/vhost_user_device.hpp"
#include <optional>
#include <unordered_map>

namespace harmosail::graphics {
class VenusBlobs {
public:
    using Action = uml::virtio::VhostUserSharedMemoryAction;
    using Response = uml::gpu::protocol::GpuResponse;
    static constexpr uint64_t aperture = 128ULL << 20;
    uint64_t allocatedBytes() const { return allocated_; }
    bool empty() const { return blobs_.empty(); }
    bool owns(uint32_t id) const { return blobs_.contains(id); }
    uint64_t byteSize(uint32_t id) const {
        auto it = blobs_.find(id);
        return it == blobs_.end() ? 0 : it->second.size;
    }
    Response create(const uml::gpu::protocol::GpuResourceCreateBlob&);
    Response map(uint32_t id, uint64_t offset, uint32_t &mapInfo);
    Response unmap(uint32_t id);
    Response release(uint32_t id);
    bool take(Action&);
    void complete(uint64_t id, bool success) noexcept;
    void reset() noexcept;
private:
    struct Blob {
        uint64_t mappedLength;
        uint64_t size;
        uint32_t flags;
        std::optional<uint64_t> mapped;
    };
    std::unordered_map<uint32_t, Blob> blobs_;
    std::optional<Action> action_;
    uint32_t pendingId_{};
    uint64_t pendingOffset_{};
    Action::Type pendingType_{};
    uint64_t allocated_{};
};
}
