// SPDX-License-Identifier: GPL-2.0-or-later
#include "cpu/arm64/gadgets/program.hpp"
#include "uml_darwin_bridge.h"
#include "block_abi.h"
#include "aot_metrics.h"
#ifdef HARMOSAIL_DEBIAN_AOT
#include "page_entry.hpp"
#endif
#include "uml_darwin_static_mmu.h"

#include <asm/hwcap.h>
#include <sys/auxv.h>
#include <time.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
#include <cstdlib>
#endif
#ifdef HARMOSAIL_BLOCK_PROFILE
#include <cstdio>
#endif
#include <forward_list>
#include <optional>
#include <memory>

extern "C" void harmosail_block_fp_entry();

namespace harmosail { thread_local hs_aot_counts *profile; }
extern "C" __attribute__((visibility("default"))) void harmosail_profile_batch(hs_aot_counts *counts) {
    harmosail::profile = counts;
}
namespace {
std::atomic_bool reuse_verified_blocks{true};
namespace gadget = uml::cpu::arm64::gadgets;
using uml::cpu::arm64::CpuState;
using uml::cpu::EngineEvent;
using uml::memory::Access;
using uml::memory::Tlb;
using Page = void *(*)(unsigned long, int);
constexpr unsigned page_size = 4096;
constexpr unsigned max_words = 32;

struct Published {
    uint64_t pc{}, epoch{};
    uintptr_t entry{};
    const uintptr_t *stream{};
};
struct DirectEdge {
    gadget::BlockLink link;
    Published *target{};
};
static_assert(offsetof(DirectEdge, target) == 32);
static_assert(offsetof(Published, epoch) == 8 && offsetof(Published, entry) == 16 &&
              offsetof(Published, stream) == 24);

// The signed indirect branch handler indexes this table using the same
// hash. It checks the full target PC and the current execution epoch.
constexpr unsigned block_slots = 1U << 16;
static_assert(sizeof(Published) == 32);
size_t block_index(uint64_t pc) {
    return ((pc >> 2) ^ (pc >> 18) ^ (pc >> 34)) & (block_slots - 1);
}

struct Block {
    uint64_t immutable_stamp{};
    std::forward_list<DirectEdge> exits;
    std::optional<gadget::Program> program;
    std::array<uint32_t, max_words> source{};
    unsigned checked{};
    bool split_stores{};
    uint64_t pc{};
};

bool valid_source(const Block &block, const uint32_t *source, uint64_t stamp) {
    if (stamp && block.immutable_stamp == stamp) {
        harmosail::observe(hs_cache_reuse);
        return true;
    }
    harmosail::observe(hs_cache_recheck);
    const bool valid = !std::memcmp(source, block.source.data(), block.checked * sizeof(*source));
    if (!valid) harmosail::observe(hs_cache_mismatch);
    return valid;
}

struct CodePages {
    // The kernel waits for EL0 readers before recycling a revoked mapping.
    // Cache the page walk and immutable verdict for exactly that reader batch.
    struct Entry { uint64_t page{}, epoch{}, stamp{}; const uint32_t *host{}; };
    std::array<Entry, 256> entries{};
    uint64_t epoch{};
    void begin() {
        if (++epoch == 0) { entries.fill({}); ++epoch; }
    }
    const Entry &fetch(uint64_t page, Page walk, unsigned long generation,
                       uint64_t (*stamp_page)(unsigned long, unsigned long, const void *)) {
        auto &entry = entries[((page >> 12) ^ (page >> 20)) & (entries.size() - 1)];
        if (entry.epoch != epoch || entry.page != page) {
            auto *host = static_cast<const uint32_t *>(walk(page, 2));
            entry = {page, epoch, host && stamp_page ? stamp_page(generation, page, host) : 0, host};
        }
        return entry;
    }
};

/* Only guest offsets survive a kernel return. In a new execution batch a
 * protected page can republish several resident blocks after a live byte
 * comparison for each one. This avoids leaving the signed chain at every
 * first visit to a familiar target, including indirect branches. */
struct PageHistory {
    uint64_t base{UINT64_MAX}, batch{};
    std::array<uint16_t, 16> offsets{};
    unsigned filled{};
    void remember(unsigned word) {
        auto &offset = offsets[(word ^ (word >> 4)) & (offsets.size() - 1)];
        if (!offset) ++filled;
        offset = static_cast<uint16_t>(word + 1);
    }
};

struct Carrier {
#ifdef HARMOSAIL_BLOCK_PROFILE
    uint64_t entries{}, instructions{}, dispatched{}, builds{}, page_walks{}, fallbacks{}, faults{};
#endif
    // A separate heat table keeps one-shot code from evicting translated
    // programs. A hash collision can only change when we pay to translate.
    std::array<uint16_t, 262144> heat{};
    std::array<Published, block_slots> published{};
    // Per-vCPU sites contain only guest PCs and pointers into published.
    // A hash collision changes the prediction, never its validation.
    std::array<gadget::IndirectLink, 4096> indirect_sites{};
    CodePages code_pages;
    std::array<PageHistory, 256> history{};
    PageHistory &page_history(uint64_t base) {
        auto &page = history[((base >> 12) ^ (base >> 20)) & (history.size() - 1)];
        if (page.base != base) {
            page = {};
            page.base = base;
        }
        return page;
    }
    void validate_page_targets(PageHistory &page, const uint32_t *live, uint64_t stamp) {
        if (page.batch == epoch) return;
        page.batch = epoch;
        if (page.filled < 6) return;
        for (unsigned saved : page.offsets) {
            if (!saved) continue;
            unsigned word = saved - 1;
            auto target = page.base + word * sizeof(uint32_t);
            auto index = block_index(target);
            auto &b = blocks[index];
            if (published[index].epoch != epoch && b.pc == target && b.program &&
                !b.split_stores && b.checked <= page_size / sizeof(uint32_t) - word &&
                valid_source(b, live + word, stamp))
                publish(b);
        }
    }
    uint64_t epoch{};
    std::array<Block *, 4096> seen{};
    unsigned seen_count{};
    void begin_batch() {
        seen_count = 0;
        if (++epoch == 0) {
            for (auto &slot : published) slot.epoch = 0;
            ++epoch;
        }
    }
    void publish(Block &b) {
        auto &slot = published[block_index(b.pc)];
        if (slot.epoch == epoch || seen_count == seen.size()) return;
        auto words = b.program->words();
        auto entry = b.program->accesses_fp_state() ?
            reinterpret_cast<uintptr_t>(&harmosail_block_fp_entry) : words[0];
        slot = {b.pc, epoch, entry, words.data() + 1};
        seen[seen_count++] = &b;
    }
    void resolve_fault(CpuState &cpu) const {
        if ((cpu.pc & 3) != 1) return;
        for (unsigned i = 0; i < seen_count; ++i) {
            const auto &b = *seen[i];
            if (published[block_index(b.pc)].epoch == epoch && b.program &&
                gadget::program_contains_stream(*b.program, cpu.gadget_indirect_miss)) {
                gadget::resolve_fault_position(*b.program, cpu.pc);
                return;
            }
        }
    }
    Tlb tlb;
    harmosail::WordStorage streams;
    std::array<Block, block_slots> blocks;
};
// Only vCPU threads execute guest code. Keep the large tables out of ELF TLS
// so loading the HAP does not reserve an interpreter cache for ArkUI threads.
Carrier &current_carrier()
{
    thread_local auto instance = std::make_unique<Carrier>();
    return *instance;
}

// System registers, guest cache maintenance, and exceptions keep the profile of
// the installed kernel. End a block after a possible store, including pairs
// and atomics, before observing a later word that store could have rewritten.
bool system_word(uint32_t w)
{
    // The shipped profile treats NOP, BTI and PAC/AUT stack hints as hints.
    // Keep the architectural barriers and cache operations on the ABI path.
    if (w == 0xd503201fU || w == 0xd503233fU || w == 0xd50323bfU ||
        (w & 0xffffff1fU) == 0xd503241fU) return false;
    // TLS and condition-code accesses operate entirely on CpuState. A TPIDR
    // read is common inside allocation, libc call sites and thread-local code.
    auto reg = w & 0xffdfffe0U;
    if (reg == 0xd51bd040U || reg == 0xd51b4200U) return false;
    return (w >> 24) == 0xd5 || (w >> 24) == 0xd4;
}

Block &cached(Carrier &carrier, uint64_t pc)
{
    return carrier.blocks[block_index(pc)];
}

Block &lookup(Carrier &carrier, uint64_t pc, const uint32_t *source, unsigned available, bool split_stores, uint64_t stamp)
{
    auto &b = cached(carrier, pc);
    if (!split_stores && carrier.published[block_index(pc)].epoch == carrier.epoch && b.pc == pc) return b;
    if (b.checked && b.pc == pc && b.split_stores == split_stores && b.checked <= available &&
        valid_source(b, source, stamp)) {
        b.immutable_stamp = stamp;
        return b;
    }
#ifdef HARMOSAIL_BLOCK_PROFILE
    ++carrier.builds;
#endif
    const auto limit = split_stores ? 1U : std::min(max_words, available);
    std::memcpy(b.source.data(), source, limit * sizeof(*source));
    unsigned n = 0;
    while (n < limit) {
        const auto word = b.source[n];
        if (system_word(word)) break;
        ++n;
    }
    carrier.published[block_index(pc)].epoch = 0;
    b.program.reset();
    b.exits.clear();
    b.pc = pc;
    b.immutable_stamp = stamp;
    b.split_stores = split_stores;
    if (n) {
        const auto edge = [&](uint64_t target) {
            auto &out = b.exits.emplace_front();
            out.link.guest_pc = target;
            out.target = &carrier.published[block_index(target)];
            return &out.link;
        };
        const auto indirect = [&](uint64_t site_pc) {
            return &carrier.indirect_sites[block_index(site_pc) % carrier.indirect_sites.size()];
        };
        auto result = gadget::Builder{}.build(pc, {b.source.data(), n}, edge, &carrier.streams, indirect);
        b.checked = std::clamp<unsigned>(result.program.instruction_count() + !result.complete, 1, n);
        if (result.program.instruction_count()) {
            static_assert(gadget::block_header_bytes == harmosail::WordStorage::header_bytes);
            auto *header = harmosail::WordStorage::header(result.program.words().data());
            std::memcpy(header, &pc, sizeof(pc));
            header[gadget::block_header_count] = static_cast<std::byte>(result.program.instruction_count());
            b.program.emplace(std::move(result.program));

        }
    } else {
        b.checked = 1;
    }
    return b;
}

// Use the SHA and CRC handlers selected by the same hardware flags as the
// existing engine. Both a package integrity check and gzip can reach these.
const uml::cpu::HostCapabilities &host_features()
{
    static const auto caps = [] {
        auto result = uml::cpu::baseline_host_capabilities();
        auto bits = getauxval(AT_HWCAP);
        using Feature = uml::cpu::ArmFeature;
        auto feature = [&](Feature f, unsigned long bit) {
            bool present = (bits & bit) != 0;
            result.supported.set(static_cast<std::size_t>(f), present);
            return present;
        };
        result.sha1 = feature(Feature::sha1, HWCAP_SHA1);
        result.sha2 = feature(Feature::sha256, HWCAP_SHA2);
        result.sha512 = feature(Feature::sha512, HWCAP_SHA512);
        result.sha3 = feature(Feature::sha3, HWCAP_SHA3);
        result.aes = feature(Feature::aes, HWCAP_AES);
        result.pmull = feature(Feature::pmull, HWCAP_PMULL);
        feature(Feature::lse, HWCAP_ATOMICS);
        result.crc32 = feature(Feature::crc32, HWCAP_CRC32);
        return result;
    }();
    return caps;
}

// Every writable TLB entry came through this callback in the current kernel
// entry. A bit can name several physical pages: a collision only costs a flush.
struct Context {
    Page page;
    std::array<uint64_t, 32> protected_pages{};
    std::array<uint64_t, 32> writes{};
    bool code_store{};

