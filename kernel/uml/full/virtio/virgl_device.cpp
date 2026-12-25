// SPDX-License-Identifier: GPL-2.0-or-later
#include "virgl_device.hpp"
#include "virgl_resource_budget.hpp"
#ifdef HARMOSAIL_VIRGL_OWNERS
#include "device/gpu/context_memory_ledger.hpp"
#include "display_memory.hpp"
#endif
#include <virgl/virgl_hw.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace harmosail::graphics {
using namespace gpu;
using uml::virtio::fromBytes;
using uml::virtio::toBytes;
namespace {
#ifdef HARMOSAIL_VIRGL_OWNERS
// Virgl has one renderer per process. The UI may sample while its device resets.
uml::gpu::ContextMemoryLedger ledger;
#if defined(HARMOSAIL_VENUS) && defined(VIRGL_HAS_DEVICE_MEMORY_OBSERVER)
#define HARMOSAIL_VENUS_OWNERS
uml::gpu::ContextMemoryLedger venusLedger;
#endif
using Clock = uml::gpu::ContextMemoryLedger::Clock;
#endif
constexpr size_t maxResource = maximumVirglResourceBytes;

}
VirglDevice::VirglDevice() {
#ifdef HARMOSAIL_VENUS_OWNERS
    virgl_renderer_set_device_memory_observer([](uint32_t context, int64_t delta) {
        venusLedger.venusMemory(context, delta);
    });
#endif
    host_.start();
}
VirglDevice::~VirglDevice() { reset(); }
void VirglDevice::reset() {
    if (active() && (!contexts_.empty() || !resources_.empty() || !blobs_.empty())) virgl_renderer_reset();
    blobs_.reset();
    contexts_.clear();
    resources_.clear();
    charged_ = 0;
#ifdef HARMOSAIL_VIRGL_OWNERS
    ledger.clear();
#endif
#ifdef HARMOSAIL_VENUS_OWNERS
    venusLedger.clear();
#endif
}

bool VirglDevice::wait(const GpuControlHeader &h) {
    if (!(h.flags & gpuFlagFence)) return true;
    return host_.waitFence(h.contextId, (h.flags & gpuFlagInfoRingIndex) ? h.ringIndex : 0);
}

