#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build an isolated full upstream non-JIT candidate; never substitute the hybrid bridge."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

parser=argparse.ArgumentParser()
parser.add_argument('upstream',type=Path);parser.add_argument('output',type=Path)
target_group = parser.add_mutually_exclusive_group(required=True)
target_group.add_argument('--ndk', type=Path)
target_group.add_argument('--linux-runner', action='store_true')
a=parser.parse_args();up=a.upstream.resolve();out=a.output.resolve();out.mkdir(parents=True,exist_ok=True)
assert subprocess.check_output(['git','-C',str(up),'rev-parse','HEAD'],text=True).strip()=='9bda5e83127a1d56970eabe15f68be02083cfc22'
stage=out/'source'
for name in ('cpu','memory','platform','include','runtime'):
    shutil.copytree(up/'darwin'/name,stage/name,dirs_exist_ok=True)
shutil.copyfile(up/'kernel/common/abi/uml_tlb_sync_ranges.h', stage/'include/uml_tlb_sync_ranges.h')
generated=stage/'generated';generated.mkdir(exist_ok=True)
engine=stage/'cpu/arm64/gadgets/engine'
subprocess.run([sys.executable,str(engine/'generate_streaming.py'),'--loader',str(up/'tools/arm64-tests/sme_encoding_table.py'),
 '--table',str(stage/'cpu/arm64/detail/sme_encodings.hpp'),'--assembly',str(generated/'streaming_generated.inc'),
 '--memory-assembly',str(generated/'streaming_memory.inc'),'--header',str(generated/'streaming_forms.hpp')],check=True)
subprocess.run([sys.executable,str(engine/'generate_a32.py'),'--table',str(stage/'cpu/arm64/aarch32/a32_encodings.hpp'),
 '--assembly',str(generated/'a32_generated.inc'),'--header',str(generated/'a32_forms.hpp')],check=True)
# Preserve the A32 bank and complete upstream executor. Only object-format syntax changes.
for path in [stage/'cpu/arm64/gadgets/engine.S',stage/'cpu/arm64/native_environment.S',*engine.glob('*.inc'),*generated.glob('*.inc')]:
    text=path.read_text()
    text=re.sub(r'__TEXT,__(\w+),regular,pure_instructions',r'.text.kernarium.\1,"ax",%progbits',text)
    text=re.sub(r'__DATA_CONST,__(\w+)',r'.data.rel.ro.kernarium.\1,"aw",%progbits',text)
    text=text.replace('#define CSYM(symbol) _##symbol','#define CSYM(symbol) symbol')
    text=re.sub(r'(?<!\w)_uml_arm64_','uml_arm64_',text).replace('.private_extern ','.hidden ')
    text=text.replace(r'.globl _\name',r'.globl \name').replace(r'b _\symbol',r'b \symbol')
    text=re.sub(r'^_\\name:',lambda _: r'\name:',text,flags=re.M)
    # The complete A32 and SME banks put the shared illegal exit beyond CBZ's
    # 1 MiB range. The inverted local branch and B preserve NZCV and registers.
    text = re.sub(r'(?m)^(\s*)cbz (w[09]), CSYM\(uml_arm64_gadget_illegal\)$',
                  r'\1cbnz \2, 991f\n\1b CSYM(uml_arm64_gadget_illegal)\n991:', text)
    path.write_text(text)
# Port only the standard-library allocator and host mutex dependencies.
compat=Path(__file__).resolve().parents[1]/'native/kernarium-full'
shutil.copytree(compat,stage/'compat',dirs_exist_ok=True)
for path in [*stage.rglob('*.hpp'),*stage.rglob('*.cpp')]:
    text=path.read_text().replace('<memory_resource>','"compat/memory_resource.hpp"')
    text=text.replace('std::pmr::','::harmosail::pmr::')
    text=text.replace('<os/lock.h>','"compat/host_mutex.hpp"')
    text=text.replace('os_unfair_lock_lock(&lock_)','lock_.lock()').replace('os_unfair_lock_unlock(&lock_)','lock_.unlock()')
    text=text.replace('os_unfair_lock lock_ = OS_UNFAIR_LOCK_INIT','::harmosail::HostMutex lock_')
    path.write_text(text)
