// SPDX-License-Identifier: GPL-2.0-only
/* Only the EL0 instruction decoder is used. Linux handles every syscall,
 * page fault, ELF load and signal in the native UML kernel. */
#include <string.h>
#include <time.h>
#ifdef HARMOSAIL_GUEST_PC_PROFILE
#include <stdio.h>
#endif
#include "cpu.h"
#include "mmu.h"
#include "dispatch.h"
#include "sysreg.h"
#include "esr.h"
#include "predecode.h"
#include "uml_darwin_bridge.h"

extern void *harmosail_user_page(unsigned long, int);
/* SDKs built before the dispatch-local mm lookup provide only the first ABI. */
extern void *harmosail_user_page_cached(void **, unsigned long, int) __attribute__((weak));
extern void harmosail_poll_stop(void);
/* Resolve the carrier's TLS once at EL0 entry. Passing an ordinary pointer
 * across translation units keeps dynamic TLS lookup out of the opcode loop. */
static _Thread_local PDEnt decoded[PD_SIZE];
int g_trace;
void systrace_svc(CPU *cpu) { (void)cpu; }

/* TBI0 ignores bits 63:56 for EL0 data in the lower address range.
 * Instruction fetches and the upper canonical range keep their tags. */
static u64 data_address(u64 va, int access)
{
	return access != ACC_EXEC && !(va & (1ULL << 55)) ? va & 0x00ffffffffffffffULL : va;
}

/* Each entry owns its page translations until the kernel regains control.
 * Decoder hooks receive a pointer to the first member of this object. */
enum { tlb_slots = 256 };
struct page_translation {
	u64 epoch;
	u64 guest_base;
	unsigned char *host_page;
};
/* Entries are private to one carrier. Logical invalidation avoids clearing
 * the whole table on each kernel return. The saved host pointer can only
 * be dereferenced after its full epoch has been compared. */
struct carrier_translations {
	u64 epoch;
	struct page_translation slots[3][tlb_slots];
};
static _Thread_local struct carrier_translations carrier_pages;
struct el0_dispatch {
	CPU cpu;
	struct darwin_uml_guest_registers *regs;
	int event;
	struct carrier_translations *cache;
	void *dispatch_mm;
	u64 epoch;
};

static inline struct el0_dispatch *dispatch(CPU *cpu)
{
	return (struct el0_dispatch *)cpu;
}

static void instruction_trap(struct el0_dispatch *d, int reason, u64 pc, unsigned exception_class)
{
	d->regs->fault.address = pc;
	d->regs->fault.error_code = 0;
	d->regs->fault.trap_number = exception_class;
	d->event = reason;
}

static void fault(struct el0_dispatch *d, unsigned long va, int acc)
{
	d->regs->fault.address = data_address(va, acc);
	d->regs->fault.error_code = acc == ACC_WRITE ? DARWIN_UML_FAULT_WRITE :
				 acc == ACC_EXEC ? DARWIN_UML_FAULT_EXECUTE : 0;
	d->regs->fault.trap_number = DARWIN_UML_FAULT_PAGE;
	d->event = DARWIN_UML_EVENT_FAULT;
}

static inline struct page_translation *translation(struct el0_dispatch *d, u64 va, int access)
{
	u64 page = va >> 12;
	return &d->cache->slots[access][(page ^ (page >> 8)) & (tlb_slots - 1)];
}

static inline unsigned char *cached_address(struct el0_dispatch *d, u64 va, int access)
{
	struct page_translation *entry = translation(d, va, access);
	if (entry->epoch == d->epoch && entry->guest_base == (va & ~4095ULL))
		return entry->host_page + (va & 4095);
	return NULL;
}

void *harmosail_el0_page(struct el0_dispatch *d, u64 va, int access)
{
	va = data_address(va, access);
	unsigned char *hit = cached_address(d, va, access);
	if (hit) return hit;
	unsigned char *address = harmosail_user_page_cached ?
		harmosail_user_page_cached(&d->dispatch_mm, va, access) : harmosail_user_page(va, access);
	if (address) {
		struct page_translation *entry = translation(d, va, access);
		entry->epoch = d->epoch;
		entry->guest_base = va & ~4095ULL;
		entry->host_page = address - (va & 4095);
	}
	return address;
}

