#!/usr/bin/env bash
# Link the signed-app ELF implementation of the upstream A64 block interpreter.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
sdk=$(realpath "$1")
output="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
cd "$sdk"
tools=""
assembler=clang
target=()
if [[ -n ${3:-} ]]; then
    tools="$3/llvm/bin/"
    target=(--target=aarch64-linux-ohos "--sysroot=$3/sysroot" -D_LIBCPP_ENABLE_EXPERIMENTAL)
    # The pinned bank includes optional SME2 instruction encodings. LLVM 18+
    # can assemble them even when the SDK C++ ABI is provided by clang 15.
    assembler=${HARMOSAIL_BLOCK_ASSEMBLER:-clang}
fi
flags=(-O2 -fPIC -ffixed-x18 -fno-exceptions -fno-rtti -DNDEBUG -DUML_GADGET_EXECUTION_HISTOGRAM=0 -DDARWIN_UML_GUEST_PAGE_SIZE=4096 -DUML_GADGET_CACHE_SLOTS=32768 -DUML_GADGET_RESIDENT_GENERATIONS=4 -I. -Iinclude -Igenerated)
exports="harmosail_profile_batch; harmosail_enable_block_reuse; harmosail_run_blocks_stamped; harmosail_run_blocks; harmosail_warm_loop;"
if [[ ${HARMOSAIL_CPU_PROFILE:-0} == 1 && -z ${3:-} ]]; then
    exports+=" harmosail_count_legacy; harmosail_print_execution_profile;"
    flags+=(-DHARMOSAIL_BLOCK_PROFILE -fno-omit-frame-pointer)
fi
if [[ ${HARMOSAIL_INTERPRETER_WORK:-0} == 1 ]]; then
    flags+=(-DHARMOSAIL_INTERPRETER_WORK)
    exports+=" harmosail_count_legacy; harmosail_bench_decoder_slots;"
fi
sources=(cpu/arm64/gadgets/{program_builder,program_execution,afp_twin,gadget_memory_selection,gadget_scalar_selection,gadget_simd_selection,scalar_forwarding,software_helpers,software_crypto_helpers,software_floating_helpers,complex_memory_helpers,sme_helpers,program_builder_sme,program_builder_streaming}.cpp cpu/arm64/{tlb,fp_environment,floating_exception,memory_transfer}.cpp cpu/arm64/detail/sm0_spill.cpp bridge.cpp)
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == exclusive-loops || ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-loops ]]; then
    flags+=(-DHARMOSAIL_ATOMIC_LOOPS)
    exports+=" harmosail_run_blocks_ram_checked; harmosail_bench_exclusive_loops;"
fi
libs=(-lm)
if [[ -n ${HARMOSAIL_AOT_PACK:-} ]]; then
    case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
        shipping-entry-cache) flags+=(-DHARMOSAIL_AOT_ENTRY_CACHE) ;;
        shipping-zero-branch) flags+=(-DHARMOSAIL_AOT_ZERO_BRANCH) ;;
        shipping-known-binding) flags+=(-DHARMOSAIL_AOT_KNOWN_BINDING) ;;
    esac
    if [[ ${HARMOSAIL_DIRECT_GATE_COUNTS:-0} == 1 ]]; then
        flags+=(-DHARMOSAIL_DIRECT_GATE_COUNTS)
        exports+=" harmosail_bench_direct_gate;"
    fi
    if [[ ${HARMOSAIL_SIGNED_PAGE_HINTS:-0} == 1 ]]; then
        flags+=(-DHARMOSAIL_AOT_PAGE_HINTS)
        if [[ ${HARMOSAIL_AOT_TEST_COUNTERS:-0} == 1 ]]; then exports+=" harmosail_test_hinted_bindings;"; fi
    fi
    if [[ ${HARMOSAIL_SIGNED_SHORT_STEP_BACKOFF:-0} == 1 ]]; then flags+=(-DHARMOSAIL_SIGNED_SHORT_STEP_BACKOFF); fi
    case ${HARMOSAIL_SIGNED_LOOP_POLICY:-resume} in
        legacy) ;;
        resume) flags+=(-DHARMOSAIL_SIGNED_LOOP_RESUME) ;;
        extend) flags+=(-DHARMOSAIL_SIGNED_LOOP_RESUME -DHARMOSAIL_SIGNED_LOOP_EXTEND) ;;
        *) echo "Unknown signed loop policy" >&2; exit 2 ;;
    esac
    if [[ ${HARMOSAIL_AOT_BENCH_TOGGLE:-0} == 1 ]]; then
        flags+=(-DHARMOSAIL_AOT_BENCH_TOGGLE)
        exports+=" harmosail_bench_page_hashes; harmosail_bench_verdict_slots; harmosail_bench_early_blocks; harmosail_bench_unsealed_heat; harmosail_bench_aot_budget; harmosail_bench_continuation_only; harmosail_bench_loop_quantum; harmosail_bench_resume_loop; harmosail_bench_retry_after_step; harmosail_bench_window_kib; harmosail_bench_resolve_targets; harmosail_bench_feature_absent_hints; harmosail_bench_sha512; harmosail_bench_cxx_runtime; harmosail_bench_skip_static_step; harmosail_bench_short_step_backoff;"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx ]]; then
        flags+=(-DHARMOSAIL_CXX_COUNTERS)
        exports+=" harmosail_bench_cxx_entries;"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == static-step-census || ${HARMOSAIL_AOT_TEST_COUNTERS:-0} == 1 ]]; then
        flags+=(-DHARMOSAIL_STATIC_STEP_COUNTERS)
        exports+=" harmosail_bench_step_bypasses;"
    fi
    case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
        aot-reprobe-*|reprobe-census)
            flags+=(-DHARMOSAIL_AOT_REPROBE)
            exports+=" harmosail_reprobe_interval; harmosail_reprobe_entry; harmosail_bench_reprobe_interval;"
            if [[ $HARMOSAIL_DECODER_EXPERIMENT == reprobe-census ]]; then flags+=(-DHARMOSAIL_REPROBE_CENSUS); fi ;;
    esac
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == branch-destinations ]]; then flags+=(-DHARMOSAIL_BRANCH_CENSUS); fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == cold-step-census ]]; then
        flags+=(-DHARMOSAIL_COLD_STEP_CENSUS)
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == decoder-pages ]]; then
        flags+=(-DHARMOSAIL_DECODE_PAGE_SAMPLES)
        exports+=" harmosail_bench_decoder_page;"
    fi
    pack=$(realpath "$HARMOSAIL_AOT_PACK")
    cp "$pack/blob.bin" "$build/debian-aot.bin"
    cp "$pack/step-classes.bin" "$build/step-classes.bin"
    cat > "$build/aot-blob.S" <<'ASM'
