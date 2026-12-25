// SPDX-License-Identifier: GPL-2.0-or-later
//
// Native ROM/OTA importer for AndVM-Harmony.
//
// Accepts:
//   * an A/B full OTA ZIP containing payload.bin (ZIP64 supported, stored),
//   * a bare payload.bin (Android update_engine v1/v2, full operations),
//   * a ZIP holding the five core partition images system/system_ext/product/
//     vendor/odm (.img, raw or Android sparse), optionally deflated; extra
//     ColorOS/OnePlus my_* and *_dlkm partition images are included if present.
//
// It writes a raw GPT Android system disk (512-byte sectors) whose core
// partition names match the fixed fstab.uml used by the stock Android 17
// ramdisk: system, system_ext, product, vendor, odm.  Optional my_* partitions
// are exposed by GPT name for the guest vendor mount scripts.  The writable
// misc/metadata/userdata disk is created separately by the native carrier.

#include "ota_import.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <zlib.h>
#ifdef OTA_DEBUG
#define DBG(...) std::fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif
extern "C" {
#include <bzlib.h>
#include "xz.h"
void xz_crc32_init(void);
void xz_crc64_init(void);
}

namespace andvm {
namespace {

constexpr uint64_t SECTOR = 512;
constexpr uint64_t GPT_ENTRY_COUNT = 128;
constexpr uint64_t GPT_ENTRY_SIZE = 128;
constexpr uint64_t GPT_TABLE_BYTES = GPT_ENTRY_COUNT * GPT_ENTRY_SIZE;
constexpr uint64_t GPT_TABLE_SECTORS = GPT_TABLE_BYTES / SECTOR;
constexpr uint64_t FIRST_USABLE_LBA = 2 + GPT_TABLE_SECTORS;
constexpr uint64_t ALIGN_BYTES = 4096;
constexpr uint64_t MAX_PARTITION_BYTES = 24ull << 30;
constexpr uint64_t MAX_DISK_BYTES = 64ull << 30;
constexpr size_t IO_CHUNK = 1u << 20;
constexpr size_t IN_CHUNK = 1u << 18;

struct ImportError : std::runtime_error {
    explicit ImportError(const std::string& m) : std::runtime_error(m) {}
};
[[noreturn]] void fail(const std::string& message) { throw ImportError(message); }

std::string errnoText() {
    return std::strerror(errno);
}

// ---------------------------------------------------------------- job state

struct Job {
    std::mutex mutex;
    std::thread worker;
    bool hasWorker = false;

    bool running = false;
    bool done = false;
    bool ok = false;
    bool cancelled = false;
    int percent = 0;
    std::string stage;
    std::string message;

    std::atomic<bool> cancel{false};

    std::atomic<uint64_t> workDone{0};
    std::atomic<uint64_t> workTotal{0};
    std::string activeStage;
};

Job& job() {
    static Job* instance = new Job();
    return *instance;
}

void setStatus(const std::string& stage, int percent) {
    Job& j = job();
    std::lock_guard<std::mutex> lock(j.mutex);
    j.stage = stage;
    if (percent >= 0 && percent > j.percent) j.percent = percent;
}

void progressSetTotal(uint64_t total) {
    Job& j = job();
    j.workDone.store(0);
    j.workTotal.store(total ? total : 1);
}

void progressAdd(uint64_t bytes, const std::string& stage) {
    Job& j = job();
    if (j.cancel.load(std::memory_order_relaxed)) fail("已取消导入");
    uint64_t done = j.workDone.fetch_add(bytes) + bytes;
    uint64_t total = j.workTotal.load();
    if (!total) total = 1;
    int percent = (int)(5 + std::min<uint64_t>(done, total) * 86 / total);
    if (percent > 91) percent = 91;
    std::lock_guard<std::mutex> lock(j.mutex);
    if (j.stage != stage) j.stage = stage;
    if (percent > j.percent) j.percent = percent;
    if (j.percent > 91) j.percent = 91;
}

void checkCancel() {
    if (job().cancel.load(std::memory_order_relaxed)) fail("已取消导入");
}

// ---------------------------------------------------------------- IO helpers

#ifdef _WIN32
uint64_t fdSize(int fd) {
    struct _stat64 st;
    if (_fstat64(fd, &st) != 0) fail("无法读取文件信息: " + errnoText());
    return (uint64_t)st.st_size;
}
void resizeFile(int fd, uint64_t size) {
    if (_chsize_s(fd, (__int64)size) != 0) {
        if (errno == ENOSPC) fail("手机存储空间不足，无法写入 ROM 镜像");
        fail("无法分配镜像空间: " + errnoText());
    }
}
void preadAll(int fd, void* buf, size_t len, uint64_t off) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    while (len) {
        if (_lseeki64(fd, (__int64)off, SEEK_SET) < 0) fail("读取 ROM 包失败: " + errnoText());
        unsigned int chunk = (unsigned int)std::min<size_t>(len, 1u << 28);
        int n = _read(fd, p, chunk);
        if (n < 0) fail("读取 ROM 包失败: " + errnoText());
        if (n == 0) fail("读取 ROM 包失败：数据不完整");
        p += n;
        len -= (size_t)n;
        off += (uint64_t)n;
    }
}
void writeAt(int fd, uint64_t off, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    while (len) {
        if (_lseeki64(fd, (__int64)off, SEEK_SET) < 0) fail("写入镜像失败: " + errnoText());
        unsigned int chunk = (unsigned int)std::min<size_t>(len, 1u << 28);
        int n = _write(fd, p, chunk);
        if (n < 0) {
            if (errno == ENOSPC) fail("手机存储空间不足，无法写入 ROM 镜像");
            fail("写入镜像失败: " + errnoText());
        }
        if (n == 0) fail("写入镜像失败");
        p += n;
        len -= (size_t)n;
        off += (uint64_t)n;
    }
}
void syncFd(int fd) { _commit(fd); }
#else
uint64_t fdSize(int fd) {
    struct stat st;
    if (fstat(fd, &st) != 0) fail("无法读取文件信息: " + errnoText());
    return (uint64_t)st.st_size;
}
void resizeFile(int fd, uint64_t size) {
    if (ftruncate(fd, (off_t)size) != 0) {
        if (errno == ENOSPC) fail("手机存储空间不足，无法写入 ROM 镜像");
        fail("无法分配镜像空间: " + errnoText());
    }
}
void preadAll(int fd, void* buf, size_t len, uint64_t off) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    while (len) {
        ssize_t n = pread(fd, p, len, (off_t)off);
        if (n < 0) {
            if (errno == EINTR) continue;
            fail("读取 ROM 包失败: " + errnoText());
        }
        if (n == 0) fail("读取 ROM 包失败：数据不完整");
        p += n;
        len -= (size_t)n;
        off += (uint64_t)n;
    }
}
void writeAt(int fd, uint64_t off, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    while (len) {
        ssize_t n = pwrite(fd, p, len, (off_t)off);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == ENOSPC || errno == EDQUOT) fail("手机存储空间不足，无法写入 ROM 镜像");
            fail("写入镜像失败: " + errnoText());
        }
        if (n == 0) fail("写入镜像失败");
        p += n;
        len -= (size_t)n;
        off += (uint64_t)n;
    }
}
void syncFd(int fd) { fsync(fd); }
#endif

uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint64_t le64(const uint8_t* p) {
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}
uint64_t be64(const uint8_t* p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) |
           ((uint64_t)p[3] << 32) | ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}
uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
void putLe16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void putLe32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
void putLe64(uint8_t* p, uint64_t v) { putLe32(p, (uint32_t)v); putLe32(p + 4, (uint32_t)(v >> 32)); }
uint64_t alignUp(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

// ---------------------------------------------------------------- ZIP reader

struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t dataOffset = 0;
    bool isDirectory() const { return !name.empty() && name.back() == '/'; }
    std::string baseName() const {
        size_t pos = name.find_last_of('/');
        return pos == std::string::npos ? name : name.substr(pos + 1);
    }
};