void *mem_host_ptr(CPU *cpu, u64 va, unsigned size, AccType acc)
{
	struct el0_dispatch *d = dispatch(cpu);
	void *p = harmosail_el0_page(d, va, acc);
	if (!p || size > 4096 - (va & 4095)) { fault(d, va, acc); return NULL; }
	return p;
}

static bool transfer(struct el0_dispatch *d, u64 va, void *data, unsigned size, int access)
{
	unsigned first = 4096 - (va & 4095);
	if (first > size) first = size;
	void *p = harmosail_el0_page(d, va, access);
	if (!p) { fault(d, va, access); return false; }
	void *q = NULL;
	if (first != size) {
		q = harmosail_el0_page(d, va + first, access);
		if (!q) { fault(d, va + first, access); return false; }
	}
	if (access == ACC_WRITE) {
		memcpy(p, data, first);
		if (q) memcpy(q, (char *)data + first, size - first);
	} else {
		memcpy(data, p, first);
		if (q) memcpy((char *)data + first, q, size - first);
	}
	return true;
}
/* A single unsigned distance test checks the cached translation and that
 * the entire access fits on its page. A tagged pointer misses here and the
 * slow path normalizes it before walking the page tables. */
static inline __attribute__((always_inline)) bool cached_transfer(
	struct el0_dispatch *d, u64 va, void *value, unsigned size, int access)
{
	struct page_translation *entry = translation(d, va, access);
	u64 offset = va - entry->guest_base;
	if (__builtin_expect(offset <= 4096 - size && entry->epoch == d->epoch, 1)) {
		unsigned char *p = entry->host_page + offset;
		if (access == ACC_WRITE) memcpy(p, value, size);
		else memcpy(value, p, size);
		return true;
	}
	return transfer(d, va, value, size, access);
}

bool mem_read(CPU *cpu, u64 va, unsigned n, u64 *v)
{
	*v = 0;
	return n <= sizeof(*v) && cached_transfer(dispatch(cpu), va, v, n, ACC_READ);
}
bool mem_write(CPU *cpu, u64 va, unsigned n, u64 v)
{
	return n <= sizeof(v) && cached_transfer(dispatch(cpu), va, &v, n, ACC_WRITE);
}
/* Common stack-frame loads/stores use two adjacent words. A pair that
 * fits an already permitted page needs only one translation lookup.
 * On a miss, perform each access in architectural order, including the
 * first store's effect if the second address faults. */
static inline unsigned char *cached_pair(CPU *cpu, u64 va, unsigned bytes, int access)
{
	struct el0_dispatch *d = dispatch(cpu);
	struct page_translation *entry = translation(d, va, access);
	u64 offset = va - entry->guest_base;
	return entry->epoch == d->epoch && offset <= 4096 - bytes ? entry->host_page + offset : NULL;
}

bool harmosail_read_pair(CPU *cpu, u64 va, bool wide, u64 *a, u64 *b)
{
	unsigned size = wide ? 8 : 4;
	unsigned char *p = cached_pair(cpu, va, size * 2, ACC_READ);
	if (!p) return mem_read(cpu, va, size, a) && mem_read(cpu, va + size, size, b);
	if (wide) {
		memcpy(a, p, 8);
		memcpy(b, p + 8, 8);
	} else {
		u32 pair[2];
		memcpy(pair, p, sizeof(pair));
		*a = pair[0];
		*b = pair[1];
	}
	return true;
}

bool harmosail_write_pair(CPU *cpu, u64 va, bool wide, u64 a, u64 b)
{
	unsigned size = wide ? 8 : 4;
	unsigned char *p = cached_pair(cpu, va, size * 2, ACC_WRITE);
	if (!p) return mem_write(cpu, va, size, a) && mem_write(cpu, va + size, size, b);
	if (wide) {
		memcpy(p, &a, 8);
		memcpy(p + 8, &b, 8);
	} else {
		u32 pair[2] = {(u32)a, (u32)b};
		memcpy(p, pair, sizeof(pair));
	}
	return true;
}