std::optional<std::vector<uint8_t>> VirglDevice::dispatch(GpuControlHeader h,
        std::span<const uint8_t> bytes, size_t capacity, const Mapper &map, bool legacy) {
    if (!active()) return {};
    const auto cmd = static_cast<GpuCommand>(h.type);
    auto reply = [&](GpuResponse r) {
        h.type = static_cast<uint32_t>(r);
        return toBytes(h);
    };
    auto invalid = [&] { return reply(GpuResponse::errorInvalidParameter); };
    auto success = [&] { return reply(GpuResponse::okNoData); };
    const uint32_t ctx = h.contextId;
    if (cmd == GpuCommand::getCapsetInfo) {
        if (bytes.size() < sizeof(GpuGetCapsetInfo) || capacity < sizeof(GpuCapsetInfo)) return invalid();
        const unsigned index = fromBytes<GpuGetCapsetInfo>(bytes).capsetIndex;
        if (index > (venus() ? venusCapsetIndex : 1)) return invalid();
        const auto capset = index == venusCapsetIndex ? venusCapsetId : index + 1;
        uint32_t version{}, size{};
        virgl_renderer_get_cap_set(capset, &version, &size);
        h.type = static_cast<uint32_t>(GpuResponse::okCapsetInfo);
        return toBytes(GpuCapsetInfo{h, capset, version, size, 0});
    }
    if (cmd == GpuCommand::getCapset) {
        if (bytes.size() < sizeof(GpuGetCapset)) return invalid();
        auto q = fromBytes<GpuGetCapset>(bytes);
        if (q.capsetId != virglCapsetId && q.capsetId != virgl2CapsetId && !(venus() && q.capsetId == venusCapsetId)) return invalid();
        uint32_t version{}, size{};
        virgl_renderer_get_cap_set(q.capsetId, &version, &size);
        if (!size || q.version > version || size > capacity - sizeof(h)) return invalid();
        std::vector<uint8_t> result(sizeof(h) + size);
        h.type = static_cast<uint32_t>(GpuResponse::okCapset);
        std::memcpy(result.data(), &h, sizeof(h));
        virgl_renderer_fill_caps(q.capsetId, q.version, result.data() + sizeof(h));
        // GL buffer-storage mappings expose a renderer-owned pointer, not the
        // sealed shared-memory descriptor required by the UML blob aperture.
        // Do not advertise persistent GL mappings merely because the host GL
        // supports them. Venus has its separate, descriptor-backed map path.
        if (q.capsetId == virgl2CapsetId && size >= sizeof(virgl_caps_v2)) {
            virgl_caps_v2 caps;
            std::memcpy(&caps, result.data() + sizeof(h), sizeof(caps));
            caps.capability_bits &= ~VIRGL_CAP_ARB_BUFFER_STORAGE;
            std::memcpy(result.data() + sizeof(h), &caps, sizeof(caps));
        }
        return result;
    }
    if (cmd == GpuCommand::contextCreate) {
        if (bytes.size() < sizeof(GpuContextCreate) || !ctx || contexts_.contains(ctx)) return invalid();
        if (contexts_.size() >= 128) return reply(GpuResponse::errorOutOfMemory);
        auto q = fromBytes<GpuContextCreate>(bytes);
        if (q.nameLength > q.debugName.size() || (q.contextInit > virgl2CapsetId && !(venus() && q.contextInit == venusCapsetId))) return invalid();
        contexts_.insert(ctx);
#ifdef HARMOSAIL_VIRGL_OWNERS
        try {
            const std::string_view name(q.debugName.data(), q.nameLength);
            const auto now = Clock::now();
            ledger.contextCreated(ctx, name, q.contextInit == venusCapsetId, now);
#ifdef HARMOSAIL_VENUS_OWNERS
            if (q.contextInit == venusCapsetId) venusLedger.contextCreated(ctx, name, true, now);
#endif
        } catch (const std::bad_alloc&) {
            contexts_.erase(ctx);
            ledger.contextDestroyed(ctx);
            throw;
        }
#endif
        if (virgl_renderer_context_create_with_flags(ctx, q.contextInit ? q.contextInit : virglCapsetId,
                                                      q.nameLength, q.debugName.data())) {
            contexts_.erase(ctx);
#ifdef HARMOSAIL_VIRGL_OWNERS
            ledger.contextDestroyed(ctx);
#endif
#ifdef HARMOSAIL_VENUS_OWNERS
            venusLedger.contextDestroyed(ctx);
#endif
            return invalid();
        }
        return success();
    }
    if (cmd == GpuCommand::contextDestroy) {
        if (!contexts_.erase(ctx)) return reply(GpuResponse::errorInvalidContext);
        virgl_renderer_context_destroy(ctx);
#ifdef HARMOSAIL_VIRGL_OWNERS
        ledger.contextDestroyed(ctx);
#endif
#ifdef HARMOSAIL_VENUS_OWNERS
        venusLedger.contextDestroyed(ctx);
#endif
        return success();
    }
    if (cmd == GpuCommand::submit3d) {
        if (!contexts_.contains(ctx)) return reply(GpuResponse::errorInvalidContext);
        if (bytes.size() < sizeof(GpuSubmit3d)) return invalid();
        auto size = fromBytes<GpuSubmit3d>(bytes).size;
        if (size % 4 || size > maximumGpuSubmitSize || size > bytes.size() - sizeof(GpuSubmit3d))
            return invalid();
        std::vector<uint32_t> words(size / 4);
        if (!size) return success();
        std::memcpy(words.data(), bytes.data() + sizeof(GpuSubmit3d), size);
        int result = virgl_renderer_submit_cmd(words.data(), ctx, words.size());
        if (result && std::getenv("HARMOSAIL_GRAPHICS_DIAGNOSTICS"))
            std::fprintf(stderr, "Virgl submit rejected: context=%u bytes=%u status=%d first=%08x\n",
                         ctx, size, result, words.front());
        return result ? invalid() : success();
    }
    if (venus() && cmd == GpuCommand::resourceCreateBlob) {
        if (bytes.size() != sizeof(GpuResourceCreateBlob) || !contexts_.contains(ctx)) return invalid();
        auto q = fromBytes<GpuResourceCreateBlob>(bytes);
        if (owns(q.resourceId) || legacy) return invalid();
        return reply(blobs_.create(q));
    }
    if (venus() && cmd == GpuCommand::resourceMapBlob) {
        if (bytes.size() != sizeof(GpuResourceMapBlob) || capacity < sizeof(GpuMapInfo)) return invalid();
        auto q = fromBytes<GpuResourceMapBlob>(bytes);
        if (ctx || q.padding) return invalid();
        uint32_t mode{};
        auto result = blobs_.map(q.resourceId, q.offset, mode);
        if (result != GpuResponse::okMapInfo) return reply(result);
        h.type = static_cast<uint32_t>(result);
        return toBytes(GpuMapInfo{h, mode, 0});
    }
    if (venus() && cmd == GpuCommand::resourceUnmapBlob) {
        if (bytes.size() != sizeof(GpuResourceUnmapBlob)) return invalid();
        auto q = fromBytes<GpuResourceUnmapBlob>(bytes);
        if (ctx || q.padding) return invalid();
        return reply(blobs_.unmap(q.resourceId));
    }
    if (cmd == GpuCommand::resourceCreate3d) {
        if (bytes.size() < sizeof(GpuResourceCreate3d)) return invalid();
        auto q = fromBytes<GpuResourceCreate3d>(bytes);
        const uint32_t id = q.resourceId;
        if (!id || legacy || owns(id)) return invalid();
        const auto charge = virglResourceCharge(q);
        if (!charge || charge > resourceBudget - charged_ || resources_.size() >= 2048) {
            if (std::getenv("HARMOSAIL_GRAPHICS_DIAGNOSTICS")) {
                std::fprintf(stderr, "Virgl budget rejection: format=%u target=%u size=%ux%ux%u array=%u samples=%u levels=%u charge=%zu used=%zu count=%zu\n",
                    q.format, q.target, q.width, q.height, q.depth, q.arraySize,
                    q.sampleCount, q.lastLevel, charge, charged_, resources_.size());
                for (const auto &[key, resource] : resources_)
                    if (resource.charge >= (1U << 20))
                        std::fprintf(stderr, "Virgl resident: id=%u format=%u size=%ux%u charge=%zu\n",
                            key, resource.format, resource.width, resource.height, resource.charge);
            }
            return reply(GpuResponse::errorOutOfMemory);
        }
        resources_.emplace(id, Resource{q.width, q.height, q.format, charge, {}});
        virgl_renderer_resource_create_args args{id, q.target, q.format, q.bind, q.width, q.height,
            q.depth, q.arraySize, q.lastLevel, q.sampleCount, q.flags};
#ifdef HARMOSAIL_VIRGL_OWNERS
        try {
            ledger.reserveResource(id);
        } catch (const std::bad_alloc&) {
            resources_.erase(id);
            throw;
        }
#endif
        const int err = virgl_renderer_resource_create(&args, nullptr, 0);
        if (err) {
            resources_.erase(id);
#ifdef HARMOSAIL_VIRGL_OWNERS
            ledger.resourceReleased(id);
#endif
            return reply(err == ENOMEM || err == -ENOMEM ? GpuResponse::errorOutOfMemory :
                         GpuResponse::errorInvalidParameter);
        }
#ifdef HARMOSAIL_VIRGL_OWNERS
        ledger.setResourceBytes(id, virgl_renderer_resource_get_storage_size(id));
#endif
        charged_ += charge;
        return success();
    }
    if (cmd == GpuCommand::transferToHost3d || cmd == GpuCommand::transferFromHost3d) {
        if (bytes.size() < sizeof(GpuTransferHost3d)) return invalid();
        auto q = fromBytes<GpuTransferHost3d>(bytes);
        if (!owns(q.resourceId)) return reply(GpuResponse::errorInvalidResource);
        if (ctx && !contexts_.contains(ctx)) return reply(GpuResponse::errorInvalidContext);
        virgl_box b{q.box.x, q.box.y, q.box.z, q.box.width, q.box.height, q.box.depth};
        int err = cmd == GpuCommand::transferToHost3d ?
            virgl_renderer_transfer_write_iov(q.resourceId, ctx, q.level, q.stride, q.layerStride, &b, q.offset, nullptr, 0) :
            virgl_renderer_transfer_read_iov(q.resourceId, ctx, q.level, q.stride, q.layerStride, &b, q.offset, nullptr, 0);
        return err ? invalid() : success();
    }
    if (bytes.size() < sizeof(GpuResourceReference)) return {};
    const uint32_t id = fromBytes<GpuResourceReference>(bytes).resourceId;
    if (cmd == GpuCommand::contextAttachResource || cmd == GpuCommand::contextDetachResource) {
        if (cmd == GpuCommand::contextDetachResource) {
            if (contexts_.contains(ctx) && owns(id)) {
                virgl_renderer_ctx_detach_resource(ctx, id);
#ifdef HARMOSAIL_VIRGL_OWNERS
                ledger.resourceDetached(ctx, id);
#endif
            }
            return success();
        }
        if (!contexts_.contains(ctx)) return reply(GpuResponse::errorInvalidContext);
        if (owns(id)) {
#ifdef HARMOSAIL_VIRGL_OWNERS
            (void)ledger.resourceAttached(ctx, id);
#endif
            virgl_renderer_ctx_attach_resource(ctx, id);
        } else if (!legacy) return reply(GpuResponse::errorInvalidResource);
        return success();
    }
    if (cmd == GpuCommand::resourceUnref && blobs_.owns(id))
        return reply(blobs_.release(id));
    auto it = resources_.find(id);
    if (it == resources_.end()) return {};
    auto &r = it->second;
    if (cmd == GpuCommand::resourceAttachBacking) {
        const uint32_t count = fromBytes<GpuAttachBacking>(bytes).entryCount;
        if (!map || !r.pages.empty() || !count || count > maximumResourceBackingEntries ||
            count > (bytes.size() - sizeof(GpuAttachBacking)) / sizeof(GpuMemoryEntry)) return invalid();
        std::vector<iovec> pages;
        pages.reserve(count);
        size_t total = 0;
        for (unsigned i = 0; i < count; ++i) {
            auto p = fromBytes<GpuMemoryEntry>(bytes.subspan(sizeof(GpuAttachBacking) + i * sizeof(GpuMemoryEntry)));
            if (!p.length || p.length > maxResource - total || p.address > UINT64_MAX - p.length) return invalid();
            auto part = map(p.address, p.length);
            if (part.size() != p.length) return invalid();
            pages.push_back({part.data(), part.size()});
            total += p.length;
        }
        if (virgl_renderer_resource_attach_iov(id, pages.data(), pages.size())) return invalid();
        r.pages = std::move(pages);
        return success();
    }
    if (cmd == GpuCommand::resourceDetachBacking) {
        virgl_renderer_resource_detach_iov(id, nullptr, nullptr);
        r.pages.clear();
        return success();
    }
    if (cmd == GpuCommand::resourceUnref) {
        virgl_renderer_resource_unref(id);
#ifdef HARMOSAIL_VIRGL_OWNERS
        ledger.resourceReleased(id);
#endif
        charged_ -= r.charge;
        resources_.erase(it);
        return success();
    }
    if (cmd == GpuCommand::resourceCreate2d) return invalid();
    return {};
}