std::string baseName(const std::string& name) {
    size_t pos = name.find_last_of('/');
    return pos == std::string::npos ? name : name.substr(pos + 1);
}

std::vector<ZipEntry> openZip(int fd, uint64_t fileSize) {
    if (fileSize < 22) fail("ROM 包不是有效的 ZIP 文件");
    uint64_t tailLen = std::min<uint64_t>(fileSize, 65535 + 22 + 20 + 128);
    std::vector<uint8_t> tail((size_t)tailLen);
    preadAll(fd, tail.data(), tail.size(), fileSize - tailLen);
    int64_t eocd = -1;
    for (int64_t i = (int64_t)tailLen - 22; i >= 0; --i) {
        if (le32(tail.data() + i) == 0x06054b50u) {
            uint16_t comment = le16(tail.data() + i + 20);
            if ((uint64_t)i + 22 + comment == tailLen) {
                eocd = i;
                break;
            }
        }
    }
    if (eocd < 0) fail("ROM 包不是有效的 ZIP 文件（未找到目录结尾）");
    const uint8_t* e = tail.data() + eocd;
    uint64_t entries = le16(e + 10);
    uint64_t cdSize = le32(e + 12);
    uint64_t cdOffset = le32(e + 16);
    if (entries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF) {
        int64_t locPos = eocd - 20;
        if (locPos < 0 || le32(tail.data() + locPos) != 0x07064b50u) fail("ZIP64 目录定位器缺失");
        uint64_t zpos = le64(tail.data() + locPos + 8);
        if (zpos + 56 > fileSize) fail("ZIP64 目录记录超出文件范围");
        uint8_t z[56];
        preadAll(fd, z, sizeof(z), zpos);
        if (le32(z) != 0x06064b50u) fail("ZIP64 目录记录无效");
        entries = le64(z + 32);
        cdSize = le64(z + 40);
        cdOffset = le64(z + 48);
    }
    if (entries > 200000 || cdSize > (256ull << 20) || cdOffset + cdSize > fileSize) {
        fail("ZIP 中央目录无效");
    }
    std::vector<uint8_t> cd((size_t)cdSize);
    preadAll(fd, cd.data(), cd.size(), cdOffset);
    std::vector<ZipEntry> result;
    result.reserve((size_t)std::min<uint64_t>(entries, 4096));
    size_t pos = 0;
    for (uint64_t i = 0; i < entries; ++i) {
        if (pos + 46 > cd.size() || le32(cd.data() + pos) != 0x02014b50u) fail("ZIP 中央目录项损坏");
        const uint8_t* h = cd.data() + pos;
        ZipEntry entry;
        entry.method = le16(h + 10);
        entry.compSize = le32(h + 20);
        entry.uncompSize = le32(h + 24);
        uint16_t nameLen = le16(h + 28);
        uint16_t extraLen = le16(h + 30);
        uint16_t commentLen = le16(h + 32);
        uint64_t localOffset = le32(h + 42);
        if (pos + 46 + (size_t)nameLen + extraLen + commentLen > cd.size()) fail("ZIP 中央目录项越界");
        entry.name.assign(reinterpret_cast<const char*>(h + 46), nameLen);
        const uint8_t* extra = h + 46 + nameLen;
        size_t x = 0;
        while (x + 4 <= extraLen) {
            uint16_t id = le16(extra + x);
            uint16_t sz = le16(extra + x + 2);
            if (x + 4 + sz > extraLen) break;
            if (id == 0x0001) {
                size_t q = x + 4;
                if (entry.uncompSize == 0xFFFFFFFFull && q + 8 <= x + 4 + sz) { entry.uncompSize = le64(extra + q); q += 8; }
                if (entry.compSize == 0xFFFFFFFFull && q + 8 <= x + 4 + sz) { entry.compSize = le64(extra + q); q += 8; }
                if (localOffset == 0xFFFFFFFFull && q + 8 <= x + 4 + sz) { localOffset = le64(extra + q); q += 8; }
            }
            x += 4 + sz;
        }
        if (localOffset + 30 > fileSize) fail("ZIP 本地文件头超出范围");
        uint8_t lh[30];
        preadAll(fd, lh, sizeof(lh), localOffset);
        if (le32(lh) != 0x04034b50u) fail("ZIP 本地文件头无效");
        uint16_t lName = le16(lh + 26);
        uint16_t lExtra = le16(lh + 28);
        entry.dataOffset = localOffset + 30 + lName + lExtra;
        if (entry.method != 0 && entry.method != 8) {
            // Unsupported compression inside an entry we may not need; keep it
            // so callers can report a precise error only when required.
            entry.dataOffset = 0;
        } else if (entry.dataOffset + entry.compSize > fileSize) {
            fail("ZIP 条目数据超出文件范围");
        }
        pos += 46 + (size_t)nameLen + extraLen + commentLen;
        result.push_back(std::move(entry));
    }
    return result;
}

class ZipStream {
public:
    ZipStream(int fd, const ZipEntry& entry) : fd_(fd), entry_(entry) {
        if (entry.method == 8) {
            std::memset(&z_, 0, sizeof(z_));
            if (inflateInit2(&z_, -MAX_WBITS) != Z_OK) fail("ZIP 解压初始化失败");
            deflate_ = true;
            compLeft_ = entry.compSize;
        } else if (entry.method == 0) {
            storedLeft_ = entry.compSize;
        }
    }
    ~ZipStream() {
        if (deflate_) inflateEnd(&z_);
    }
    ZipStream(const ZipStream&) = delete;
    ZipStream& operator=(const ZipStream&) = delete;

    // Reads up to len uncompressed bytes; returns 0 at end of entry.
    size_t read(uint8_t* out, size_t len) {
        if (len == 0 || finished_) return 0;
        if (!deflate_) {
            if (entry_.method != 0) fail("ZIP 条目使用了不支持的压缩方式");
            size_t chunk = (size_t)std::min<uint64_t>(len, storedLeft_);
            if (chunk) {
                preadAll(fd_, out, chunk, entry_.dataOffset + storedPos_);
                storedPos_ += chunk;
                storedLeft_ -= chunk;
                produced_ += chunk;
            }
            if (storedLeft_ == 0) finished_ = true;
            return chunk;
        }
        size_t total = 0;
        while (total < len) {
            if (z_.avail_in == 0 && compLeft_ > 0) {
                if (in_.empty()) in_.resize(IN_CHUNK);
                size_t want = (size_t)std::min<uint64_t>(IN_CHUNK, compLeft_);
                preadAll(fd_, in_.data(), want, entry_.dataOffset + compPos_);
                if (produced_ == 0) DBG("zip refill dataOff=%llu compPos=%llu want=%zu bytes=%02x %02x %02x %02x avail_in_before=%u\n", (unsigned long long)entry_.dataOffset, (unsigned long long)compPos_, want, in_[0], in_[1], in_[2], in_[3], z_.avail_in);
                compPos_ += want;
                compLeft_ -= want;
                z_.next_in = in_.data();
                z_.avail_in = (uInt)want;
            }
            size_t outReq = std::min<size_t>(len - total, 1u << 30);
            z_.next_out = out + total;
            z_.avail_out = (uInt)outReq;
            int ret = inflate(&z_, Z_NO_FLUSH);
            size_t producedNow = outReq - (size_t)z_.avail_out;
            if (produced_ == 0 && total == 0) DBG("zip first inflate ret=%d dataOff=%llu compSize=%llu want=%zu avail_in=%u outReq=%zu produced=%zu first=%02x\n", ret, (unsigned long long)entry_.dataOffset, (unsigned long long)entry_.compSize, outReq, z_.avail_in, outReq, producedNow, in_.empty()?0:in_[0]);
            total += producedNow;
            produced_ += producedNow;
            if (produced_ > entry_.uncompSize) fail("ZIP 条目解压大小超出声明");
            if (ret == Z_STREAM_END) {
                finished_ = true;
                if (produced_ != entry_.uncompSize) fail("ZIP 条目解压大小与声明不符");
                break;
            }
            if (ret != Z_OK && ret != Z_BUF_ERROR) { DBG("zip inflate ret=%d entry=%s comp=%llu uncomp=%llu produced=%llu\n", ret, entry_.name.c_str(), (unsigned long long)entry_.compSize, (unsigned long long)entry_.uncompSize, (unsigned long long)produced_); fail("ZIP 解压失败"); }
            if (producedNow == 0) {
                DBG("zip no progress ret=%d avail_in=%u compLeft=%llu\n", ret, z_.avail_in, (unsigned long long)compLeft_);
                if (z_.avail_in > 0) fail("ZIP 解压失败（数据损坏）");
                if (compLeft_ == 0) {
                    if (produced_ == entry_.uncompSize) {
                        finished_ = true;
                        break;
                    }
                    fail("ZIP 条目数据不完整");
                }
            }
        }
        return total;
    }

private:
    int fd_;
    ZipEntry entry_;
    bool deflate_ = false;
    bool finished_ = false;
    z_stream z_{};
    std::vector<uint8_t> in_;
    uint64_t storedPos_ = 0;
    uint64_t storedLeft_ = 0;
    uint64_t compPos_ = 0;
    uint64_t compLeft_ = 0;
    uint64_t produced_ = 0;
};