bool mem_read128(CPU *cpu, u64 va, V128 *v)
{
	return cached_transfer(dispatch(cpu), va, v, sizeof(*v), ACC_READ);
}
bool mem_write128(CPU *cpu, u64 va, const V128 *v)
{
	return cached_transfer(dispatch(cpu), va, (void *)v, sizeof(*v), ACC_WRITE);
}

void exception_take(CPU *c, ExcKind kind, u64 esr, u64 far, u64 ret)
{
	unsigned ec = esr >> 26;
	if (ec == EC_SVC64) { dispatch(c)->event = DARWIN_UML_EVENT_SYSCALL; c->pc = ret; }
	else if (ec == EC_BRK64) {
		c->pc = ret;
		instruction_trap(dispatch(c), DARWIN_UML_EVENT_BREAKPOINT, ret, 0);
	}
	else if (ec == EC_DABORT_LOWER) {
		fault(dispatch(c), far, esr & 64 ? ACC_WRITE : ACC_READ);
		if ((esr & 63) == FSC_ALIGN) dispatch(c)->event = DARWIN_UML_EVENT_DATA_ALIGNMENT;
	}
	else dispatch(c)->event = DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION;
}
void cpu_raise_sync(CPU *c, u64 esr, u64 far) { exception_take(c, EXC_SYNC, esr, far, c->cur_insn_pc); }
void cpu_unpack_spsr(CPU *c, u32 value) { c->nzcv = value & 0xf0000000u; }

void sysreg_exec(CPU *c, u32 op)
{
	unsigned rt = op & 31, key = (op >> 5) & 0xffff, read = (op >> 21) & 1;
	u64 value = rt == 31 ? 0 : c->x[rt];
	/* The interpreter fetches instructions directly from coherent guest RAM.
	 * Cache maintenance still needs a valid guest translation for its VA. */
	switch (op & ~31U) {
	case 0xd50b7a20U: /* DC CVAC */
	case 0xd50b7b20U: /* DC CVAU */
	case 0xd50b7e20U: /* DC CIVAC */
	case 0xd50b7520U: /* IC IVAU */
		if (!harmosail_el0_page(dispatch(c), value, ACC_READ)) fault(dispatch(c), value, ACC_READ);
		else __atomic_thread_fence(__ATOMIC_SEQ_CST);
		return;
	}
	if (read) {
		switch (key) {
		case 0xde82: value = c->tpidr[0]; break;
		case 0xda10: value = c->nzcv & 0xf0000000u; break; /* NZCV */
		case 0xda20: value = c->fpcr; break;
		case 0xda21: value = c->fpsr; break;
		case 0xd801: /* CTR_EL0: instruction fetch reads the same guest RAM as stores. */
			value = (1U << 31) | (1U << 29) | (1U << 28) | (4U << 16) | (3U << 14) | 4U;
			break;
		case 0xd807: value = 16; break; /* DC ZVA prohibited */
		case 0xdf00: value = 1000000000; break;
		case 0xdf02: {
			struct timespec t;
			clock_gettime(CLOCK_MONOTONIC, &t);
			value = (u64)t.tv_sec * 1000000000 + t.tv_nsec;
			break;
		}
		default: dispatch(c)->event = DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION; return;
		}
		if (rt != 31) c->x[rt] = value;
	} else if (key == 0xde82) c->tpidr[0] = value;
	else if (key == 0xda10) c->nzcv = value & 0xf0000000u;
	else if (key == 0xda20) c->fpcr = value;
	else if (key == 0xda21) c->fpsr = value;
	else dispatch(c)->event = DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION;
}

/* The code-page view is local to one kernel-to-EL0 dispatch. The decoder
 * can retain operands across dispatches, but never a page translation. */
bool harmosail_fetch_slow(CPU *cpu, FetchCache *cache, u64 pc, u32 *word)
{
	if (pc & 3) {
		instruction_trap(dispatch(cpu), DARWIN_UML_EVENT_PC_ALIGNMENT, pc, 0);
		return false;
	}
	u64 page = pc & ~4095ULL;
	unsigned char *code = harmosail_el0_page(dispatch(cpu), page, ACC_EXEC);
	if (!code) {
		fault(dispatch(cpu), pc, ACC_EXEC);
		return false;
	}
	cache->host = code;
	cache->page = page;
	memcpy(word, code + (pc & 4095), sizeof(*word));
	return true;
}

