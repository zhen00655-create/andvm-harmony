// SPDX-License-Identifier: GPL-2.0-or-later
#include "venus_blobs.hpp"
#include "device_region.h"
extern "C" {
#include <virgl/virglrenderer.h>
}
#include <cerrno>

namespace harmosail::graphics {
using namespace uml::gpu::protocol;
using Response = VenusBlobs::Response;

Response VenusBlobs::create(const GpuResourceCreateBlob &q) {
    constexpr auto align = hostVisibleSharedMemoryAlignment;
    if (!q.resourceId || owns(q.resourceId) || !q.size || q.size > aperture ||
        q.memory != blobMemoryHost3d || q.entryCount || (q.flags & ~blobFlagMask))
        return Response::errorInvalidParameter;
    uint64_t length = (q.size + align - 1) & ~(align - 1);
    if (length > aperture - allocated_ || blobs_.size() >= 2048)
        return Response::errorOutOfMemory;
    auto [it, inserted] = blobs_.emplace(uint32_t(q.resourceId), Blob{length, q.size, q.flags, {}});
    if (!inserted) return Response::errorInvalidResource;
    virgl_renderer_resource_create_blob_args args{};
    args.res_handle = q.resourceId;
    args.ctx_id = q.header.contextId;
    args.blob_mem = q.memory;
    args.blob_flags = q.flags;
    args.blob_id = q.blobId;
    args.size = q.size;
    int rc = virgl_renderer_resource_create_blob(&args);
    if (rc) {
        blobs_.erase(it);
        return rc == ENOMEM || rc == -ENOMEM ? Response::errorOutOfMemory : Response::errorInvalidParameter;
    }
    allocated_ += length;
    return Response::okNoData;
}

Response VenusBlobs::map(uint32_t id, uint64_t offset, uint32_t &mapInfo) {
    auto it = blobs_.find(id);
    if (it == blobs_.end()) return Response::errorInvalidResource;
    const auto &b = it->second;
    if (pendingId_ || !(b.flags & blobFlagMappable) || b.mapped ||
        offset % hostVisibleSharedMemoryAlignment || offset > aperture - b.mappedLength)
        return Response::errorInvalidParameter;
    for (const auto &[otherId, other] : blobs_) {
        if (other.mapped && offset < *other.mapped + other.mappedLength && *other.mapped < offset + b.mappedLength)
            return Response::errorInvalidParameter;
    }
    uint32_t type = 0;
    int fd = -1;
    int rc = virgl_renderer_resource_export_blob(id, &type, &fd);
    uml::gpu::UniqueDescriptor file(fd);
    const off_t extent = !rc && fd >= 0 && type == VIRGL_RENDERER_BLOB_FD_TYPE_SHM ?
        harmosail_device_region_size(fd) : -1;
    if (extent < 0 || uint64_t(extent) < b.mappedLength ||
        virgl_renderer_resource_get_map_info(id, &mapInfo) || mapInfo > mapCacheWriteCombined)
        return Response::errorInvalidParameter;
    pendingType_ = Action::Type::map;
    pendingOffset_ = offset;
    pendingId_ = id;
    action_.emplace(Action{pendingType_, id, hostVisibleSharedMemoryRegionId, 0, offset, b.mappedLength, true, std::move(file)});
    return Response::okMapInfo;
}

Response VenusBlobs::unmap(uint32_t id) {
    auto it = blobs_.find(id);
    if (it == blobs_.end()) return Response::errorInvalidResource;
    const auto &b = it->second;
    if (pendingId_ || !b.mapped) return Response::errorInvalidParameter;
    pendingId_ = id;
    pendingType_ = Action::Type::unmap;
    action_.emplace(Action{pendingType_, id, hostVisibleSharedMemoryRegionId, 0, *b.mapped, b.mappedLength, false, {}});
    return Response::okNoData;
}

Response VenusBlobs::release(uint32_t id) {
    auto it = blobs_.find(id);
    if (it == blobs_.end()) return Response::errorInvalidResource;
    if (it->second.mapped || pendingId_ == id) return Response::errorInvalidParameter;
    virgl_renderer_resource_unref(id);
    allocated_ -= it->second.mappedLength;
    blobs_.erase(it);
    return Response::okNoData;
}

bool VenusBlobs::take(Action &out) {
    if (!action_) return false;
    out = std::move(*action_);
    action_.reset();
    return true;
}

void VenusBlobs::complete(uint64_t id, bool success) noexcept {
    if (!pendingId_ || id != pendingId_) return;
    auto it = blobs_.find(pendingId_);
    if (success && it != blobs_.end()) {
        if (pendingType_ == Action::Type::map) it->second.mapped = pendingOffset_;
        else it->second.mapped.reset();
    }
    pendingId_ = 0;
}

void VenusBlobs::reset() noexcept {
    action_.reset();
    pendingId_ = 0;
    allocated_ = 0;
    blobs_.clear();
}
}