// ---------------------------------------------------------------- protobuf

class Pb {
public:
    Pb(const uint8_t* data, size_t size) : p_(data), end_(data + size) {}
    bool eof() const { return p_ >= end_; }
    size_t remaining() const { return (size_t)(end_ - p_); }

    uint64_t varint() {
        uint64_t result = 0;
        int shift = 0;
        while (p_ < end_) {
            uint8_t b = *p_++;
            if (shift == 63 && b > 1) fail("payload 清单损坏（varint 溢出）");
            result |= (uint64_t)(b & 0x7f) << shift;
            if (!(b & 0x80)) return result;
            shift += 7;
            if (shift > 63) fail("payload 清单损坏（varint 过长）");
        }
        fail("payload 清单损坏（varint 截断）");
    }
    void advance(uint64_t n) {
        if (n > remaining()) fail("payload 清单损坏（越界）");
        p_ += n;
    }
    const uint8_t* bytes(uint64_t& len) {
        len = varint();
        if (len > remaining()) fail("payload 清单损坏（长度越界）");
        const uint8_t* r = p_;
        p_ += len;
        return r;
    }
    std::string string() {
        uint64_t len = 0;
        const uint8_t* d = bytes(len);
        return std::string(reinterpret_cast<const char*>(d), (size_t)len);
    }
    void skip(uint32_t wire) {
        switch (wire) {
            case 0: (void)varint(); break;
            case 1: advance(8); break;
            case 2: { uint64_t l = 0; (void)bytes(l); break; }
            case 5: advance(4); break;
            default: fail("payload 清单损坏（未知字段类型）");
        }
    }

private:
    const uint8_t* p_;
    const uint8_t* end_;
};

struct Extent {
    uint64_t startBlock = 0;
    uint64_t numBlocks = 0;
};

struct Op {
    uint64_t type = 0;
    uint64_t dataOffset = 0;
    uint64_t dataLength = 0;
    bool hasDstLength = false;
    uint64_t dstLength = 0;
    bool hasSrc = false;
    std::vector<Extent> dst;
};

struct Partition {
    std::string name;
    std::string fsType;
    bool hasNewInfo = false;
    uint64_t newSize = 0;
    std::vector<Op> ops;
};

struct Manifest {
    uint64_t blockSize = 4096;
    std::vector<Partition> parts;
};

void parseKey(Pb& pb, uint32_t& field, uint32_t& wire) {
    uint64_t key = pb.varint();
    field = (uint32_t)(key >> 3);
    wire = (uint32_t)(key & 7);
    if (field == 0) fail("payload 清单损坏（字段号为零）");
}

Extent parseExtent(Pb& pb) {
    Extent e;
    while (!pb.eof()) {
        uint32_t f = 0, w = 0;
        parseKey(pb, f, w);
        if (f == 1 && w == 0) e.startBlock = pb.varint();
        else if (f == 2 && w == 0) e.numBlocks = pb.varint();
        else pb.skip(w);
    }
    return e;
}

Op parseOp(const uint8_t* data, size_t size) {
    Pb pb(data, size);
    Op op;
    bool sawType = false;
    uint64_t extentCount = 0;
    while (!pb.eof()) {
        uint32_t f = 0, w = 0;
        parseKey(pb, f, w);
        if (f == 1 && w == 0) { op.type = pb.varint(); sawType = true; }
        else if (f == 2 && w == 0) op.dataOffset = pb.varint();
        else if (f == 3 && w == 0) op.dataLength = pb.varint();
        else if (f == 4 && w == 2) {
            // src_extents: only incremental OTAs carry them.
            uint64_t len = 0;
            (void)pb.bytes(len);
            op.hasSrc = true;
        }
        else if (f == 5 && w == 0) { op.hasSrc = true; (void)pb.varint(); }
        else if (f == 6 && w == 2) {
            uint64_t len = 0;
            const uint8_t* d = pb.bytes(len);
            Pb sub(d, (size_t)len);
            Extent e;
            while (!sub.eof()) {
                uint32_t sf = 0, sw = 0;
                parseKey(sub, sf, sw);
                if (sf == 1 && sw == 0) e.startBlock = sub.varint();
                else if (sf == 2 && sw == 0) e.numBlocks = sub.varint();
                else sub.skip(sw);
            }
            if (!e.numBlocks) fail("payload 清单损坏（空分区段）");
            op.dst.push_back(e);
            if (++extentCount > 65536) fail("payload 清单损坏（分区段过多）");
        }
        else if (f == 7 && w == 0) { op.dstLength = pb.varint(); op.hasDstLength = true; }
        else pb.skip(w);
    }
    if (!sawType) fail("payload 清单损坏（缺少操作类型）");
    return op;
}

Partition parsePartition(const uint8_t* data, size_t size) {
    Pb pb(data, size);
    Partition part;
    bool sawName = false;
    while (!pb.eof()) {
        uint32_t f = 0, w = 0;
        parseKey(pb, f, w);
        if (f == 1 && w == 2) {
            part.name = pb.string();
            if (part.name.empty() || part.name.size() > 64) fail("payload 清单损坏（分区名无效）");
            sawName = true;
        } else if (f == 4 && w == 2) {
            part.fsType = pb.string();
        } else if (f == 7 && w == 2) {
            uint64_t len = 0;
            const uint8_t* d = pb.bytes(len);
            Pb sub(d, (size_t)len);
            while (!sub.eof()) {
                uint32_t sf = 0, sw = 0;
                parseKey(sub, sf, sw);
                if (sf == 1 && sw == 0) {
                    part.newSize = sub.varint();
                    part.hasNewInfo = true;
                } else sub.skip(sw);
            }
        } else if (f == 8 && w == 2) {
            uint64_t len = 0;
            const uint8_t* d = pb.bytes(len);
            if (part.ops.size() >= 200000) fail("payload 清单损坏（操作过多）");
            part.ops.push_back(parseOp(d, (size_t)len));
        } else pb.skip(w);
    }
    if (!sawName) fail("payload 清单损坏（缺少分区名）");
    return part;
}

Manifest parseManifest(const uint8_t* data, size_t size) {
    Manifest m;
    Pb pb(data, size);
    while (!pb.eof()) {
        uint32_t f = 0, w = 0;
        parseKey(pb, f, w);
        if (f == 3 && w == 0) m.blockSize = pb.varint();
        else if (f == 13 && w == 2) {
            uint64_t len = 0;
            const uint8_t* d = pb.bytes(len);
            if (m.parts.size() >= 256) fail("payload 清单损坏（分区过多）");
            m.parts.push_back(parsePartition(d, (size_t)len));
        } else pb.skip(w);
    }
    if (m.blockSize < 512 || m.blockSize > (1u << 20) || (m.blockSize & (m.blockSize - 1)) != 0) {
        fail("payload 清单损坏（块大小无效）");
    }
    return m;
}