GpuResponse VirglDevice::validateScanoutBlob(const GpuSetScanoutBlob &q) const {
    const uint64_t bytes = blobs_.byteSize(q.resourceId);
    if (!bytes) return GpuResponse::errorInvalidResource;
    const uint64_t row = uint64_t(q.width) * 4;
    if (!q.width || !q.height || q.padding || q.offsets[0] || row > q.strides[0] ||
        uint64_t(q.height - 1) * q.strides[0] + row > bytes)
        return GpuResponse::errorInvalidParameter;
    for (unsigned i = 1; i < 4; ++i)
        if (q.strides[i] || q.offsets[i]) return GpuResponse::errorInvalidParameter;
    // Read back typed GL textures. Other blob types do not carry this layout.
    virgl_renderer_resource_info info{};
    if (virgl_renderer_resource_get_info(q.resourceId, &info) || !info.tex_id ||
        info.width != q.width || info.height != q.height || info.depth != 1 ||
        (info.stride && info.stride != q.strides[0]))
        return GpuResponse::errorInvalidParameter;
    auto rgbLayout = [](uint32_t format) {
        switch (static_cast<GpuFormat>(format)) {
        case GpuFormat::b8g8r8a8Unorm: case GpuFormat::b8g8r8x8Unorm: return 1;
        case GpuFormat::r8g8b8a8Unorm: case GpuFormat::r8g8b8x8Unorm: return 2;
        default: return 0;
        }
    };
    return rgbLayout(q.format) && rgbLayout(q.format) == rgbLayout(info.virgl_format)
        ? GpuResponse::okNoData : GpuResponse::errorInvalidParameter;
}

