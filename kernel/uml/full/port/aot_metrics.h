// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* Counts of actual dispatcher decisions. Only STEP counts are classified by
 * the guest instruction at the committed exit PC. */
#define HARMOSAIL_AOT_EVENTS(X) \
 X(no_immutable_page) X(unmatched_page) X(no_entry) X(runtime_guard) \
 X(native_progress) X(branch_exit) X(budget_exit) X(step_unknown) \
 X(step_scalar_memory) X(step_pair_memory) X(step_atomic) X(step_fp_simd) \
 X(step_system) X(step_other) X(cache_reuse) X(cache_recheck) X(cache_mismatch)
#define HARMOSAIL_ENUM(name) hs_##name,
enum hs_aot_event { HARMOSAIL_AOT_EVENTS(HARMOSAIL_ENUM) hs_event_count };
#undef HARMOSAIL_ENUM
struct hs_aot_counts { unsigned long long values[hs_event_count]; };

#ifdef __cplusplus
namespace harmosail {
extern thread_local hs_aot_counts *profile;
inline void observe(hs_aot_event event) {
    if (profile) ++profile->values[event];
}
}
#endif