// ---------------------------------------------------------------- extent sink

struct ExtentSink {
    int fd;
    uint64_t base;
    const std::vector<Extent>& extents;
    uint64_t blockSize;
    uint64_t limit;
    uint64_t written = 0;
    size_t index = 0;
    uint64_t usedInExtent = 0;

    void write(const uint8_t* data, size_t len) {
        if (written + len > limit) fail("分区数据超出声明长度");
        while (len) {
            if (index >= extents.size()) fail("分区数据超出目标分区范围");
            uint64_t capacity = extents[index].numBlocks * blockSize;
            if (usedInExtent >= capacity) {
                ++index;
                usedInExtent = 0;
                continue;
            }
            uint64_t room = capacity - usedInExtent;
            size_t chunk = (size_t)std::min<uint64_t>(len, room);
            uint64_t offset = base + extents[index].startBlock * blockSize + usedInExtent;
            writeAt(fd, offset, data, chunk);
            data += chunk;
            len -= chunk;
            written += chunk;
            usedInExtent += chunk;
            if (usedInExtent == capacity) {
                ++index;
                usedInExtent = 0;
            }
        }
    }
};

uint64_t extentsCapacity(const Op& op, uint64_t blockSize) {
    uint64_t total = 0;
    for (const auto& e : op.dst) {
        if (e.numBlocks > (MAX_PARTITION_BYTES / blockSize) || total > MAX_PARTITION_BYTES) fail("payload 分区段过大");
        total += e.numBlocks * blockSize;
    }
    return total;
}

// ---------------------------------------------------------------- decoders

void ensureXzInit() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        xz_crc32_init();
        xz_crc64_init();
    });
}

void streamCopy(int srcFd, uint64_t srcOff, uint64_t srcLen, ExtentSink& sink,
                const std::string& stage, uint64_t* progressCounter = nullptr) {
    std::vector<uint8_t> buf(IO_CHUNK);
    uint64_t left = srcLen;
    uint64_t pos = srcOff;
    while (left) {
        checkCancel();
        size_t want = (size_t)std::min<uint64_t>(left, buf.size());
        preadAll(srcFd, buf.data(), want, pos);
        sink.write(buf.data(), want);
        pos += want;
        left -= want;
        if (progressCounter) *progressCounter += want;
        progressAdd(want, stage);
    }
}

void decodeXz(int srcFd, uint64_t srcOff, uint64_t srcLen, uint64_t expected, ExtentSink& sink,
              const std::string& stage) {
    ensureXzInit();
    xz_dec* dec = xz_dec_init(XZ_DYNALLOC, 64u << 20);
    if (!dec) fail("内存不足，无法初始化解压器");
    struct Guard {
        xz_dec* s;
        ~Guard() { xz_dec_end(s); }
    } guard{dec};
    std::vector<uint8_t> in(IN_CHUNK), out(IO_CHUNK);
    uint64_t srcRead = 0, produced = 0;
    size_t inFill = 0, inPos = 0;
    bool ended = false;
    while (!ended) {
        checkCancel();
        if (inPos == inFill && srcRead < srcLen) {
            size_t want = (size_t)std::min<uint64_t>(IN_CHUNK, srcLen - srcRead);
            preadAll(srcFd, in.data(), want, srcOff + srcRead);
            srcRead += want;
            inFill = want;
            inPos = 0;
        }
        xz_buf b{};
        b.in = in.data();
        b.in_pos = inPos;
        b.in_size = inFill;
        b.out = out.data();
        b.out_pos = 0;
        b.out_size = IO_CHUNK;
        enum xz_ret ret = xz_dec_run(dec, &b);
        inPos = b.in_pos;
        if (b.out_pos) {
            produced += b.out_pos;
            if (produced > expected) fail("XZ 解压输出超过分区预期大小");
            sink.write(out.data(), b.out_pos);
            progressAdd(b.out_pos, stage);
        }
        if (ret == XZ_STREAM_END) {
            ended = true;
            break;
        }
        if (ret != XZ_OK && ret != XZ_BUF_ERROR) {
            DBG("xz ret=%d inPos=%zu inFill=%zu srcRead=%llu srcLen=%llu produced=%llu out_pos=%zu\n", (int)ret, inPos, inFill, (unsigned long long)srcRead, (unsigned long long)srcLen, (unsigned long long)produced, (size_t)b.out_pos);
            fail(ret == XZ_MEMLIMIT_ERROR ? "XZ 字典超过内存限制" : "XZ 解压失败（数据损坏）");
        }
        if (b.out_pos == 0 && inPos == inFill && srcRead >= srcLen) {
            fail("XZ 数据不完整");
        }
        if (b.out_pos == 0 && ret == XZ_BUF_ERROR && inPos == inFill && srcRead < srcLen) {
            // Needs more input next iteration.
            continue;
        }
        if (b.out_pos == 0 && ret == XZ_BUF_ERROR && srcRead >= srcLen) fail("XZ 数据不完整");
    }
    if (produced != expected) fail("XZ 解压大小与分区预期不符");
}

void decodeBz2(int srcFd, uint64_t srcOff, uint64_t srcLen, uint64_t expected, ExtentSink& sink,
               const std::string& stage) {
    bz_stream s{};
    if (BZ2_bzDecompressInit(&s, 0, 0) != BZ_OK) fail("BZIP2 解压初始化失败");
    struct Guard {
        bz_stream* s;
        ~Guard() { BZ2_bzDecompressEnd(s); }
    } guard{&s};
    std::vector<uint8_t> in(IN_CHUNK), out(IO_CHUNK);
    uint64_t srcRead = 0, produced = 0;
    size_t inFill = 0, inPos = 0;
    bool ended = false;
    while (!ended) {
        checkCancel();
        if (inPos == inFill && srcRead < srcLen) {
            size_t want = (size_t)std::min<uint64_t>(IN_CHUNK, srcLen - srcRead);
            preadAll(srcFd, in.data(), want, srcOff + srcRead);
            srcRead += want;
            inFill = want;
            inPos = 0;
        }
        s.next_in = reinterpret_cast<char*>(in.data() + inPos);
        s.avail_in = (unsigned)(inFill - inPos);
        s.next_out = reinterpret_cast<char*>(out.data());
        s.avail_out = (unsigned)IO_CHUNK;
        int ret = BZ2_bzDecompress(&s);
        inPos = inFill - s.avail_in;
        size_t made = IO_CHUNK - s.avail_out;
        if (made) {
            produced += made;
            if (produced > expected) fail("BZIP2 解压输出超过分区预期大小");
            sink.write(out.data(), made);
            progressAdd(made, stage);
        }
        if (ret == BZ_STREAM_END) {
            ended = true;
            break;
        }
        if (ret != BZ_OK) fail("BZIP2 解压失败（数据损坏）");
        if (made == 0 && s.avail_in == 0 && srcRead >= srcLen) fail("BZIP2 数据不完整");
    }
    if (produced != expected) fail("BZIP2 解压大小与分区预期不符");
}

// ---------------------------------------------------------------- GPT layout

struct Guid {
    uint8_t b[16]{};
};

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