    static unsigned hash(const void *host_page) {
        auto p = reinterpret_cast<uintptr_t>(host_page) / page_size;
        return static_cast<unsigned>((p ^ (p >> 11)) & 2047U);
    }
    void protect(const void *host_page, Tlb &tlb) {
        auto h = hash(host_page);
        auto mask = uint64_t{1} << (h & 63);
        auto &word = protected_pages[h >> 6];
        if (word & mask) return;
        if (writes[h >> 6] & mask) {
            tlb.prepare(tlb.generation + 1, 0);
            writes.fill(0);
        }
        word |= mask;
    }
};
#ifdef HARMOSAIL_ATOMIC_LOOPS
#include "exclusive_loop.hpp"
std::atomic<uint64_t> exclusive_completions{};
#endif
}

extern "C" int darwin_uml_static_vm_execution_context_translate(
    void *context, unsigned long, unsigned long address, darwin_uml_static_access access, void **host)
{
    auto &ctx = *static_cast<Context *>(context);
    *host = ctx.page(address, access);
    if (*host && access == DARWIN_UML_STATIC_WRITE) {
        unsigned h = Context::hash(*host);
        auto mask = uint64_t{1} << (h & 63);
        if (ctx.protected_pages[h >> 6] & mask) {
            ctx.code_store = true;
            *host = nullptr;
        } else {
            ctx.writes[h >> 6] |= mask;
        }
    }
    return *host ? DARWIN_UML_STATIC_TRANSLATED : DARWIN_UML_STATIC_UNMAPPED;
}