#ifdef HARMOSAIL_KERNARIUM_BLOCKS
#include "block_abi.h"
#include "aot_metrics.h"
extern int harmosail_trace_interactions __attribute__((weak));
extern void harmosail_interaction_cpu(void) __attribute__((weak));
extern int harmosail_profile_requested(void) __attribute__((weak));
extern void harmosail_add_profile(unsigned long, const struct hs_aot_counts *) __attribute__((weak));
extern void harmosail_profile_batch(struct hs_aot_counts *) __attribute__((weak));
extern unsigned long harmosail_aot_enters(void) __attribute__((weak));
extern void harmosail_record_aot(unsigned long, unsigned long) __attribute__((weak));
extern u64 harmosail_code_stamp(unsigned long, unsigned long, const void *) __attribute__((weak));
extern int harmosail_run_blocks_stamped(struct darwin_uml_guest_registers *,
                                        struct darwin_uml_guest_fp_registers *, unsigned long *,
                                        void *(*)(unsigned long, int), unsigned long,
                                        u64 (*)(unsigned long, unsigned long, const void *)) __attribute__((weak));
#ifdef HARMOSAIL_ATOMIC_LOOPS
extern int harmosail_live_backing(const void *, unsigned long long *) __attribute__((weak));
extern int harmosail_run_blocks_ram_checked(struct darwin_uml_guest_registers *,
        struct darwin_uml_guest_fp_registers *, unsigned long *, void *(*)(unsigned long, int),
        unsigned long, u64 (*)(unsigned long, unsigned long, const void *),
        int (*)(const void *, unsigned long long *)) __attribute__((weak));
#endif
extern void harmosail_warm_loop(u64 pc, u64 branch_pc);
extern int harmosail_run_blocks(struct darwin_uml_guest_registers *,
                                struct darwin_uml_guest_fp_registers *, unsigned long *,
                                void *(*)(unsigned long, int));
#endif