# libc++ 15/Clang 15 compatibility; retain upstream object ownership and atomics.
executor=stage/'cpu/arm64/gadgets/executor.cpp';text=executor.read_text()
text='#include "compat/atomic_ref.hpp"\n'+text.replace('std::atomic_ref<','::harmosail::AtomicRef<')
text=text.replace('auto [links, sites] = space.marks();','auto marks = space.marks(); auto &links = marks.first; auto &sites = marks.second;')
text=text.replace('struct SlabDelete final {','struct SlabDelete final {\n SlabDelete() noexcept : heap{nullptr} {}\n explicit SlabDelete(::uml::memory::DomainHeap *p) noexcept : heap{p} {}')
text=text.replace('GadgetExecutor::GadgetExecutor(arm64::gadgets::BuildOptions build_options)',
'GadgetExecutor::SmeModeCache::SmeModeCache() = default;\nGadgetExecutor::SmeModeCache::~SmeModeCache() = default;\nGadgetExecutor::GadgetExecutor(arm64::gadgets::BuildOptions build_options)')
executor.write_text(text)
header=stage/'cpu/arm64/gadgets/executor.hpp';text=header.read_text()
text=text.replace('struct SmeModeCache final {','struct SmeModeCache final {\n SmeModeCache(); ~SmeModeCache();')
header.write_text(text)
# Darwin VM tags are diagnostic annotations, not mapping semantics. Keep the
# reservation, fixed submapping and protection operations unchanged on OHOS.
heap=stage/'memory/domain_heap.cpp';s=heap.read_text().replace('#include <TargetConditionals.h>','').replace('#include <mach/vm_statistics.h>','').replace('VM_MAKE_TAG(tag)','-1');heap.write_text(s)
# libstdc++ privately derives its deque implementation from this allocator.
if a.linux_runner:
    allocator = stage / 'memory/domain_heap.hpp'
    text = allocator.read_text()
    for name in ('DomainAllocator', 'ScratchAllocator'):
        text = text.replace(f'class {name} final', f'class {name}')
    allocator.write_text(text)
# Mach thread sampling is optional diagnostics, not instruction execution.
sampler=stage/'cpu/arm64/gadgets/guest_sampler.cpp'
sampler.write_text('''#include "guest_sampler.hpp"
namespace uml::cpu::arm64::gadgets::diagnostics {
GuestSamplingSlot *guest_sampling_register(const SampledExecutor &) noexcept { return nullptr; }
void guest_sampling_enter(GuestSamplingSlot &) noexcept {}
void guest_sampling_leave(GuestSamplingSlot &) noexcept {}
void guest_sampling_thread(GuestSamplingSlot &, const std::uint64_t *) noexcept {}
void guest_sampling_unregister(GuestSamplingSlot &) noexcept {}
}
''')
sources=list((stage/'cpu/arm64/gadgets').glob('*.cpp'))+list((stage/'cpu/arm64/gadgets/a32').glob('*.cpp'))
sources+=list((stage/'cpu/arm64/aarch32').glob('*.cpp'))
sources += [stage/('cpu/arm64/'+name+'.cpp') for name in ('tlb','fp_environment','floating_exception','memory_transfer','code_synchronization')]
sources += [stage/'cpu/arm64/detail/sm0_spill.cpp',stage/'memory/static_guest_memory.cpp',stage/'memory/domain_heap.cpp',
 stage/'memory/mmu/code_holders.cpp',stage/'memory/mmu/execution_gate.cpp',stage/'cpu/arm64/gadgets/engine.S',stage/'cpu/arm64/native_environment.S']