extern "C" int darwin_uml_static_vm_mapping_changes(unsigned long, uint64_t, darwin_uml_static_mapping_change *,
                                                     size_t, uint64_t *)
{
    return -1;  // A new kernel entry always starts with an empty data TLB.
}

extern "C" void uml_arm64_guest_code_synchronize(uint64_t) noexcept
{
    // The adapter ends before a cache-maintenance instruction. All block
    // entries independently compare their live source bytes.
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

#if defined(HARMOSAIL_BLOCK_PROFILE) || defined(HARMOSAIL_INTERPRETER_WORK)
namespace { std::atomic<uint64_t> legacy_slots{}; }
extern "C" __attribute__((visibility("default"))) void harmosail_count_legacy(unsigned count)
{
    legacy_slots.fetch_add(count, std::memory_order_relaxed);
}
#endif
#ifdef HARMOSAIL_INTERPRETER_WORK
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_bench_decoder_slots()
{
    return legacy_slots.load(std::memory_order_relaxed);
}
#endif
#ifdef HARMOSAIL_BLOCK_PROFILE
namespace { std::atomic<uint64_t> signed_retired{}, loop_handoffs{}; }
extern "C" __attribute__((visibility("default"))) void harmosail_print_execution_profile()
{
    std::fprintf(stderr, "HARMOSAIL_EXECUTION legacy_slots=%lu signed_retired=%lu loop_handoffs=%lu\n",
        legacy_slots.load(), signed_retired.load(), loop_handoffs.load());
}
#endif

// This experiment changes compilation admission only. Block entry still
// checks the source words or immutable stamp, mapping and permissions.
#ifdef HARMOSAIL_AOT_BENCH_TOGGLE
static const bool retry_after_step = std::getenv("HARMOSAIL_RETRY_AFTER_STEP") != nullptr;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_retry_after_step() {
    return retry_after_step;
}
static const bool resume_budget_loop = std::getenv("HARMOSAIL_RESUME_BUDGET_LOOP") != nullptr;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_resume_loop() {
    return resume_budget_loop;
}
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
static thread_local uint64_t resumed_loops;
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_test_resumed_loops() {
    return resumed_loops;
}
#endif
static const char *const budget_option = std::getenv("HARMOSAIL_WIDE_AOT");
static const unsigned aot_budget = budget_option ? 2048 : 512;
static const bool loop_only = budget_option && std::strcmp(budget_option, "self-loop") == 0;
static const bool continuation_only = loop_only || (budget_option && std::strcmp(budget_option, "continuation") == 0);
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_loop_quantum() {
    return loop_only;
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_continuation_only() {
    return continuation_only;
}
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_aot_budget() {
    return aot_budget;
}
static const unsigned unsealed_heat = std::getenv("HARMOSAIL_WARM_UNSEALED") ? 2 : 8;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_unsealed_heat() {
    return unsealed_heat;
}
static const bool early_blocks = std::getenv("HARMOSAIL_EARLY_BLOCKS") != nullptr;
extern "C" __attribute__((visibility("default"))) unsigned harmosail_bench_early_blocks()
{
    return early_blocks;
}
#else
static constexpr bool early_blocks = false, retry_after_step = false;
static constexpr unsigned unsealed_heat = 8;
#ifdef HARMOSAIL_SIGNED_LOOP_RESUME
static constexpr bool resume_budget_loop = true;
#else
static constexpr bool resume_budget_loop = false;
#endif
#ifdef HARMOSAIL_SIGNED_LOOP_EXTEND
static constexpr bool continuation_only = true, loop_only = true;
static constexpr unsigned aot_budget = 2048;
#else
static constexpr bool continuation_only = false, loop_only = false;
static constexpr unsigned aot_budget = 512;
#endif
#endif
namespace {
struct Admission { uint64_t pc; unsigned hits, hot_bytes; };
Admission &admission(uint64_t pc)
{
    thread_local std::array<Admission, 8192> entries{};
    return entries[((pc >> 2) ^ (pc >> 15) ^ (pc >> 28)) & (entries.size() - 1)];
}
}

// This hint is never a translation or a permission. The next entry must
// still authenticate its code words and access permissions in the usual way.
extern "C" __attribute__((visibility("default"))) void harmosail_warm_loop(uint64_t pc, uint64_t branch_pc)
{
#ifdef HARMOSAIL_BLOCK_PROFILE
    loop_handoffs.fetch_add(1, std::memory_order_relaxed);
#endif
    if (branch_pc - pc < 256)
        admission(pc) = {pc, 16, static_cast<unsigned>(branch_pc - pc) + 4};
}

// Zero requests one legacy instruction. Cold code gets a bounded legacy slice.
// No Linux page pointer is used after returning to the kernel.
extern "C" __attribute__((visibility("default"))) void harmosail_enable_block_reuse(int enabled) {
    reuse_verified_blocks.store(enabled != 0, std::memory_order_relaxed);
}

static int run_blocks(
    darwin_uml_guest_registers *r, darwin_uml_guest_fp_registers *f, unsigned long *tls, Page page,
    unsigned long generation, uint64_t (*stamp_page)(unsigned long, unsigned long, const void *)
#ifdef HARMOSAIL_ATOMIC_LOOPS
    , RamCheck check_ram
#endif
    )
{
#ifdef HARMOSAIL_ATOMIC_LOOPS
    const void *last_ram_page = nullptr;
#endif
    // A cold entry can use the existing full decoder quantum without copying
    // vector state twice or invalidating a block-engine TLB. This table holds
    // only guest PCs and counters. Its contents never authorize execution.
    const auto pc_key = r->pc;
    auto &slot = admission(pc_key);
    if (slot.pc != pc_key) slot = {pc_key, 0, 0};
    if (slot.hits < 16
#ifdef HARMOSAIL_DEBIAN_AOT
        && !harmosail::aot::selected()
#endif
    ) {
        ++slot.hits;
        return HARMOSAIL_BLOCK_COLD;
    }
    uml::cpu::HostCapabilitiesScope native_features{host_features()};
    CpuState cpu;
    std::memcpy(cpu.registers.data(), r->x, sizeof(r->x));
    cpu.registers[29] = r->fp;
    cpu.registers[30] = r->lr;
    cpu.pc = r->pc;
    cpu.sp = r->sp;
    cpu.nzcv = r->pstate & 0xf0000000U;
    cpu.tls = *tls;
    cpu.tbi_enabled = true;
    cpu.defer_fp_load(f->vectors, f->fpcr, f->fpsr, UINT32_MAX);
    Context ctx{page};
    auto &carrier = current_carrier();
    cpu.gadget_target_tier = carrier.published.data();
#ifdef HARMOSAIL_BLOCK_PROFILE
    if (++carrier.entries % 131072 == 0) {
        std::fprintf(stderr, "\nBLOCK PROFILE entries=%lu instructions=%lu dispatched=%lu builds=%lu pages=%lu fallback=%lu faults=%lu\n",
            carrier.entries, carrier.instructions, carrier.dispatched, carrier.builds,
            carrier.page_walks, carrier.fallbacks, carrier.faults);
    }
#endif
    auto &tlb = carrier.tlb;
    tlb.prepare(tlb.generation + 1, 0);
    tlb.execution_context = &ctx;
    tlb.tagged_addresses = true;
    carrier.code_pages.begin();
    carrier.begin_batch();
    cpu.code_sequence_seen = carrier.epoch;
#ifdef HARMOSAIL_DEBIAN_AOT
    harmosail::aot::begin_batch();
    uint64_t fallback_pc = UINT64_MAX, continuation_pc = UINT64_MAX;
#ifdef HARMOSAIL_AOT_ZERO_BRANCH
    bool may_retry_zero_branch = true;
#endif
    bool pending_step = false;
#endif
#ifdef HARMOSAIL_DEBIAN_AOT
    struct TargetContext {
        CodePages &pages;
        Context &context;
        Tlb &tlb;
        unsigned long generation;
        decltype(stamp_page) stamp;
    } target_context{carrier.code_pages, ctx, tlb, generation, stamp_page};
    const harmosail::aot::Resolver resolver{&target_context, [](void *opaque, uint64_t base) {
        auto &s = *static_cast<TargetContext *>(opaque);
        const auto &m = s.pages.fetch(base, s.context.page, s.generation, s.stamp);
        if (m.stamp && m.host) s.context.protect(m.host, s.tlb);
        return harmosail::aot::CodeMapping{m.host, m.stamp};
    }};
#endif
    bool retry_store = false;
    uint64_t fetched_page = UINT64_MAX;
    const uint32_t *code = nullptr;
    uint64_t stamp = 0, reuse_stamp = 0;
    const bool reuse = reuse_verified_blocks.load(std::memory_order_relaxed);
    PageHistory *history = nullptr;
    int result = DARWIN_UML_EVENT_INTERRUPT;
    unsigned count = 0;
    // Amortize validation for hot guests. Return to the kernel after at
    // most a millisecond plus one ordinary 2048-instruction polling slice.
    // Syscalls, faults and a cold-code handoff can still leave immediately.
    timespec started{};
    clock_gettime(CLOCK_MONOTONIC, &started);
    unsigned next_poll = 2048;
    while (count < 32768) {
        if (count >= next_poll) {
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            auto elapsed_ns = (now.tv_sec - started.tv_sec) * 1000000000LL + now.tv_nsec - started.tv_nsec;
            if (elapsed_ns >= 1000000) break;
            next_poll = count + 2048;
        }
        const auto pc = cpu.pc;
        if (pc & 3) { result = 0; break; }
        const auto base = pc & ~uint64_t(page_size - 1);
        if (base != fetched_page) {
#ifdef HARMOSAIL_BLOCK_PROFILE
            ++carrier.page_walks;
#endif
            const auto &mapping = carrier.code_pages.fetch(base, page, generation, stamp_page);
            code = mapping.host;
            if (!code) {
                r->fault.address = pc;
                r->fault.error_code = DARWIN_UML_FAULT_EXECUTE;
                r->fault.trap_number = DARWIN_UML_FAULT_PAGE;
                result = DARWIN_UML_EVENT_FAULT;
                break;
            }
            stamp = retry_store ? 0 : mapping.stamp;
            reuse_stamp = reuse ? stamp : 0;
            if (!retry_store) {
                ctx.protect(code, tlb);
                history = &carrier.page_history(base);
                carrier.validate_page_targets(*history, code, reuse_stamp);
            }
            fetched_page = base;
        }
        const unsigned offset = (pc - base) / sizeof(uint32_t);
#ifdef HARMOSAIL_ATOMIC_LOOPS
        if (stamp && !retry_store && try_exclusive_loop(cpu, code, offset, ctx, check_ram, last_ram_page)) {
            count += 4;
            if (harmosail::profile) exclusive_completions.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
#endif
#ifdef HARMOSAIL_DEBIAN_AOT
        bool at_native_step = pending_step && fallback_pc == pc;
        if (!retry_store && !stamp && fallback_pc != pc && harmosail::profile && harmosail::aot::selected())
            harmosail::observe(hs_no_immutable_page);
        // Extend only a consecutive native run that exhausted its previous
        // slice on the same executable page. Forget this hint at any detour.
        const bool extend = !continuation_only || continuation_pc == pc;
        continuation_pc = UINT64_MAX;
        if (!retry_store && stamp && fallback_pc != pc) {
            unsigned charged = 0;
            harmosail::aot::ExitReason reason{};
            // A wider signed slice can reach the existing time-poll boundary.
            // A short remainder retains the normal 512-instruction ceiling.
            const unsigned room = std::min(next_poll - count, 32768U - count);
            const unsigned budget = std::max(512U, std::min(room, extend ? aot_budget : 512U));
            if (harmosail::aot::run(cpu, tlb, code, stamp, budget, charged, reason, resolver)) {
                const bool step = reason == harmosail::aot::ExitReason::step;
                const bool paid_budget = reason == harmosail::aot::ExitReason::budget && charged >= budget;
                if (continuation_only && paid_budget && (!loop_only || pc == cpu.pc) &&
                    (pc != cpu.pc || resume_budget_loop) &&
                    (pc ^ cpu.pc) < page_size) continuation_pc = cpu.pc;
                count += charged;
                // A STEP needs one ordinary engine dispatch at the faulting PC.
                fallback_pc = step || !charged ? cpu.pc : UINT64_MAX;
#ifdef HARMOSAIL_AOT_ZERO_BRANCH
                // Some branches move PC before the next block is charged.
                // Revalidate that destination in the normal dispatch loop.
                // A chain with no charge gets only one extra signed attempt.
                if (charged) may_retry_zero_branch = true;
                if (!charged && reason == harmosail::aot::ExitReason::branch &&
                    cpu.pc != pc && may_retry_zero_branch) {
                    fallback_pc = UINT64_MAX;
                    may_retry_zero_branch = false;
                }
#endif
                pending_step = step;
                at_native_step = step;
                if (cpu.pc != pc) continue;
                // A loop can retire a full slice and return to its starting
                // PC. Keep the accumulated charge and pass through the normal
                // batch/time poll before entering the signed loop again.
                if (resume_budget_loop && paid_budget) {
#ifdef HARMOSAIL_AOT_TEST_COUNTERS
                    ++resumed_loops;
#endif
                    continue;
                }
            }
        }
        fallback_pc = UINT64_MAX;
        pending_step = false;
#endif
        auto &resident = cached(carrier, pc);
        const uint32_t word = code[offset];
        // The decoder has just observed at least 24 trips through this
        // small loop. Admit its actual PC span without eight more kernel
        // round trips. Every block still checks its live source bytes.
        const bool in_hot_loop = pc - pc_key < slot.hot_bytes;
        if (!(early_blocks && stamp) && !in_hot_loop && !retry_store && (!resident.checked || resident.pc != pc || resident.source[0] != word) &&
            !system_word(word)) {
            auto key = ((pc >> 2) ^ (uint64_t(word) << 21)) * 0x9e3779b97f4a7c15ULL;
            key ^= key >> 29;
            auto &heat = carrier.heat[key & (carrier.heat.size() - 1)];
            auto tag = static_cast<uint16_t>((key >> 32) & 0xfff0);
            if ((heat & 0xfff0) != tag) heat = tag;
            // Stamped pages keep their usual policy. A heat match on any
            // other page admits the ordinary live-word-checked gadget path.
            if (unsigned(heat & 15) < (stamp ? 8U : unsealed_heat)) {
                ++heat;
                result = HARMOSAIL_BLOCK_COLD;
#ifdef HARMOSAIL_DEBIAN_AOT
                // A signed STEP marks one instruction for ordinary execution.
                // Retire it precisely, then give the next PC a chance at AOT
                // instead of assigning the whole surrounding region a cold slice.
                if (retry_after_step && at_native_step && stamp) result = 0;
#ifdef HARMOSAIL_COLD_STEP_CENSUS
                static thread_local unsigned cold_sequence;
                if (++cold_sequence * 2654435761U < (1U << 23))
                    std::fprintf(stderr, "\nHS_COLD_SLICE %s\n", at_native_step && stamp ? "signed-step" : "other");
#endif
#endif
                break;
            }
        }
        auto &block = lookup(carrier, pc, code + offset, page_size / 4 - offset, retry_store, reuse_stamp);
        if (!block.program) { result = 0; break; }
        if (!retry_store) history->remember(offset);
        if (!retry_store && carrier.published[block_index(pc)].epoch != carrier.epoch) {
            carrier.publish(block);
            // Sibling direct edges on this already protected executable page
            // can be followed immediately. Validate every live source word
            // before publishing, including bytes after the target's first word.
            for (const auto &edge : block.exits) {
                auto target = edge.link.guest_pc;
                if ((target & ~uint64_t(page_size - 1)) != base ||
                    edge.target->epoch == carrier.epoch) continue;
                auto &next = cached(carrier, target);
                auto index = (target - base) / sizeof(uint32_t);
                if (next.pc == target && next.program && !next.split_stores &&
                    next.checked <= page_size / sizeof(uint32_t) - index &&
                    valid_source(next, code + index, reuse_stamp))
                    carrier.publish(next);
            }
        }
        size_t retired = 0;
        tlb.fault_alignment = 0;
        ctx.code_store = false;
        cpu.gadget_indirect_miss = nullptr;
        const auto event = gadget::execute_preserving_native_fp_environment(*block.program, cpu, tlb, retired);
        count += retired;
#ifdef HARMOSAIL_BLOCK_PROFILE
        ++carrier.dispatched;
#endif
        if (event == EngineEvent::memory_fault) {
            carrier.resolve_fault(cpu);
            if (ctx.code_store && !retry_store) {
                // The store has not acquired a writable translation. Resume
                // at its precise PC with the conservative store-ending blocks.
                carrier.begin_batch();
                carrier.code_pages.begin();
#ifdef HARMOSAIL_DEBIAN_AOT
                harmosail::aot::begin_batch();
#endif
                cpu.code_sequence_seen = carrier.epoch;
                ctx.protected_pages.fill(0);
                retry_store = true;
                fetched_page = UINT64_MAX;
                continue;
            }
            r->fault.address = tlb.fault_address;
            r->fault.error_code = tlb.fault_access == Access::write ? DARWIN_UML_FAULT_WRITE : 0;
            r->fault.trap_number = DARWIN_UML_FAULT_PAGE;
            result = tlb.fault_alignment ? DARWIN_UML_EVENT_DATA_ALIGNMENT : DARWIN_UML_EVENT_FAULT;
            break;
        }
        if (retry_store) {
            // Drop any identity read before the conservative store committed.
            carrier.code_pages.begin();
            retry_store = false;
            fetched_page = UINT64_MAX;
        }
        if ((event != EngineEvent::continued && event != EngineEvent::interrupt) || !retired) {
            result = 0;
            break;
        }
    }
#ifdef HARMOSAIL_BLOCK_PROFILE
    signed_retired.fetch_add(count, std::memory_order_relaxed);
    carrier.instructions += count;
    carrier.fallbacks += result == 0;
    carrier.faults += result == DARWIN_UML_EVENT_FAULT;
#endif
    gadget::restore_native_fp_environment(cpu);
    tlb.execution_context = nullptr;
    std::memcpy(r->x, cpu.registers.data(), sizeof(r->x));
    r->fp = cpu.registers[29];
    r->lr = cpu.registers[30];
    r->sp = cpu.sp;
    r->pc = cpu.pc;
    r->pstate = (r->pstate & 0x0fffffffU) | cpu.nzcv;
    *tls = cpu.tls;
    if (cpu.fp_dirty) {
        std::memcpy(f->vectors, cpu.vectors.data(), sizeof(f->vectors));
        f->fpcr = cpu.fpcr;
        f->fpsr = cpu.fpsr;
    }
    return result;
}

extern "C" __attribute__((visibility("default"))) int harmosail_run_blocks_stamped(
    darwin_uml_guest_registers *r, darwin_uml_guest_fp_registers *f, unsigned long *tls, Page page,
    unsigned long generation, uint64_t (*stamp)(unsigned long, unsigned long, const void *))
{
    return run_blocks(r, f, tls, page, generation, stamp
#ifdef HARMOSAIL_ATOMIC_LOOPS
                      , nullptr
#endif
                      );
}
#ifdef HARMOSAIL_ATOMIC_LOOPS
extern "C" __attribute__((visibility("default"))) uint64_t harmosail_bench_exclusive_loops() {
    return exclusive_completions.load(std::memory_order_relaxed);
}
extern "C" __attribute__((visibility("default"))) int harmosail_run_blocks_ram_checked(
    darwin_uml_guest_registers *r, darwin_uml_guest_fp_registers *f, unsigned long *tls, Page page,
    unsigned long generation, uint64_t (*stamp)(unsigned long, unsigned long, const void *), RamCheck check)
{
    return run_blocks(r, f, tls, page, generation, stamp, check);
}
#endif

extern "C" __attribute__((visibility("default"))) int harmosail_run_blocks(
    darwin_uml_guest_registers *r, darwin_uml_guest_fp_registers *f, unsigned long *tls, Page page)
{
    return harmosail_run_blocks_stamped(r, f, tls, page, 0, nullptr);
}