Guid guidFromText(const char* text) {
    Guid g;
    auto readHex = [&](const char*& p, int digits) -> uint64_t {
        uint64_t v = 0;
        for (int i = 0; i < digits; ++i) {
            int h = hexVal(*p++);
            if (h < 0) fail("内部 GUID 配置无效");
            v = (v << 4) | (uint64_t)h;
        }
        return v;
    };
    const char* p = text;
    uint64_t a = readHex(p, 8);
    ++p;
    uint64_t b = readHex(p, 4);
    ++p;
    uint64_t c = readHex(p, 4);
    ++p;
    uint64_t d = readHex(p, 4);
    ++p;
    uint64_t eHi = readHex(p, 4);
    uint64_t eLo = readHex(p, 8);
    g.b[0] = (uint8_t)a;
    g.b[1] = (uint8_t)(a >> 8);
    g.b[2] = (uint8_t)(a >> 16);
    g.b[3] = (uint8_t)(a >> 24);
    g.b[4] = (uint8_t)b;
    g.b[5] = (uint8_t)(b >> 8);
    g.b[6] = (uint8_t)c;
    g.b[7] = (uint8_t)(c >> 8);
    g.b[8] = (uint8_t)(d >> 8);
    g.b[9] = (uint8_t)d;
    g.b[10] = (uint8_t)(eHi >> 8);
    g.b[11] = (uint8_t)eHi;
    g.b[12] = (uint8_t)(eLo >> 24);
    g.b[13] = (uint8_t)(eLo >> 16);
    g.b[14] = (uint8_t)(eLo >> 8);
    g.b[15] = (uint8_t)eLo;
    return g;
}

uint32_t crc32Of(const uint8_t* data, size_t size) {
    return (uint32_t)crc32(0L, data, (uInt)size);
}

struct PartLayout {
    std::string name;
    uint64_t dataBytes = 0;
    uint64_t start = 0;
    uint64_t size = 0;
    const char* uniqueGuid = nullptr;
};

const char* kTypeGuid = "0fc63daf-8483-4772-8e79-3d69d8477de4";
const char* kDiskGuid = "358779df-968e-55bb-b626-1c9aea73298d";

uint64_t planDisk(std::vector<PartLayout>& parts) {
    uint64_t next = FIRST_USABLE_LBA * SECTOR;
    for (auto& p : parts) {
        if (p.dataBytes == 0) fail("分区 " + p.name + " 大小为 0");
        if (p.dataBytes > MAX_PARTITION_BYTES) fail("分区 " + p.name + " 过大");
        p.start = alignUp(next, ALIGN_BYTES);
        p.size = alignUp(p.dataBytes, ALIGN_BYTES);
        next = p.start + p.size;
        if (next > MAX_DISK_BYTES) fail("ROM 镜像总大小超出支持范围");
    }
    uint64_t endSector = next / SECTOR;
    uint64_t sectors = endSector + GPT_TABLE_SECTORS + 1;  // backup entries + header
    return sectors * SECTOR;
}

void writeGpt(int fd, uint64_t diskBytes, const std::vector<PartLayout>& parts) {
    const uint64_t sectorCount = diskBytes / SECTOR;
    if (diskBytes % SECTOR || sectorCount < FIRST_USABLE_LBA + GPT_TABLE_SECTORS + 2) fail("磁盘几何无效");
    const uint64_t lastUsable = sectorCount - GPT_TABLE_SECTORS - 2;
    const uint64_t backupEntriesLba = sectorCount - GPT_TABLE_SECTORS - 1;

    std::vector<uint8_t> table((size_t)GPT_TABLE_BYTES, 0);
    Guid type = guidFromText(kTypeGuid);
    Guid diskGuid = guidFromText(kDiskGuid);
    if (parts.size() > GPT_ENTRY_COUNT) fail("分区数量过多");
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        const uint64_t first = p.start / SECTOR;
        const uint64_t last = (p.start + p.size) / SECTOR - 1;
        if (p.start % SECTOR || (p.start + p.size) % SECTOR || first < FIRST_USABLE_LBA || last > lastUsable) {
            fail("分区 " + p.name + " 不在 GPT 可用范围内");
        }
        Guid uniq = guidFromText(p.uniqueGuid);
        uint8_t* e = table.data() + i * GPT_ENTRY_SIZE;
        std::memcpy(e, type.b, 16);
        std::memcpy(e + 16, uniq.b, 16);
        putLe64(e + 32, first);
        putLe64(e + 40, last);
        putLe64(e + 48, 0);
        for (size_t c = 0; c < p.name.size() && c < 36; ++c) {
            e[56 + c * 2] = (uint8_t)p.name[c];
            e[56 + c * 2 + 1] = 0;
        }
    }
    const uint32_t tableCrc = crc32Of(table.data(), table.size());

    auto makeHeader = [&](uint64_t currentLba, uint64_t backupLba, uint64_t entriesLba) {
        std::vector<uint8_t> h((size_t)SECTOR, 0);
        std::memcpy(h.data(), "EFI PART", 8);
        putLe32(h.data() + 8, 0x00010000u);
        putLe32(h.data() + 12, 92);
        putLe32(h.data() + 16, 0);  // header CRC placeholder
        putLe32(h.data() + 20, 0);
        putLe64(h.data() + 24, currentLba);
        putLe64(h.data() + 32, backupLba);
        putLe64(h.data() + 40, FIRST_USABLE_LBA);
        putLe64(h.data() + 48, lastUsable);
        std::memcpy(h.data() + 56, diskGuid.b, 16);
        putLe64(h.data() + 72, entriesLba);
        putLe32(h.data() + 80, (uint32_t)GPT_ENTRY_COUNT);
        putLe32(h.data() + 84, (uint32_t)GPT_ENTRY_SIZE);
        putLe32(h.data() + 88, tableCrc);
        putLe32(h.data() + 16, crc32Of(h.data(), 92));
        return h;
    };

    std::vector<uint8_t> mbr((size_t)SECTOR, 0);
    uint32_t mbrSectors = (uint32_t)std::min<uint64_t>(sectorCount - 1, 0xFFFFFFFFull);
    mbr[446] = 0x00;
    mbr[447] = 0x00;
    mbr[448] = 0x02;
    mbr[449] = 0x00;
    mbr[450] = 0xEE;
    mbr[451] = 0xFF;
    mbr[452] = 0xFF;
    mbr[453] = 0xFF;
    putLe32(mbr.data() + 454, 1);
    putLe32(mbr.data() + 458, mbrSectors);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    auto primary = makeHeader(1, sectorCount - 1, 2);
    auto backup = makeHeader(sectorCount - 1, 1, backupEntriesLba);

    writeAt(fd, 0, mbr.data(), mbr.size());
    writeAt(fd, SECTOR, primary.data(), primary.size());
    writeAt(fd, 2 * SECTOR, table.data(), table.size());
    writeAt(fd, backupEntriesLba * SECTOR, table.data(), table.size());
    writeAt(fd, (sectorCount - 1) * SECTOR, backup.data(), backup.size());
}

// ---------------------------------------------------------------- constants

struct NeededPartition {
    const char* name;
    const char* uniqueGuid;
    bool required;
};

// Core AOSP/Lineage system partitions are mandatory; ColorOS/OnePlus full OTA
// packages also ship my_* product customisation and vendor_dlkm partitions.
// Those optional partitions are included whenever the payload provides them,
// so the generated GPT exposes /dev/block/by-name/<name> for the guest fstab.
const NeededPartition kNeeded[] = {
    {"system", "478179da-858a-572c-8130-e31643d17cd4", true},
    {"system_ext", "b93c230a-1394-583f-8020-5bf49ba043cf", true},
    {"product", "416cfbab-b208-5698-9d2b-b0535744aec3", true},
    {"vendor", "70990669-bfb4-5ee7-b8b0-eb9a46e27953", true},
    {"odm", "03ae4fa4-e900-55e8-9e6c-0f333b805171", true},
    {"my_product", "b8decd4e-bd46-5b4a-a80c-2177e40155a5", false},
    {"my_stock", "1b98e1de-3150-51da-9ae2-2a799023a6a1", false},
    {"my_bigball", "cdb06d78-e0c2-52f9-ba0e-3b8da7c3295b", false},
    {"my_heytap", "61d146bc-b4fb-51d8-bf2d-6a2da844eb8e", false},
    {"my_preload", "3d0352f3-b224-5a2d-b0a0-41500caa0e6e", false},
    {"my_region", "f915126a-6020-56e1-8531-6036fa06e8d5", false},
    {"my_engineering", "6de76581-759a-5b77-a30d-30ad1bd057e4", false},
    {"my_company", "4424343e-9697-523b-aa5a-240e4668ed1f", false},
    {"my_carrier", "955ca3f9-1b94-53a8-b134-37b0e34ebfef", false},
    {"my_manifest", "ce74865b-8809-5e71-841c-4a08a3c2684e", false},
    {"vendor_dlkm", "8e299fbd-c069-5b42-b5e2-ce0c080dd262", false},
    {"odm_dlkm", "ba4631f1-3f76-5262-91a8-33cda9de82be", false},
    {"system_dlkm", "a50da805-451c-592e-96c7-4c5dd2667717", false},
};
constexpr size_t kNeededCount = sizeof(kNeeded) / sizeof(kNeeded[0]);
constexpr size_t kRequiredCount = 5;