sources.extend(stage / name for name in (
    'memory/mmu/address_layout.cpp', 'memory/mmu/address_space.cpp',
    'memory/mmu/mapped_backing.cpp', 'compat/shared_backing_posix.cpp', 'compat/guest_entry.cpp', 'compat/guest_mmu.cpp',
))
sources=[p for p in sources if not p.name.endswith('_counters.cpp')]
assert all('jit/' not in str(p) and 'arm64emu' not in p.read_text() and 'pd_run' not in p.read_text() for p in sources)
flags=['-std=c++20','-O2','-fPIC','-ffixed-x18','-DUML_AOT=0','-DUML_GADGET_EXECUTION_HISTOGRAM=0','-DUML_GADGET_CACHE_CENSUS=0',
 '-DUML_GADGET_CACHE_SLOTS=32768','-DUML_GADGET_RESIDENT_GENERATIONS=4','-DUML_GADGET_BLOCK_INSTRUCTIONS=64',
 '-DDARWIN_UML_NATIVE_ADDRESS_START=0','-DDARWIN_UML_NATIVE_ADDRESS_END=0', '-DDARWIN_UML_GUEST_PAGE_SIZE=4096','-DDARWIN_UML_GUEST_PAGE_SHIFT=12','-DDARWIN_UML_GUEST_ADDRESS_LIMIT=0x0000800000000000ULL','-DUML_A32_LIBRARY_EXIT_COUNTERS=0','-DUML_MEMORY_COUNT_AUDIT=0','-DUML_MEMORY_ALLOCATION_TESTING=0',
 '-D_LIBCPP_ENABLE_EXPERIMENTAL','-DTARGET_OS_IPHONE=0','-I'+str(stage),'-I'+str(stage/'include'),'-I'+str(generated)]
compiler = a.ndk / 'llvm/bin/clang++' if a.ndk else 'clang++'
target = ['--target=aarch64-linux-ohos', '--sysroot=' + str(a.ndk/'sysroot')] if a.ndk else []
objects=out/'objects';objects.mkdir(exist_ok=True)
def compile(source):
    name=str(source.relative_to(stage)).replace('/','_');obj=objects/(name+'.o')
    if source.suffix=='.S':cmd=[os.getenv('HARMOSAIL_BLOCK_ASSEMBLER', 'clang'),*target,*[x for x in flags if not x.startswith('-std=')]]
    else:cmd=[str(compiler),*target,*flags]
    if source.name in ('semantics_crypto.cpp','semantics_armv8_float.cpp','semantics_vector_float.cpp','semantics_neon_integer.cpp'):
        cmd += ['-march=armv8.2-a+fp16+crypto']
    p=subprocess.run([*cmd,'-c',str(source),'-o',str(obj)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
    (out/(name+'.log')).write_text(p.stdout)
    return dict(source=str(source.relative_to(stage)),success=p.returncode==0,object=str(obj.relative_to(out)))
with ThreadPoolExecutor(max_workers=4) as pool:results=list(pool.map(compile,sources))
report=dict(upstream='9bda5e83127a1d56970eabe15f68be02083cfc22',aot=False,jit=False,arm64emu_fallback=False,
 complete_execution_adapter=True,aarch32_sources=True,compiled=sum(r['success'] for r in results),total=len(results),sources=results,
 kernel_integration_verified=False,debian_boot_verified=False)
if all(r['success'] for r in results):
    command=[str(compiler),*target,'-shared','-Wl,-soname,libharmosail_kernarium_full.so','-Wl,-z,defs','-Wl,-Map='+str(out/'link.map'),
             *[str(out/r['object']) for r in results],'-lm','-pthread','-o',str(out/'libharmosail_kernarium_full.so')]
    p=subprocess.run(command,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
    (out/'link.log').write_text(p.stdout);report['linked']=p.returncode==0
else:report['linked']=False
(out/'report.json').write_text(json.dumps(report,indent=2))
if not report['linked']:
    for result in results:
        if not result['success']:
            print((out / (result['source'].replace('/', '_') + '.log')).read_text(), file=sys.stderr)
    if (out / 'link.log').exists(): print((out / 'link.log').read_text(), file=sys.stderr)
if a.linux_runner and report['linked']:
    smoke = Path(__file__).resolve().parents[1] / 'tests/kernarium-full-execution.cpp'
    binary = out / 'check-kernarium'
    subprocess.run([compiler, *flags, str(smoke), '-L' + str(out),
                    '-lharmosail_kernarium_full', '-Wl,-rpath,$ORIGIN',
                    '-o', str(binary)], check=True)
    subprocess.run([binary], timeout=30, check=True)
# A compile inventory is a porting milestone, never a passed runtime comparison.
raise SystemExit(0 if report['linked'] else 1)