bool VirglDevice::snapshot(uint32_t id, const GpuRectangle &rect, std::vector<uint8_t> &out,
                           GpuFormat &format) {
    uint32_t width, height, textureFormat;
    auto it = resources_.find(id);
    if (it != resources_.end()) {
        width = it->second.width;
        height = it->second.height;
        textureFormat = it->second.format;
    } else {
        virgl_renderer_resource_info info{};
        if (!blobs_.owns(id) || virgl_renderer_resource_get_info(id, &info) || !info.tex_id)
            return false;
        width = info.width;
        height = info.height;
        textureFormat = info.virgl_format;
    }
    if (rect.x > width || rect.width > width - rect.x || rect.y > height ||
        rect.height > height - rect.y || !rect.width || !rect.height ||
        size_t(rect.width) * rect.height > maxResource / 4) return false;
    format = static_cast<GpuFormat>(textureFormat);
    switch (format) {
    case GpuFormat::b8g8r8a8Unorm: case GpuFormat::b8g8r8x8Unorm:
    case GpuFormat::r8g8b8a8Unorm: case GpuFormat::r8g8b8x8Unorm: break;
    default: return false;
    }
    out.resize(size_t(rect.width) * rect.height * 4);
    iovec buffer{out.data(), out.size()};
    virgl_box box{rect.x, rect.y, 0, rect.width, rect.height, 1};
    int result = virgl_renderer_transfer_read_iov(id, 0, 0, rect.width * 4, 0, &box, 0, &buffer, 1);
    static unsigned diagnostics;
    if (std::getenv("HARMOSAIL_GRAPHICS_DIAGNOSTICS") && diagnostics++ < 12)
        std::fprintf(stderr, "Virgl readback: resource=%u format=%u size=%ux%u status=%d\n",
                     id, textureFormat, rect.width, rect.height, result);
    return !result;
}
}