std::string partitionList() {
    std::string s;
    for (size_t i = 0; i < kNeededCount; ++i) {
        if (i) s += "/";
        s += kNeeded[i].name;
    }
    return s;
}

// ---------------------------------------------------------------- payload mode

struct PayloadSource {
    int fd;
    uint64_t base;  // absolute file offset of payload.bin start
    uint64_t size;
};

void importPayload(PayloadSource payload, int outFd) {
    setStatus("解析 payload 清单", 5);
    if (payload.size < 20) fail("payload.bin 过小或头部无效");
    uint8_t hdr[24] = {0};
    preadAll(payload.fd, hdr, 20, payload.base);
    if (std::memcmp(hdr, "CrAU", 4) != 0) fail("payload.bin 头部无效（缺少 CrAU 标识）");
    uint64_t version = be64(hdr + 4);
    uint64_t manifestSize = be64(hdr + 12);
    uint64_t signatureSize = 0;
    uint64_t headerSize = 20;
    if (version == 2) {
        if (payload.size < 24) fail("payload.bin 过小或头部无效");
        preadAll(payload.fd, hdr + 20, 4, payload.base + 20);
        signatureSize = be32(hdr + 20);
        headerSize = 24;
    } else if (version != 1) {
        fail("不支持 payload.bin 版本 " + std::to_string(version));
    }
    if (manifestSize == 0 || manifestSize > (128ull << 20)) fail("payload.bin 清单大小无效");
    if (headerSize + manifestSize + signatureSize > payload.size) fail("payload.bin 清单超出文件范围");
    std::vector<uint8_t> manifestBytes((size_t)manifestSize);
    preadAll(payload.fd, manifestBytes.data(), manifestBytes.size(), payload.base + headerSize);
    Manifest manifest = parseManifest(manifestBytes.data(), manifestBytes.size());
    const uint64_t dataBase = headerSize + manifestSize + signatureSize;
    const uint64_t payloadDataSize = payload.size - dataBase;

    // Locate the five partitions and validate their operations are full-OTA.
    std::vector<const Partition*> found(kNeededCount, nullptr);
    for (const auto& part : manifest.parts) {
        for (size_t i = 0; i < kNeededCount; ++i) {
            if (part.name == kNeeded[i].name) {
                if (found[i]) fail("payload 清单包含重复分区 " + part.name);
                found[i] = &part;
            }
        }
    }
    std::string missing;
    for (size_t i = 0; i < kRequiredCount; ++i) {
        if (!found[i]) {
            if (!missing.empty()) missing += "、";
            missing += kNeeded[i].name;
        }
    }
    if (!missing.empty()) {
        fail("payload 缺少分区：" + missing +
             "；AndVM 需要包含 " + partitionList() + " 的完整系统包（单一 GSI system.img 不能直接开机）");
    }
    std::vector<size_t> active;
    active.reserve(kNeededCount);
    for (size_t i = 0; i < kNeededCount; ++i) {
        if (found[i]) active.push_back(i);
    }

    std::vector<PartLayout> layout;
    layout.reserve(active.size());
    uint64_t totalWork = 0;
    for (size_t idx = 0; idx < active.size(); ++idx) {
        const size_t i = active[idx];
        const Partition& part = *found[i];
        PartLayout pl;
        pl.name = part.name;
        pl.uniqueGuid = kNeeded[i].uniqueGuid;
        uint64_t maxEnd = 0;
        for (const auto& op : part.ops) {
            if (op.hasSrc || !(op.type == 0 || op.type == 1 || op.type == 6 || op.type == 7 || op.type == 8)) {
                fail("检测到增量 OTA 或非全量操作（分区 " + part.name + "），无法独立导入；请使用官方全量卡刷包");
            }
            if (op.type == 0 || op.type == 1 || op.type == 8) {
                if (op.dataOffset > payloadDataSize || op.dataLength > payloadDataSize - op.dataOffset) {
                    fail("payload 数据范围越界（分区 " + part.name + "）");
                }
            }
            if (op.type != 6 && op.type != 7 && op.dst.empty()) fail("payload 操作缺少目标区段（分区 " + part.name + "）");
            uint64_t cap = extentsCapacity(op, manifest.blockSize);
            for (const auto& e : op.dst) {
                if (e.startBlock > MAX_PARTITION_BYTES / manifest.blockSize) fail("payload 区段偏移越界");
                uint64_t end = (e.startBlock + e.numBlocks) * manifest.blockSize;
                maxEnd = std::max(maxEnd, end);
            }
            if (op.type == 0) {
                if (op.dataLength > cap) fail("payload REPLACE 数据超出目标区段");
                totalWork += op.dataLength;
            } else if (op.type == 1 || op.type == 8) {
                uint64_t expected = op.hasDstLength ? op.dstLength : cap;
                if (expected > cap) fail("payload 压缩块大小超出目标区段");
                totalWork += expected;
            }
        }
        uint64_t size = part.hasNewInfo && part.newSize ? part.newSize : maxEnd;
        if (maxEnd > size) fail("payload 分区 " + part.name + " 数据超出声明大小");
        pl.dataBytes = size;
        layout.push_back(pl);
    }
    progressSetTotal(totalWork);
    uint64_t diskBytes = planDisk(layout);
    setStatus("创建 GPT 系统盘", 6);
    resizeFile(outFd, diskBytes);
    writeGpt(outFd, diskBytes, layout);

    const uint64_t dataStart = payload.base + dataBase;
    for (size_t idx = 0; idx < active.size(); ++idx) {
        const size_t i = active[idx];
        const Partition& part = *found[i];
        const PartLayout& pl = layout[idx];
        std::string stage = "解压 " + std::string(kNeeded[i].name) + " (" +
            std::to_string(idx + 1) + "/" + std::to_string(active.size()) + ")";
        setStatus(stage, -1);
        for (const auto& op : part.ops) {
            checkCancel();
            if (op.type == 6 || op.type == 7) continue;  // zeros are already holes
            uint64_t cap = extentsCapacity(op, manifest.blockSize);
            uint64_t expected = (op.type == 0) ? op.dataLength
                                               : (op.hasDstLength ? op.dstLength : cap);
            if (expected > cap) fail("payload 数据超出目标区段");
            if (pl.start + cap > diskBytes) fail("分区写入超出磁盘范围");
            ExtentSink sink{outFd, pl.start, op.dst, manifest.blockSize, expected};
            uint64_t srcOff = dataStart + op.dataOffset;
            if (op.type == 0) {
                streamCopy(payload.fd, srcOff, op.dataLength, sink, stage);
            } else if (op.type == 1) {
                decodeBz2(payload.fd, srcOff, op.dataLength, expected, sink, stage);
            } else if (op.type == 8) {
                decodeXz(payload.fd, srcOff, op.dataLength, expected, sink, stage);
            }
            if (sink.written != expected) fail("分区 " + part.name + " 写入长度与预期不符");
        }
        // Zero-fill any tail between the last operation and the partition size
        // is unnecessary: the output file was freshly extended.
    }
    setStatus("写入 GPT 校验", 94);
    writeGpt(outFd, diskBytes, layout);
    syncFd(outFd);
}

