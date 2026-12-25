// SPDX-License-Identifier: GPL-2.0-or-later
// Kernarium's UMLAOT16 entry-table layout and ENTER ABI, pinned with the rewriter.
#include "page_entry.hpp"
#include "hash.hpp"
#include "aot_metrics.h"
#include <algorithm>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#include <atomic>
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
#include <cstdlib>
#include <cstdio>
#endif
#include <cerrno>
#include <unistd.h>
#include <sys/stat.h>
namespace harmosail::aot {
struct Page { Hash digest; uint32_t blob, record, index, classes; };
#include "aot-pages.inc"
extern "C" const uint8_t harmosail_aot_blob[];
extern "C" const uint8_t harmosail_step_classes[];
namespace {
std::atomic_bool enabled{};
thread_local unsigned long entered{};
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
thread_local unsigned long cross_hits{}, stalled_steps{}, resolved_targets{};
#endif
template<typename T> T field(size_t offset) {
    T value;
    std::memcpy(&value, harmosail_aot_blob + offset, sizeof(value));
    return value;
}
struct Verdict { uint64_t stamp{}; const Page *match{}; };
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
constexpr unsigned verdict_capacity = 16384;
static const unsigned verdict_slots = std::getenv("HARMOSAIL_LARGE_VERDICTS") ? verdict_capacity : 512;
static const bool count_hashes = std::getenv("HARMOSAIL_PHASE_PROFILE") != nullptr;
static std::atomic<uint64_t> hashes{};
#else
constexpr unsigned verdict_slots = 512, verdict_capacity = verdict_slots;
#endif
const Page *identify(const uint32_t *bytes, uint64_t stamp) {
    thread_local std::array<Verdict, verdict_capacity> cache{};
    auto &entry = cache[stamp & (verdict_slots - 1)];
    if (entry.stamp == stamp) return entry.match;
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
    if (count_hashes) hashes.fetch_add(1, std::memory_order_relaxed);
#endif
    Hash digest;
    Sha256 hash;
    if (!hash.update(bytes, 4096) || !hash.finish(digest)) return nullptr;
    auto *found = std::lower_bound(std::begin(pages), std::end(pages), digest,
        [](const Page &p, const Hash &value) { return p.digest < value; });
    entry = {stamp, found != std::end(pages) && found->digest == digest ? found : nullptr};
    return entry.match;
}
// Bind page-state bytes to one mapped ELF instance in one uninterrupted
// guest execution batch. An entry in another mm or after a syscall starts
// fresh. Clearing only visited indices avoids a full bitmap write per entry.
struct Instance {
    uint64_t low{}, high{}, bias{};
    const uint8_t *pages{};
};
static_assert(offsetof(Instance, bias) == 16 && offsetof(Instance, pages) == 24);

struct Binding {
    std::array<uint8_t, 8192> verified{};
    std::array<uint16_t, 8192> touched{};
    Instance instance{};
    unsigned count{}, record{};
    uint64_t serial{};
    void clear() {
        while (count) verified[touched[--count]] = 0;
        ++serial;
    }
};
struct BoundPage {
    uint64_t base{}, serial{};
    Binding *binding{};
    const Page *match{};
};
struct Dispatcher {
    std::array<Binding, 4> instances{};
    std::array<BoundPage, 256> targets{};
    unsigned next{};
    Binding *admit(const Page &p, uint64_t base, uint64_t bias, unsigned words, bool may_evict = true) {
        const auto record = p.blob + p.record;
        auto it = std::find_if(instances.begin(), instances.end(), [&](const Binding &b) {
            return b.count && b.record == record && b.instance.bias == bias;
        });
        const bool initialize = it == instances.end();
        if (initialize) {
            if (may_evict) it = instances.begin() + next++ % instances.size();
            else it = std::find_if(instances.begin(), instances.end(), [](const Binding &b) { return !b.count; });
            // Before ENTER returns its frame can still name any live instance.
            if (it == instances.end()) return nullptr;
        }
        auto &b = *it;
        if (initialize) {
            b.clear();
            b.record = record;
            auto low = base - uint64_t(p.index) * 4096;
            b.instance = {low, low + uint64_t(words) * 4, bias, b.verified.data()};
        }
        if (!b.verified[p.index]) {
            b.verified[p.index] = 1;
            b.touched[b.count++] = p.index;
        }
        targets[(base >> 12) % targets.size()] = {base, b.serial, &b, &p};
        return &b;
    }
    const BoundPage *known(uint64_t pc) const {
        const auto &p = targets[(pc >> 12) % targets.size()];
        if (!p.binding || p.serial != p.binding->serial || p.base != (pc & ~uint64_t(4095))) return nullptr;
        return &p;
    }
};
thread_local Dispatcher dispatcher;
struct ShortEntry { uint64_t pc{}, stamp{}; uint8_t streak{}, skipped{}; };
thread_local std::array<ShortEntry, 4096> short_entries{};
const uint8_t *decode_native_entry(const Page &p, uint64_t pc) {
    const auto record = p.blob + p.record;
    const auto table = p.blob + field<uint32_t>(record + 168);
    const auto words = field<uint32_t>(record + 172);
    const auto word = uint64_t(p.index) * 1024 + (pc & 4095) / 4;
    if (word >= words) return nullptr;
    const auto relative = field<uint16_t>(table + word * 2);
    if (!relative) return nullptr;
    auto anchors = table + ((2 * words + 4095) & ~4095U);
    return harmosail_aot_blob + int64_t(anchors) + field<int32_t>(anchors + p.index * 4) + 4 * relative;
}
const uint8_t *native_entry(const Page &p, uint64_t pc) {
#ifdef HARMOSAIL_AOT_ENTRY_CACHE
    // Only cache a table lookup in the immutable signed blob. The caller
    // must still identify the current code page or check its live binding.
    struct Entry { const Page *page{}; unsigned offset{}; const uint8_t *entry{}; };
    static thread_local std::array<Entry, 512> entries{};
    const unsigned offset = pc & 4095;
    auto &slot = entries[((pc >> 2) ^ (pc >> 12)) % entries.size()];
    if (slot.page != &p || slot.offset != offset)
        slot = {&p, offset, decode_native_entry(p, pc)};
    return slot.entry;
#else
    return decode_native_entry(p, pc);
#endif
}
#ifdef HARMOSAIL_AOT_PAGE_HINTS
// A hint stores no host pointer or authorization. A recurring destination
// can become verified only within the current uninterrupted execution batch.
struct WindowHint {
    uint64_t stamp;
    uint16_t word, page;
    bool repeated;
};
thread_local std::array<WindowHint, 512> window_hints{};
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
thread_local unsigned long hinted_bindings{};
#endif
WindowHint &window_hint(uint64_t pc, uint64_t stamp) {
    return window_hints[((pc >> 2) ^ stamp ^ (pc >> 14)) % window_hints.size()];
}
void prepare_hint(WindowHint &hint, uint64_t stamp, uint64_t pc, Binding &binding,
                  unsigned words, const Resolver &resolver) {
    if (!hint.repeated || hint.stamp != stamp || hint.word != ((pc & 4095) >> 2) ||
        binding.verified[hint.page]) return;
    const uint64_t base = binding.instance.low + uint64_t(hint.page) * 4096;
    if (base >= binding.instance.high) return;
    const auto mapping = resolver.fetch(resolver.context, base);
    const Page *found = mapping.stamp && mapping.words ? identify(mapping.words, mapping.stamp) : nullptr;
    if (!found || found->index != hint.page || found->blob + found->record != binding.record) {
        hint.repeated = false;
        return;
    }
    dispatcher.admit(*found, base, binding.instance.bias, words, false);
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
    ++hinted_bindings;
#endif
}
void remember_destination(WindowHint &hint, const Binding &binding, uint64_t stamp,
                          uint64_t initial, uint64_t destination) {
    if ((destination & 3) || (initial >> 12) == (destination >> 12) ||
        destination < binding.instance.low || destination >= binding.instance.high) return;
    const uint64_t index = (destination - binding.instance.low) >> 12;
    if (index >= binding.verified.size() || binding.verified[index]) return;
    const auto page = static_cast<uint16_t>(index);
    const auto word = static_cast<uint16_t>((initial & 4095) >> 2);
    const bool repeated = hint.stamp == stamp && hint.word == word && hint.page == page;
    hint = {stamp, word, page, repeated};
}
#endif
struct Target { const uint8_t *native; const Instance *instance; };
Target lookup(const void *, uint64_t pc) noexcept {
    if (pc & 3) return {};
    const auto *p = dispatcher.known(pc);
    if (!p) return {};
    const auto *entry = native_entry(*p->match, pc);
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
    if (entry) ++cross_hits;
#endif
    return {entry, &p->binding->instance};
}
// Kernarium refill thunk ABI. A refused translation leaves the original
// instruction at STEP so the ordinary engine reports the Linux fault.
uint64_t refill(void *opaque, uint64_t end, uint64_t code) noexcept {
    using namespace uml::memory;
    auto &tlb = *static_cast<Tlb *>(opaque);
    const auto bytes = code >> 8;
    if (!bytes || bytes > 4096 || (end & 4095) < bytes - 1) return 0;
    const auto address = end - (bytes - 1);
    const auto page = address >> 12;
    const auto access = (code & 255) == 1 ? Access::write : Access::read;
    if (!tlb.translate(address, access)) return 0;
    const auto &entry = tlb.entries[page & (tlb_entry_count - 1)];
    return (access == Access::write ? entry.write_page : entry.read_page) == page;
}
struct Cross { decltype(&refill) refill_page; decltype(&lookup) find; void *mops; uint64_t hwcap; };
static_assert(offsetof(Cross, hwcap) == 24);
// XLIB passes the address of this very callback table as its first argument.
struct ResolvingCross {
    Cross abi;
#if HARMOSAIL_BIND_DIRECT_PAGES
    const uint8_t *(*direct)(const void *, uint64_t, const uint8_t *) noexcept;
#endif
    const Resolver *resolver;
};
#if HARMOSAIL_BIND_DIRECT_PAGES
static_assert(offsetof(ResolvingCross, direct) == 32);
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
thread_local unsigned long direct_hits{};
#endif
#ifdef HARMOSAIL_DIRECT_GATE_COUNTS
std::atomic<uint64_t> gate_attempts{}, gate_hits{};
#endif
const uint8_t *bind_direct(const void *table, uint64_t pc, const uint8_t *verified) noexcept {
#ifdef HARMOSAIL_DIRECT_GATE_COUNTS
    gate_attempts.fetch_add(1, std::memory_order_relaxed);
#endif
    const auto &r = *static_cast<const ResolvingCross *>(table)->resolver;
    for (auto &b : dispatcher.instances) {
        if (!b.count || b.instance.pages != verified) continue;
        if ((pc & 3) || pc < b.instance.low || pc >= b.instance.high) return nullptr;
        const auto base = pc & ~uint64_t(4095);
        const auto mapping = r.fetch(r.context, base);
        if (!mapping.stamp || !mapping.words) return nullptr;
        const auto *p = identify(mapping.words, mapping.stamp);
        if (!p || p->blob + p->record != b.record ||
            p->index != (base - b.instance.low) / 4096) return nullptr;
        const auto *entry = native_entry(*p, pc);
        if (!entry) return nullptr;
        if (dispatcher.admit(*p, base, b.instance.bias, field<uint32_t>(b.record + 172), false) != &b) return nullptr;
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
        ++direct_hits;
#endif
#ifdef HARMOSAIL_DIRECT_GATE_COUNTS
        gate_hits.fetch_add(1, std::memory_order_relaxed);
#endif
        return entry;
    }
    return nullptr;
}
#endif
static_assert(offsetof(ResolvingCross, abi) == 0);
Target resolve_target(const void *table, uint64_t pc) noexcept {
    if ((pc & 3) || dispatcher.known(pc)) return lookup(table, pc);
    auto &r = *static_cast<const ResolvingCross *>(table)->resolver;
    const auto base = pc & ~uint64_t(4095);
    const auto mapping = r.fetch(r.context, base);
    if (!mapping.stamp || !mapping.words) return {};
    const auto *p = identify(mapping.words, mapping.stamp);
    if (!p) return {};
    const auto record = p->blob + p->record;
    if (field<uint32_t>(record + 180) > dispatcher.instances[0].verified.size()) return {};
    const auto *entry = native_entry(*p, pc);
    if (!entry) return {};
    const auto original = field<uint64_t>(record + 152) + uint64_t(p->index) * 4096;
    auto *binding = dispatcher.admit(*p, base, base - original, field<uint32_t>(record + 172), false);
    if (!binding) return {};
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
    ++resolved_targets;
    ++cross_hits;
#endif
    return {entry, &binding->instance};
}
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
const bool resolve_cold_targets = std::getenv("HARMOSAIL_RESOLVE_TARGETS") != nullptr;
#else
constexpr bool resolve_cold_targets = false;
#endif
static_assert(HWCAP_AES == (1UL << 3) && HWCAP_PMULL == (1UL << 4) &&
              HWCAP_SHA1 == (1UL << 5) && HWCAP_SHA2 == (1UL << 6) &&
              HWCAP_CRC32 == (1UL << 7) && HWCAP_ATOMICS == (1UL << 8) && HWCAP_SHA512 == (1UL << 21));
struct Result { uint64_t reason, charged; };
}
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_bench_page_hashes() {
    return hashes.load(std::memory_order_relaxed);
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_resolve_targets() {
    return resolve_cold_targets;
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_cxx_runtime() {
#ifdef HARMOSAIL_AOT_CXX_RUNTIME
    return HARMOSAIL_AOT_CXX_RUNTIME;
#else
    return 0;
#endif
}
#ifdef HARMOSAIL_CXX_COUNTERS
static std::atomic<uint64_t> cxx_entries{};
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_bench_cxx_entries() {
    return cxx_entries.load(std::memory_order_relaxed);
}
#endif
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_sha512() {
#ifdef HARMOSAIL_AOT_SHA512
    return HARMOSAIL_AOT_SHA512;
#else
    return 0;
#endif
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_feature_absent_hints() {
#ifdef HARMOSAIL_AOT_FEATURE_ABSENT_HINTS
    return HARMOSAIL_AOT_FEATURE_ABSENT_HINTS;
#else
    return 0;
#endif
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_window_kib() {
#ifdef HARMOSAIL_AOT_WINDOW_KIB
    return HARMOSAIL_AOT_WINDOW_KIB;
#else
    return 256;
#endif
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_verdict_slots() {
    return verdict_slots;
}
#endif
#if defined(HARMOSAIL_AOT_PAGE_HINTS) && defined(HARMOSAIL_AOT_TEST_COUNTERS)
extern "C" __attribute__((visibility("default"))) unsigned long harmosail_test_hinted_bindings() {
    return hinted_bindings;
}
#endif
#if HARMOSAIL_BIND_DIRECT_PAGES && defined(HARMOSAIL_AOT_TEST_COUNTERS)
extern "C" __attribute__((visibility("default"))) unsigned long harmosail_test_direct_bindings() { return direct_hits; }
#endif
#if HARMOSAIL_BIND_DIRECT_PAGES && defined(HARMOSAIL_DIRECT_GATE_COUNTS)
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_bench_direct_gate(unsigned hits) {
    return (hits ? gate_hits : gate_attempts).load(std::memory_order_relaxed);
}
#endif
void begin_batch() {
    for (auto &binding : dispatcher.instances) binding.clear();
}
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
extern "C" __attribute__((visibility("default"))) unsigned long harmosail_aot_test_resolved_targets() { return resolved_targets; }
extern "C" __attribute__((visibility("default"))) unsigned long harmosail_aot_test_cross_hits() { return cross_hits; }
extern "C" __attribute__((visibility("default"))) unsigned long harmosail_aot_test_stalled_steps() { return stalled_steps; }
#endif
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
static const bool short_step_backoff = std::getenv("HARMOSAIL_SHORT_STEP_BACKOFF") != nullptr;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_short_step_backoff() {
    return short_step_backoff;
}
static const bool skip_static_steps = std::getenv("HARMOSAIL_SKIP_STATIC_STEP") != nullptr;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_skip_static_step() {
    return skip_static_steps;
}
#else
constexpr bool skip_static_steps = false;
#ifdef HARMOSAIL_SIGNED_SHORT_STEP_BACKOFF
constexpr bool short_step_backoff = true;
#else
constexpr bool short_step_backoff = false;
#endif
#endif
#ifdef HARMOSAIL_STATIC_STEP_COUNTERS
static std::atomic<uint64_t> bypasses{};
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_bench_step_bypasses() {
    return bypasses.load(std::memory_order_relaxed);
}
#endif
#ifdef HARMOSAIL_DECODE_PAGE_SAMPLES
extern "C" __attribute__((visibility("default"))) void harmosail_bench_decoder_page(
    const unsigned char *bytes, uint64_t pc, uint64_t stamp, unsigned budget, int guard) {
    const char *status = "unproven";
    if (stamp) {
        const auto *match = identify(reinterpret_cast<const uint32_t *>(bytes), stamp);
        const auto &shorty = short_entries[(pc >> 2) % short_entries.size()];
        if (!match) status = "unmatched";
        else if (!native_entry(*match, pc)) status = "no-entry";
        else if (guard) status = "guard";
        else if (harmosail_step_classes[match->classes + ((pc & 4095) / 4)] & 0x80) status = "static-step";
        else if (shorty.pc == pc && shorty.stamp == stamp && shorty.streak >= 2) status = "short-history";
        else status = "entry-available";
    }
    const char *slice = budget == 1 ? "single" : budget == 2048 ? "cold" : "other";
    Sha256 hash;
    Hash digest;
    if (!hash.update(bytes, 4096) || !hash.finish(digest)) return;
    constexpr char hex[] = "0123456789abcdef";
    char text[65]{};
    for (unsigned i = 0; i < digest.size(); ++i) {
        text[2*i] = hex[digest[i] >> 4]; text[2*i+1] = hex[digest[i] & 15];
    }
    std::fprintf(stderr, "\nHS_DECODE_PAGE %s %u %d %s %s\n", text, unsigned(pc & 4095), int(stamp != 0), slice, status);
}
#endif
#ifdef HARMOSAIL_REPROBE_CENSUS
struct SampledHandoff { uint64_t pc, stamp; };
static thread_local SampledHandoff pending_handoff{};
#endif
#ifdef HARMOSAIL_AOT_REPROBE
static const unsigned reprobe_interval = std::getenv("HARMOSAIL_REPROBE_128") ? 128 :
                                         std::getenv("HARMOSAIL_REPROBE_2048") ? 2048 : 0;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_reprobe_interval() {
    return reprobe_interval;
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_reprobe_interval() {
    return enabled.load(std::memory_order_acquire) ? reprobe_interval : 0;
}
extern "C" __attribute__((visibility("default"))) int harmosail_reprobe_entry(
    const uint32_t *bytes, uint64_t stamp, uint64_t pc) {
    const auto &shorty = short_entries[(pc >> 2) % short_entries.size()];
    if (shorty.pc == pc && shorty.stamp == stamp && shorty.streak >= 2) return 0;
    const auto *match = identify(bytes, stamp);
    if (!match || (harmosail_step_classes[match->classes + ((pc & 4095) / 4)] & 0x80) ||
        !native_entry(*match, pc)) return 0;
#ifdef HARMOSAIL_REPROBE_CENSUS
    static thread_local unsigned sequence;
    if (++sequence * 2654435761U < (1U << 25)) {
        pending_handoff = {pc, stamp};
        std::fprintf(stderr, "\nHS_REPROBE_ENTRY\n");
    } else pending_handoff = {};
#endif
    return 1;
}
#endif
bool selected() { return enabled.load(std::memory_order_acquire); }
bool run(uml::cpu::arm64::CpuState &cpu, uml::memory::Tlb &tlb, const uint32_t *bytes, uint64_t stamp,
         unsigned budget, unsigned &retired, ExitReason &reason, const Resolver &resolver) {
#ifdef HARMOSAIL_REPROBE_CENSUS
    // Pair only the next signed attempt on this carrier and exactly this
    // sampled PC / immutable page lifetime. No guest address leaves the job.
    const bool sampled_handoff = pending_handoff.stamp && pending_handoff.stamp == stamp && pending_handoff.pc == cpu.pc;
    pending_handoff = {};
#endif
    if (!stamp || !enabled.load(std::memory_order_acquire)) return false;
    if (!budget || (cpu.pc & 3) ||
        (cpu.effective_fpcr() & (uml::cpu::arm64::fpcr_afp_controls | 0x9f00U)) ||
        !cpu.tbi_enabled || (cpu.sp & 15) || cpu.exclusive_key || cpu.exclusive_size) {
        observe(hs_runtime_guard);
        return false;
    }
    const Page *match = identify(bytes, stamp);
    if (!match) {
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
        static const bool sample_missing = std::getenv("HARMOSAIL_SAMPLE_PUBLIC_TEXT") != nullptr;
        thread_local unsigned missing_sequence{};
        if (sample_missing && ++missing_sequence * 2654435761U < (1U << 25)) {
            Hash digest;
            Sha256 hash;
            if (hash.update(bytes, 4096) && hash.finish(digest)) {
                constexpr char hex[] = "0123456789abcdef";
                char text[65]{};
                for (unsigned i = 0; i < digest.size(); ++i) {
                    text[2*i] = hex[digest[i] >> 4];
                    text[2*i+1] = hex[digest[i] & 15];
                }
                std::fprintf(stderr, "\nHS_MISSING_TEXT %s\n", text);
            }
        }
#endif
        observe(hs_unmatched_page);
        return false;
    }
    if (skip_static_steps && (harmosail_step_classes[match->classes + ((cpu.pc & 4095) / 4)] & 0x80)) {
        // Start the existing block/decoder at precisely this guest PC.
        // Entry from inside a native run still commits its register state.
#ifdef HARMOSAIL_STATIC_STEP_COUNTERS
        bypasses.fetch_add(1, std::memory_order_relaxed);
#endif
        return false;
    }
    const unsigned image = match->blob;
    unsigned record = image + match->record;
    uint64_t original = field<uint64_t>(record + 152) + uint64_t(match->index) * 4096;
    uint64_t base = cpu.pc & ~uint64_t(4095);
    const auto words = field<uint32_t>(record + 172);
    if (field<uint32_t>(record + 180) > dispatcher.instances[0].verified.size()) return false;
    const auto *entry = native_entry(*match, cpu.pc);
    if (!entry) { observe(hs_no_entry); return false; }
    auto &shorty = short_entries[(cpu.pc >> 2) % short_entries.size()];
    if (shorty.pc != cpu.pc || shorty.stamp != stamp) shorty = {cpu.pc, stamp};
    if (shorty.streak >= 2 && ++shorty.skipped % 64 != 0) return false;
#ifdef HARMOSAIL_AOT_KNOWN_BINDING
    // known checks this batch's serial and mapped base. Require the exact
    // identified signed page and load bias before reusing the live binding.
    auto *known = dispatcher.known(cpu.pc);
    auto *binding = known && known->match == match && known->binding->instance.bias == base - original
        ? known->binding : dispatcher.admit(*match, base, base - original, words);
#else
    auto *binding = dispatcher.admit(*match, base, base - original, words);
#endif
#ifdef HARMOSAIL_AOT_PAGE_HINTS
    auto &hint = window_hint(cpu.pc, stamp);
    prepare_hint(hint, stamp, cpu.pc, *binding, words, resolver);
#endif
    static const unsigned long host_caps = getauxval(AT_HWCAP)
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
        & (std::getenv("HARMOSAIL_TEST_MASK_SHA512") ? ~HWCAP_SHA512 : ~0UL)
#endif
        ;
#if HARMOSAIL_BIND_DIRECT_PAGES
    const ResolvingCross resolving{{refill, resolve_cold_targets ? resolve_target : lookup, nullptr, host_caps},
                                  bind_direct, &resolver};
    const Cross *table = &resolving.abi;
#else
    static const Cross callbacks{refill, lookup, nullptr, host_caps};
    const ResolvingCross resolving{{refill, resolve_target, nullptr, callbacks.hwcap}, &resolver};
    const Cross *table = resolve_cold_targets ? &resolving.abi : &callbacks;
#endif
    using Entry = Result (*)(void *, void *, uint64_t, const void *, uint64_t, const Cross *, const uint8_t *);
    const auto enter = reinterpret_cast<Entry>(reinterpret_cast<uintptr_t>(harmosail_aot_blob) + image + field<uint32_t>(image + 24));
    cpu.access_fp_state();
    cpu.gadget_indirect_miss = nullptr;
    const auto original_pc = cpu.pc;
    const auto r = enter(&cpu, &tlb, base - original, entry, budget, table, binding->verified.data());
    reason = static_cast<ExitReason>(r.reason);
#ifdef HARMOSAIL_AOT_PAGE_HINTS
    if (reason == ExitReason::branch) remember_destination(hint, *binding, stamp, original_pc, cpu.pc);
#endif
#ifdef HARMOSAIL_BRANCH_CENSUS
    if (reason == ExitReason::branch) {
        static thread_local uint32_t sequence = 0x571bde45;
        sequence ^= sequence << 13;
        sequence ^= sequence >> 17;
        sequence ^= sequence << 5;
        if ((sequence & 255) == 0) {
            const auto *target = dispatcher.known(cpu.pc);
            const bool same_page = (cpu.pc >> 12) == (original_pc >> 12);
            const bool inside = cpu.pc >= binding->instance.low && cpu.pc < binding->instance.high;
            const char *range = same_page ? "entry-page" : inside ? "entry-window" : "other-window";
            const char *available = !target ? "not-bound" :
                !(cpu.pc & 3) && native_entry(*target->match, cpu.pc) ? "bound-entry" : "bound-no-entry";
            // Observe the current batch without walking or binding a target
            // page. A branch result can follow a store as well as a jump.
            std::fprintf(stderr, "\nHS_BRANCH_DEST %s %s\n", range, available);
        }
    }
#endif
#ifdef HARMOSAIL_REPROBE_CENSUS
    if (sampled_handoff) {
        const char *range = !r.charged ? "zero" : r.charged < 8 ? "1-7" :
                            r.charged < 32 ? "8-31" : r.charged < 128 ? "32-127" : "128+";
        std::fprintf(stderr, "\nHS_REPROBE_YIELD %s %u\n", range, unsigned(r.reason));
    }
#endif
    const bool step = reason == ExitReason::step;
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
    static const bool sample_exits = std::getenv("HARMOSAIL_SAMPLE_AOT_EXITS") != nullptr;
    if (sample_exits) {
        // Only the diagnostic guest enables sampling. Variable strides avoid
        // taking the same instruction on each trip around a short guest loop.
        static thread_local uint32_t random = 0x7f4a7c15;
        random ^= random << 13; random ^= random >> 17; random ^= random << 5;
        if ((random & 63) == 0) {
            // Only dereference the already validated current code page.
            if (step && (cpu.pc & ~uint64_t(4095)) == base && !(cpu.pc & 3)) {
                const unsigned slot = (cpu.pc & 4095) / 4;
                const auto word = bytes[slot];
                std::fprintf(stderr, "\nHS_AOT_EXIT %u %u %08x\n", unsigned(r.reason),
                             unsigned(r.charged), word);
                // Consecutive instructions are diagnostic context, not a proof
                // that they retire. Never read beyond the verified source page.
                if ((word & 0x3fff7c00U) == 0x085f7c00U && slot + 4 < 1024)
                    std::fprintf(stderr, "\nHS_EXCLUSIVE %08x %08x %08x %08x %08x\n", word,
                                 bytes[slot+1], bytes[slot+2], bytes[slot+3], bytes[slot+4]);
            } else {
                std::fprintf(stderr, "\nHS_AOT_EXIT %u %u -\n", unsigned(r.reason), unsigned(r.charged));
            }
        }
    }
#endif
    // Measure repeated STEP exits with the same PC and no budget charge.
    // A later visit can retry through the stamped-PC policy.
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
    static const bool backoff = std::getenv("HARMOSAIL_AOT_LEGACY_BACKOFF") == nullptr;
#elif defined(HARMOSAIL_AOT_TEST_COUNTERS)
    constexpr bool backoff = true;
#else
    constexpr bool backoff = false;
#endif
    const bool stalled = backoff && step && !r.charged && cpu.pc == original_pc;
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
    if (stalled) ++stalled_steps;
#endif
    // Some signed entries repeatedly pay ENTER/STEP for only a handful of
    // instructions. Use the existing stamped-PC retry cadence; the fallback
    // engine still executes from the exact architectural PC.
    const bool short_step = short_step_backoff && step && r.charged < 8;
    if ((!step && r.charged < 96) || stalled || short_step) {
        if (shorty.streak < 255) ++shorty.streak;
    } else {
        shorty.streak = 0;
    }
    if (cpu.pc != original_pc) {
        ++entered; observe(hs_native_progress);
#ifdef HARMOSAIL_CXX_COUNTERS
        if (image >= cxx_begin && image < cxx_end) cxx_entries.fetch_add(1, std::memory_order_relaxed);
#endif
    }
    if (profile) {
        const auto *exit_page = step ? dispatcher.known(cpu.pc) : nullptr;
        if (exit_page && !(cpu.pc & 3)) {
            const auto kind = harmosail_step_classes[exit_page->match->classes + ((cpu.pc & 4095) / 4)];
            observe(static_cast<hs_aot_event>(kind & 0x7f));
        } else {
            observe(r.reason == 1 ? hs_branch_exit : r.reason == 0 ? hs_budget_exit : hs_step_unknown);
        }
    }
    retired = static_cast<unsigned>(r.charged);
    return true;
}
extern "C" __attribute__((visibility("default"))) void harmosail_aot_bind_disk(int fd) {
    enabled.store(false, std::memory_order_release);
    struct stat st{};
    constexpr unsigned long required = HWCAP_FP | HWCAP_ASIMD;
    if ((getauxval(AT_HWCAP) & required) != required) return;
    if (fd < 0 || fstat(fd, &st) || st.st_size != system_bytes) return;
    Hash digest;
    Sha256 hash;
    std::array<uint8_t, 65536> buffer;
    for (off_t at = 0; at < st.st_size;) {
        ssize_t bytes = pread(fd, buffer.data(), buffer.size(), at);
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes <= 0 || !hash.update(buffer.data(), bytes)) return;
        at += bytes;
    }
    if (hash.finish(digest) && digest == system_hash)
        enabled.store(true, std::memory_order_release);
}
extern "C" __attribute__((visibility("default"))) unsigned long harmosail_aot_enters() {
    unsigned long result = entered;
    entered = 0;
    return result;
}
}
