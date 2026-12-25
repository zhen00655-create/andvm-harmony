// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "cpu/arm64/cpu_state.hpp"
#include "memory/tlb.hpp"
#include <cstdint>

namespace harmosail::aot {
// A hit can end at a STEP without advancing PC. The caller then runs that
// instruction with the guest MMU, exceptions and ordinary scheduler.
void begin_batch();
bool selected();
struct CodeMapping { const uint32_t *words; uint64_t stamp; };
// Caller validates execute access and protects any immutable host mapping for
// the rest of this bounded kernel-to-user interval.
struct Resolver {
    void *context;
    CodeMapping (*fetch)(void *, uint64_t);
};
enum class ExitReason : uint8_t { budget = 0, branch = 1, step = 2 };
bool run(uml::cpu::arm64::CpuState &cpu, uml::memory::Tlb &tlb, const uint32_t *page, uint64_t stamp,
         unsigned budget, unsigned &retired, ExitReason &reason, const Resolver &resolver);
}