// ---------------------------------------------------------------- image ZIP mode

constexpr uint32_t SPARSE_MAGIC = 0xED26FF3A;

struct SparseInfo {
    bool sparse = false;
    uint64_t expandedSize = 0;
};

SparseInfo entrySparseInfo(int fd, const ZipEntry& entry) {
    if (entry.method != 0 && entry.method != 8) fail("ZIP 使用了不支持的压缩方式（仅支持 stored/deflate）");
    ZipStream stream(fd, entry);
    uint8_t head[28];
    size_t got = 0;
    while (got < sizeof(head)) {
        size_t n = stream.read(head + got, sizeof(head) - got);
        if (n == 0) break;
        got += n;
    }
    SparseInfo info;
    if (got >= 4 && le32(head) == SPARSE_MAGIC) {
        if (got < 28) fail("Android sparse 镜像头不完整");
        uint16_t major = le16(head + 4);
        uint16_t fileHdrSz = le16(head + 8);
        uint16_t chunkHdrSz = le16(head + 10);
        uint32_t blkSz = le32(head + 12);
        uint32_t totalBlks = le32(head + 16);
        if (major != 1 || fileHdrSz < 28 || chunkHdrSz < 12 || blkSz == 0 || blkSz % 4 || blkSz > (1u << 20)) {
            fail("Android sparse 镜像头无效");
        }
        info.sparse = true;
        info.expandedSize = (uint64_t)totalBlks * blkSz;
    } else {
        info.sparse = false;
        info.expandedSize = entry.uncompSize;
    }
    if (info.expandedSize == 0 || info.expandedSize > MAX_PARTITION_BYTES) fail("分区镜像大小无效: " + entry.name);
    return info;
}

void writeZeros(int fd, uint64_t offset, uint64_t len) {
    static const std::vector<uint8_t> zeros(IO_CHUNK, 0);
    while (len) {
        size_t chunk = (size_t)std::min<uint64_t>(len, zeros.size());
        writeAt(fd, offset, zeros.data(), chunk);
        offset += chunk;
        len -= chunk;
    }
}

void expandEntryToDisk(int srcFd, int dstFd, const ZipEntry& entry, const SparseInfo& info,
                       uint64_t destination, uint64_t destCapacity, const std::string& stage) {
    ZipStream stream(srcFd, entry);
    if (!info.sparse) {
        std::vector<uint8_t> buf(IO_CHUNK);
        uint64_t written = 0;
        while (true) {
            checkCancel();
            size_t n = stream.read(buf.data(), buf.size());
            if (!n) break;
            if (written + n > destCapacity) fail("分区镜像大于分配的分区空间: " + entry.baseName());
            writeAt(dstFd, destination + written, buf.data(), n);
            written += n;
            progressAdd(n, stage);
        }
        if (written != info.expandedSize) fail("分区镜像大小与 ZIP 声明不符: " + entry.baseName());
        return;
    }
    uint8_t header[28];
    size_t got = 0;
    while (got < sizeof(header)) {
        size_t n = stream.read(header + got, sizeof(header) - got);
        if (!n) fail("Android sparse 镜像头不完整");
        got += n;
    }
    uint16_t fileHdrSz = le16(header + 8);
    uint16_t chunkHdrSz = le16(header + 10);
    uint32_t blkSz = le32(header + 12);
    uint32_t totalBlks = le32(header + 16);
    uint32_t totalChunks = le32(header + 20);
    if (fileHdrSz > sizeof(header)) {
        std::vector<uint8_t> skip(fileHdrSz - sizeof(header));
        size_t need = skip.size(), pos = 0;
        while (pos < need) {
            size_t n = stream.read(skip.data() + pos, need - pos);
            if (!n) fail("Android sparse 镜像头不完整");
            pos += n;
        }
    }
    if (totalBlks != info.expandedSize / blkSz) fail("Android sparse 镜像头不一致");
    uint64_t outBlock = 0;
    std::vector<uint8_t> data(IO_CHUNK);
    for (uint32_t c = 0; c < totalChunks; ++c) {
        checkCancel();
        uint8_t ch[12];
        size_t pos = 0;
        while (pos < sizeof(ch)) {
            size_t n = stream.read(ch + pos, sizeof(ch) - pos);
            if (!n) fail("Android sparse 数据块不完整");
            pos += n;
        }
        uint16_t type = le16(ch);
        uint32_t chunkBlocks = le32(ch + 4);
        uint32_t totalSize = le32(ch + 8);
        if (chunkBlocks == 0 && type != 0xCAC4) fail("Android sparse 数据块大小无效");
        if (outBlock + chunkBlocks > totalBlks) fail("Android sparse 数据块超出镜像范围");
        uint64_t outOffset = destination + outBlock * blkSz;
        uint64_t chunkBytes = (uint64_t)chunkBlocks * blkSz;
        if (type == 0xCAC1) {  // RAW
            if (totalSize != chunkBytes) fail("Android sparse RAW 块大小无效");
            uint64_t left = chunkBytes;
            while (left) {
                size_t want = (size_t)std::min<uint64_t>(left, data.size());
                size_t n = stream.read(data.data(), want);
                if (n != want) fail("Android sparse RAW 数据不完整");
                writeAt(dstFd, outOffset, data.data(), n);
                outOffset += n;
                left -= n;
                progressAdd(n, stage);
            }
            outBlock += chunkBlocks;
        } else if (type == 0xCAC2) {  // FILL
            if (totalSize != 4) fail("Android sparse FILL 块大小无效");
            uint8_t pattern[4];
            size_t p = 0;
            while (p < 4) {
                size_t n = stream.read(pattern + p, 4 - p);
                if (!n) fail("Android sparse FILL 数据不完整");
                p += n;
            }
            uint64_t left = chunkBytes;
            while (left) {
                size_t chunk = (size_t)std::min<uint64_t>(left, data.size());
                chunk -= chunk % 4;
                for (size_t i = 0; i < chunk; i += 4) std::memcpy(data.data() + i, pattern, 4);
                writeAt(dstFd, outOffset, data.data(), chunk);
                outOffset += chunk;
                left -= chunk;
                progressAdd(chunk, stage);
            }
            outBlock += chunkBlocks;
        } else if (type == 0xCAC3) {  // DON'T CARE
            if (totalSize != 0) fail("Android sparse DONTCARE 块大小无效");
            writeZeros(dstFd, outOffset, chunkBytes);
            progressAdd(chunkBytes, stage);
            outBlock += chunkBlocks;
        } else if (type == 0xCAC4) {  // CRC32
            if (totalSize != 4 || chunkBlocks != 0) fail("Android sparse CRC 块无效");
            uint8_t crc[4];
            size_t p = 0;
            while (p < 4) {
                size_t n = stream.read(crc + p, 4 - p);
                if (!n) fail("Android sparse CRC 数据不完整");
                p += n;
            }
        } else {
            fail("Android sparse 数据块类型不受支持");
        }
        if (chunkHdrSz > 12) {
            std::vector<uint8_t> skip(chunkHdrSz - 12);
            size_t need = skip.size(), p = 0;
            while (p < need) {
                size_t n = stream.read(skip.data() + p, need - p);
                if (!n) fail("Android sparse 数据块头不完整");
                p += n;
            }
        }
    }
    if (outBlock != totalBlks) fail("Android sparse 镜像块数不符");
}