#ifdef HARMOSAIL_VIRGL_OWNERS
static bool copyHolders(const uml::gpu::ContextMemoryLedger& source, harmosail::graphics::GraphicsHolders* result) {
    using namespace harmosail::graphics;
    if (!result) return false;
    *result = {};
    try {
        auto snapshot = source.snapshot(Clock::now(), GraphicsHolders::capacity, Clock::duration::zero(), 1);
        result->totalBytes = snapshot.totalBytes;
        for (const auto& holder : snapshot.holders) {
            auto& row = result->rows[result->count++];
            row.bytes = holder.bytes;
            row.pid = holder.pid;
            row.contextId = holder.contextId;
            // Keep guest-controlled names on one line and valid for UTF-8 consumers.
            size_t n = std::min(holder.name.size(), sizeof(row.name) - 1);
            for (size_t i = 0; i < n; ++i) {
                unsigned char c = holder.name[i];
                row.name[i] = (c >= 32 && c < 127) ? c : '?';
            }
        }
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}
extern "C" bool harmosail_virgl_holders_v1(harmosail::graphics::GraphicsHolders* result) {
    return copyHolders(harmosail::graphics::ledger, result);
}
#endif
#ifdef HARMOSAIL_VENUS_OWNERS
extern "C" bool harmosail_venus_holders_v1(harmosail::graphics::GraphicsHolders* result) {
    return copyHolders(harmosail::graphics::venusLedger, result);
}
#endif