int darwin_uml_enter_guest(void *gp, void *fp, unsigned long size,
			   unsigned long generation, unsigned long *tls)
{
	struct darwin_uml_guest_fp_registers *f = fp;
	struct darwin_uml_guest_registers *regs = gp;
#ifdef HARMOSAIL_GUEST_PC_PROFILE
	/* Sample the next guest PC at kernel entry. The sampling build is for
	 * attribution only: a syscall-heavy PC can get more samples per retired
	 * instruction than a long-running register loop. */
	static _Thread_local unsigned sample_sequence;
	if ((++sample_sequence * 2654435761U) < (1U << 22))
		fprintf(stderr, "\nHARMOSAIL_GUEST_PC %lx\n", (unsigned long)regs->pc);
#endif
	struct el0_dispatch d = { .regs = regs, .cache = &carrier_pages };
	if (__builtin_expect(++d.cache->epoch == 0, 0)) {
		memset(d.cache->slots, 0, sizeof(d.cache->slots));
		++d.cache->epoch;
	}
	d.epoch = d.cache->epoch;
	CPU *cpu = &d.cpu;
	if (size < sizeof(*f)) return DARWIN_UML_EVENT_FATAL;
	if (regs->pstate & 0x10) return harmosail_enter_a32(regs, f, tls, &d);
	const int stepping = !!(regs->pstate & (1U << 21));
	unsigned budget = stepping ? 1 : 2048;
#ifdef HARMOSAIL_KERNARIUM_BLOCKS
	if (&harmosail_trace_interactions && __atomic_load_n(&harmosail_trace_interactions, __ATOMIC_RELAXED) &&
	    harmosail_interaction_cpu) harmosail_interaction_cpu();
	/* Debug and enabled FP traps retain precise one-instruction semantics. */
	if (!stepping && !(f->fpcr & 0x9f00U)) {
		struct hs_aot_counts profile;
		const int measure = harmosail_profile_requested && harmosail_add_profile &&
			harmosail_profile_batch && harmosail_profile_requested();
		if (measure) {
			memset(&profile, 0, sizeof(profile));
			harmosail_profile_batch(&profile);
		}
		int reason;
#ifdef HARMOSAIL_ATOMIC_LOOPS
        if (harmosail_run_blocks_ram_checked && harmosail_live_backing && harmosail_code_stamp)
            reason = harmosail_run_blocks_ram_checked(regs, f, tls, harmosail_user_page, generation,
                                                      harmosail_code_stamp, harmosail_live_backing);
        else
#endif
            reason = harmosail_run_blocks_stamped && harmosail_code_stamp ?
            harmosail_run_blocks_stamped(regs, f, tls, harmosail_user_page, generation, harmosail_code_stamp) :
            harmosail_run_blocks(regs, f, tls, harmosail_user_page);
		if (measure) {
			harmosail_profile_batch(NULL);
			harmosail_add_profile(generation, &profile);
		}
		if (harmosail_aot_enters && harmosail_record_aot) {
			unsigned long entered = harmosail_aot_enters();
			if (entered) harmosail_record_aot(generation, entered);
		}
		if (reason && reason != HARMOSAIL_BLOCK_COLD) {
			harmosail_poll_stop();
			return reason;
		}
		budget = reason == HARMOSAIL_BLOCK_COLD ? HARMOSAIL_COLD_SLICE : 1;
	}
#endif
	memcpy(cpu->x, regs->x, sizeof(regs->x));
	cpu->x[29] = regs->fp; cpu->x[30] = regs->lr;
	cpu->sp_el[0] = regs->sp; cpu->pc = regs->pc; cpu->nzcv = regs->pstate & 0xf0000000u;
	cpu->tpidr[0] = *tls; cpu->fpcr = f->fpcr; cpu->fpsr = f->fpsr;
	memcpy(cpu->v, f->vectors, sizeof(cpu->v));
	u64 hot_loop = UINT64_MAX;
	u64 *loop_hint = NULL;
#ifdef HARMOSAIL_KERNARIUM_BLOCKS
	if (budget == HARMOSAIL_COLD_SLICE && !stepping && !(f->fpcr & 0x9f00U))
		loop_hint = &hot_loop;
#endif
	pd_run(cpu, budget, &d.event, decoded, loop_hint);
#ifdef HARMOSAIL_KERNARIUM_BLOCKS
	/* Cold arithmetic can retire several decoder slices under one Linux
	 * entry. Keep the existing single-step and one-instruction fallback
	 * exact. Bound remote TLB and scheduler latency even in a tight loop. */
	if (loop_hint && hot_loop == UINT64_MAX && !d.event && !cpu->halted) {
		struct timespec start, now;
		if (clock_gettime(CLOCK_MONOTONIC, &start) == 0) {
			for (unsigned slice = 1; slice < 8; ++slice) {
				pd_run(cpu, budget, &d.event, decoded, loop_hint);
				if (hot_loop != UINT64_MAX || d.event || cpu->halted || clock_gettime(CLOCK_MONOTONIC, &now) != 0)
					break;
				if ((now.tv_sec - start.tv_sec) * 1000000000LL +
				    now.tv_nsec - start.tv_nsec >= 250000)
					break;
			}
		}
	}
	if (hot_loop != UINT64_MAX) harmosail_warm_loop(hot_loop, cpu->cur_insn_pc);
#endif
	if (d.event == DARWIN_UML_EVENT_FAULT || d.event == DARWIN_UML_EVENT_DATA_ALIGNMENT ||
	    d.event == DARWIN_UML_EVENT_ILLEGAL_INSTRUCTION)
		cpu->pc = cpu->cur_insn_pc;
	/* The kernel handles syscall stops separately. Only a retired instruction
	 * without a synchronous exception produces a software-step trap. */
	if (!d.event && stepping)
		instruction_trap(&d, DARWIN_UML_EVENT_BREAKPOINT, cpu->pc, 0x32);
	memcpy(regs->x, cpu->x, sizeof(regs->x));
	regs->fp = cpu->x[29]; regs->lr = cpu->x[30]; regs->sp = cpu->sp_el[0];
	regs->pc = cpu->pc; regs->pstate = (regs->pstate & 0x0fffffff) | cpu->nzcv;
	*tls = cpu->tpidr[0]; f->fpcr = cpu->fpcr; f->fpsr = cpu->fpsr;
	memcpy(f->vectors, cpu->v, sizeof(cpu->v));
	harmosail_poll_stop();
	return d.event ? d.event : DARWIN_UML_EVENT_INTERRUPT;
}