void importImageZip(int fd, const std::vector<ZipEntry>& entries, int outFd) {
    setStatus("分析 ROM ZIP 分区", 4);
    std::vector<const ZipEntry*> images(kNeededCount, nullptr);
    for (size_t i = 0; i < kNeededCount; ++i) {
        std::string want = std::string(kNeeded[i].name) + ".img";
        for (const auto& e : entries) {
            if (e.baseName() == want && !e.isDirectory()) {
                if (images[i]) fail("ZIP 包含重复分区镜像: " + want);
                images[i] = &e;
            }
        }
    }
    std::string missing;
    for (size_t i = 0; i < kRequiredCount; ++i) {
        if (!images[i]) {
            if (!missing.empty()) missing += "、";
            missing += std::string(kNeeded[i].name) + ".img";
        }
    }
    if (!missing.empty()) {
        fail("ZIP 中未找到 payload.bin，且缺少分区镜像：" + missing +
             "；AndVM 需要包含 " + partitionList() + " 五个分区的完整 ROM 包（不支持 Recovery update-binary 脚本包）");
    }
    std::vector<size_t> active;
    active.reserve(kNeededCount);
    for (size_t i = 0; i < kNeededCount; ++i) {
        if (images[i]) active.push_back(i);
    }
    std::vector<PartLayout> layout;
    std::vector<SparseInfo> info;
    layout.reserve(active.size());
    info.reserve(active.size());
    uint64_t totalWork = 0;
    for (size_t idx = 0; idx < active.size(); ++idx) {
        const size_t i = active[idx];
        SparseInfo si = entrySparseInfo(fd, *images[i]);
        PartLayout pl;
        pl.name = kNeeded[i].name;
        pl.uniqueGuid = kNeeded[i].uniqueGuid;
        pl.dataBytes = si.expandedSize;
        info.push_back(si);
        layout.push_back(pl);
        totalWork += si.expandedSize;
    }
    progressSetTotal(totalWork);
    uint64_t diskBytes = planDisk(layout);
    resizeFile(outFd, diskBytes);
    writeGpt(outFd, diskBytes, layout);
    for (size_t idx = 0; idx < active.size(); ++idx) {
        const size_t i = active[idx];
        std::string stage = "写入 " + std::string(kNeeded[i].name) + " (" +
            std::to_string(idx + 1) + "/" + std::to_string(active.size()) + ")";
        setStatus(stage, -1);
        expandEntryToDisk(fd, outFd, *images[i], info[idx], layout[idx].start, layout[idx].size, stage);
    }
    setStatus("写入 GPT 校验", 94);
    syncFd(outFd);
}

// ---------------------------------------------------------------- entry point

void performImport(int sourceFd, int outputFd) {
    uint64_t fileSize = fdSize(sourceFd);
    if (fileSize < 1024) fail("所选文件过小，不是有效的 ROM 包");
    uint8_t magic[4];
    preadAll(sourceFd, magic, sizeof(magic), 0);
    if (le32(magic) == 0x04034b50u || le32(magic) == 0x06054b50u) {
        setStatus("读取 ROM ZIP 目录", 2);
        std::vector<ZipEntry> entries = openZip(sourceFd, fileSize);
        const ZipEntry* payload = nullptr;
        for (const auto& e : entries) {
            if (!e.isDirectory() && e.baseName() == "payload.bin") {
                if (payload) fail("OTA ZIP 包含多个 payload.bin");
                payload = &e;
            }
        }
        if (payload) {
            if (payload->method != 0) fail("OTA ZIP 中的 payload.bin 不是未压缩存放，暂不支持（请使用官方 OTA 卡刷包）");
            PayloadSource src{sourceFd, payload->dataOffset, payload->compSize};
            importPayload(src, outputFd);
        } else {
            importImageZip(sourceFd, entries, outputFd);
        }
    } else if (std::memcmp(magic, "CrAU", 4) == 0) {
        PayloadSource src{sourceFd, 0, fileSize};
        importPayload(src, outputFd);
    } else {
        fail("不支持的文件格式：请选择 OTA 卡刷包（.zip）、payload.bin，或分区镜像 ZIP（含 system.img 等）");
    }
}

// ---------------------------------------------------------------- XZ single file

void performXzDecompress(int sourceFd, int outputFd) {
    uint64_t size = fdSize(sourceFd);
    if (size < 12) fail("XZ 文件过小");
    ensureXzInit();
    xz_dec* dec = xz_dec_init(XZ_DYNALLOC, 64u << 20);
    if (!dec) fail("内存不足，无法初始化解压器");
    struct Guard {
        xz_dec* s;
        ~Guard() { xz_dec_end(s); }
    } guard{dec};
    std::vector<uint8_t> in(IN_CHUNK), out(IO_CHUNK);
    uint64_t srcRead = 0, written = 0;
    size_t inFill = 0, inPos = 0;
    bool ended = false;
    while (!ended) {
        checkCancel();
        if (inPos == inFill && srcRead < size) {
            size_t want = (size_t)std::min<uint64_t>(IN_CHUNK, size - srcRead);
            preadAll(sourceFd, in.data(), want, srcRead);
            srcRead += want;
            inFill = want;
            inPos = 0;
        }
        xz_buf b{};
        b.in = in.data();
        b.in_pos = inPos;
        b.in_size = inFill;
        b.out = out.data();
        b.out_pos = 0;
        b.out_size = IO_CHUNK;
        enum xz_ret ret = xz_dec_run(dec, &b);
        inPos = b.in_pos;
        if (b.out_pos) {
            writeAt(outputFd, written, out.data(), b.out_pos);
            written += b.out_pos;
            progressAdd(b.out_pos, "解压 XZ 镜像");
        }
        if (ret == XZ_STREAM_END) break;
        if (ret != XZ_OK && ret != XZ_BUF_ERROR) fail("XZ 解压失败（数据损坏）");
        if (b.out_pos == 0 && inPos == inFill && srcRead >= size) fail("XZ 数据不完整");
    }
    syncFd(outputFd);
}

}  // namespace

// ---------------------------------------------------------------- public API

bool startImport(int sourceFd, int outputFd, std::string& error) {
    Job& j = job();
    {
        std::lock_guard<std::mutex> lock(j.mutex);
        if (j.running) {
            error = "已有 ROM 导入任务正在进行";
            return false;
        }
    }
    if (j.hasWorker && j.worker.joinable()) j.worker.join();
    {
        std::lock_guard<std::mutex> lock(j.mutex);
        j.running = true;
        j.done = false;
        j.ok = false;
        j.cancelled = false;
        j.percent = 0;
        j.stage = "准备导入 ROM 包";
        j.message.clear();
    }
    j.cancel.store(false);
    j.workDone.store(0);
    j.workTotal.store(1);
    j.hasWorker = true;
    j.worker = std::thread([sourceFd, outputFd]() {
        Job& jj = job();
        bool ok = true;
        std::string message;
        try {
            performImport(sourceFd, outputFd);
            message = "ROM 包导入完成";
        } catch (const std::exception& ex) {
            ok = false;
            message = ex.what();
        }
        std::lock_guard<std::mutex> lock(jj.mutex);
        jj.running = false;
        jj.done = true;
        jj.ok = ok;
        jj.cancelled = jj.cancel.load() || (!ok && message == "已取消导入");
        jj.stage = ok ? "完成" : (jj.cancelled ? "已取消" : "失败");
        jj.message = message;
        jj.percent = ok ? 100 : jj.percent;
    });
    return true;
}

bool importSync(int sourceFd, int outputFd, std::string& error) {
    Job& j = job();
    try {
        j.cancel.store(false);
        j.workDone.store(0);
        j.workTotal.store(1);
        performImport(sourceFd, outputFd);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

RomImportStatus status() {
    Job& j = job();
    std::lock_guard<std::mutex> lock(j.mutex);
    RomImportStatus s;
    s.running = j.running;
    s.done = j.done;
    s.ok = j.ok;
    s.cancelled = j.cancelled;
    s.percent = j.percent;
    s.stage = j.stage;
    s.message = j.message;
    return s;
}

void cancelImport() {
    job().cancel.store(true);
}

bool decompressXzFd(int sourceFd, int outputFd, std::string& error) {
    try {
        performXzDecompress(sourceFd, outputFd);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

}  // namespace andvm