.section .text.harmosail_aot,"ax",%progbits
.balign 4096
.global harmosail_aot_blob
.hidden harmosail_aot_blob
// Running samples within this signed pack include the rewritten guest
// instructions and their entry, memory and exit thunks.
.type harmosail_signed_aot_execution,%function
harmosail_signed_aot_execution:
harmosail_aot_blob:
.incbin "debian-aot.bin"
.size harmosail_signed_aot_execution, .-harmosail_signed_aot_execution
.section .rodata.harmosail_aot_metrics,"a",%progbits
.global harmosail_step_classes
.hidden harmosail_step_classes
harmosail_step_classes:
.incbin "step-classes.bin"
.section .note.GNU-stack,"",%progbits
ASM
    (cd "$build" && "$assembler" "${target[@]}" -c aot-blob.S -o aot-blob.o)
    flags+=(-DHARMOSAIL_DEBIAN_AOT -I"$pack" -I"$root/kernel/uml/full/aot")
    sources+=("$root/kernel/uml/full/aot/page_entry.cpp")
    if [[ ${HARMOSAIL_AOT_TEST_COUNTERS:-0} == 1 ]]; then
        flags+=(-DHARMOSAIL_AOT_TEST_COUNTERS)
        exports+=" harmosail_test_resumed_loops;"
        if grep -qx '#define HARMOSAIL_BIND_DIRECT_PAGES 1' "$pack/aot-pages.inc"; then
            exports+=" harmosail_test_direct_bindings;"
        fi
        exports+=" harmosail_aot_test_cross_hits; harmosail_aot_test_stalled_steps; harmosail_aot_test_resolved_targets;"
    fi
    exports+=" harmosail_aot_bind_disk; harmosail_aot_enters;"
    if [[ -n ${3:-} ]]; then libs+=(-lohcrypto); else libs+=(-lcrypto); fi
fi
for src in cpu/arm64/gadgets/engine.S cpu/arm64/native_environment.S; do
    "$assembler" "${flags[@]}" "${target[@]}" -c "$src" -o "$build/$(basename "${src%.*}").o"
done
for src in "${sources[@]}"; do
    "${tools}clang++" -std=c++20 "${flags[@]}" -O3 -flto=thin -fvisibility=hidden -fvisibility-inlines-hidden "${target[@]}" -c "$src" -o "$build/$(basename "${src%.*}").o"
done
printf '{ global: %s local: *; };\n' "$exports" > "$build/exports"
"${tools}clang++" "${target[@]}" -O3 -flto=thin -fuse-ld=lld -shared -Wl,-z,defs,-z,noexecstack,-z,relro,-z,now,-soname,libharmosail_blocks.so \
    -Wl,--version-script="$build/exports" "$build"/*.o "${libs[@]}" -o "$output"
