#!/usr/bin/env python3
"""Link the GitHub-built kernel and target-libc host services into a native DSO."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import json
import os
import shutil
import subprocess
import sys
import tempfile


def tool(path):
    path = Path(path)
    if os.name == 'nt' and not path.exists() and Path(str(path) + '.exe').is_file():
        return str(path) + '.exe'
    return str(path)


def link(sdk, output, ndk, engine_only=False, reuse_devices=False, mixed_dispatch=False):
    def run(args):
        proc = subprocess.run([str(x) for x in args], cwd=sdk, stderr=subprocess.PIPE, text=True)
        if proc.returncode:
            raise RuntimeError(proc.stderr)
    base = [os.getenv('CC', 'clang')]
    objects = []
    if ndk:
        base = [tool(ndk / 'llvm/bin/clang'), '--target=aarch64-linux-ohos',
                '--sysroot=' + str(ndk / 'sysroot')]
    syscall_census = os.getenv('HARMOSAIL_DECODER_EXPERIMENT') == 'syscall-census' and not ndk and not engine_only
    train = os.getenv('HARMOSAIL_TRAIN_DECODER') == '1'
    profile = os.getenv('HARMOSAIL_DECODER_PROFDATA')
    if (train or profile) and (ndk or engine_only or (train and profile)):
        raise ValueError('Decoder PGO requires a Linux training or evaluation ELF')
    common = [*base, '-fPIC', '-O2', '-ffixed-x18', '-mno-outline-atomics',
              '-ffunction-sections', '-fdata-sections']
    output.parent.mkdir(parents=True, exist_ok=True)
    full = os.getenv('HARMOSAIL_COMPLETE_BACKEND')
    if full and (engine_only or mixed_dispatch):
        raise ValueError('Full execution backend requires the complete kernel link')
    blocks = not full and not engine_only and (sdk/'blocks').is_dir()
    use_mix = (blocks or mixed_dispatch) and not (sdk / 'el0/interpreter-only').exists()
    if blocks and not reuse_devices:
        subprocess.run(['bash', Path(__file__).with_name('build-kernarium-blocks.sh'), sdk/'blocks',
                        output.with_name('libharmosail_blocks.so'), *([ndk] if ndk else [])], check=True)
    devices = not engine_only and (sdk/'net').is_dir()
    if devices and not reuse_devices:
        subprocess.run([sys.executable, Path(__file__).with_name('link-uml-network.py'), sdk,
                        output.with_name('libharmosail_net.so'), *([ndk] if ndk else [])], check=True)
    virtio = not engine_only and (sdk/'virtio').is_dir()
    if virtio and not reuse_devices:
        subprocess.run([sys.executable, Path(__file__).with_name('link-uml-virtio.py'), sdk,
                        output.with_name('libharmosail_virtio.so'), *(['--ndk', ndk] if ndk else [])], check=True)
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        jobs = []
        host_units = [] if engine_only else json.loads((sdk / 'host.json').read_text())
        for i, unit in enumerate(host_units):
            obj = tmp / f'host-{i}.o'
            host_flags = (['-DHARMOSAIL_BENCH_LSE'] if unit['source'].endswith('/carrier.c')
                          and os.getenv('HARMOSAIL_COMPARE_LSE') == '1' else [])
            if full and unit['source'].endswith('/vm.c'):
                # Only the guest mappings move to the backend. Native kernel mappings stay here.
                vm_hooks = ('map_generation', 'unmap_generation', 'flush_generation', 'activate',
                            'destroy', 'batch_begin', 'batch_end', 'walker_lock', 'walker_unlock',
                            'invalidate_code', 'invalidate_code_frame', 'discard_if_stale',
                            'retry_fault', 'sync_from_buffer')
                host_flags.extend(f'-Ddarwin_uml_vm_{n}=harmosail_legacy_vm_{n}' for n in vm_hooks)
            if unit['source'].endswith('/code_stamp.c'):
                experiment = os.getenv('HARMOSAIL_DECODER_EXPERIMENT')
                if experiment in ('frame-census', 'frame-census-ways', 'frame-census-bindings'):
                    host_flags.append('-DHARMOSAIL_STAMP_CENSUS')
                if experiment in ('frame-ways', 'frame-census-ways', 'binding-ways', 'frame-census-bindings'):
                    host_flags.append('-DHARMOSAIL_ASSOCIATIVE_FRAMES')
                if experiment in ('binding-ways', 'frame-census-bindings'):
                    host_flags.append('-DHARMOSAIL_ASSOCIATIVE_BINDINGS')
            jobs.append([*common, *host_flags, '-fno-builtin', '-fno-strict-aliasing', '-funsigned-char',
                         '-include', 'src/include/linux/compiler_types.h', '-Wno-unused-command-line-argument', *unit['flags'],
                         '-c', unit['source'], '-o', obj])
            objects.append(obj)
        engine = []
        units = ['core/cpu', 'core/decode', 'core/exec_fpsimd', 'execute']
        if (sdk/'el0/predecode.c').is_file():
            units.append('predecode')
        if full:
            units = []
            obj = tmp / 'full-entry.o'
            source = Path(__file__).resolve().parents[1] / 'native/kernarium-full/kernel_entry.c'
            jobs.append([*common, '-c', source, '-o', obj])
            engine.append(obj)
        for unit in units:
            name = Path(unit).name
            obj = tmp / (name + '.o')
            flags = ['-Dsystrace_svc=unused_systrace_svc','-Dg_trace=unused_trace'] if name == 'cpu' else []
            # Optimize the dispatch loop together with its fixed-width guest memory
            # helpers. Keep the kernel, devices and the AArch32 engine as native objects.
            if blocks and name == 'predecode' and not ndk and (os.getenv('HARMOSAIL_CPU_PROFILE') == '1' or
                                                                os.getenv('HARMOSAIL_INTERPRETER_WORK') == '1'):
                flags.append('-DHARMOSAIL_COUNT_DISPATCH')
            if name == 'execute' and os.getenv('HARMOSAIL_CPU_PROFILE') == '1':
                flags.append('-DHARMOSAIL_GUEST_PC_PROFILE')
            if use_mix and name in ('predecode', 'execute'):
                flags.append('-DHARMOSAIL_KERNARIUM_BLOCKS')
            if name == 'execute' and syscall_census:
                flags.append('-Ddarwin_uml_enter_guest=harmosail_measured_guest')
            if name == 'execute' and (sdk / 'el0/exclusive-loops').is_file():
                flags.append('-DHARMOSAIL_ATOMIC_LOOPS')
            if name in ('predecode', 'execute') and (sdk / 'el0/optimized-codegen').exists():
                flags.append('-O3')
            if name in ('predecode', 'execute'):
                if train:
                    flags.append('-fprofile-instr-generate')
                elif profile:
                    flags += ['-fprofile-instr-use=' + profile, '-Werror=profile-instr-out-of-date',
                              '-Werror=profile-instr-unprofiled']
                flags += ['-flto', '-fvisibility=hidden']
                if not ndk and os.getenv('HARMOSAIL_DECODER_PROFILE') == '1':
                    flags.append('-gline-tables-only')
            jobs.append([*common, '-Iel0', '-Iel0/core', '-Isrc/arch/um/os-Harmony', *flags, '-c',
                         'el0/' + unit + '.c', '-o', obj])
            engine.append(obj)
        if syscall_census:
            census = Path(__file__).resolve().parents[1] / 'tests/uml/full/syscall-census.c'
            obj = tmp / 'syscall-census.o'
            jobs.append([*common, '-Isrc/arch/um/os-Harmony', '-c', census, '-o', obj])
            engine.append(obj)
        if not full and (sdk/'aarch32').is_dir():
            sources = [sdk/'aarch32/execute.cpp', *sorted((sdk/'aarch32/cpu/arm64/aarch32').glob('*.cpp'))]
            for source in sources:
                obj = tmp / ('a32-' + source.stem + '.o')
                flags = ['-std=c++20', '-fno-rtti', '-fno-exceptions', '-DUML_A32_LIBRARY_EXIT_COUNTERS=0',
                         '-DDARWIN_UML_GUEST_PAGE_SIZE=4096', '-Iaarch32', '-Iel0', '-Isrc/arch/um/os-Harmony']
                if source != sdk/'aarch32/execute.cpp':
                    flags.append('-march=armv8-a+crypto+fp16')
                jobs.append([*common, *flags, '-c', source, '-o', obj])
                engine.append(obj)
        with ThreadPoolExecutor(max_workers=min(os.cpu_count() or 2, 8)) as pool:
            list(pool.map(run, jobs))
        ld = tool(ndk / 'llvm/bin/ld.lld') if ndk else 'ld.lld'
        roots = ['-u', 'harmosail_a32_hwcap'] if not full and (sdk/'aarch32').is_dir() else []
        if os.getenv('HARMOSAIL_LOAD_FUSION_COUNTS') == '1':
            roots += ['-u', 'harmosail_bench_load_fusion']
        if syscall_census:
            roots += ['-u', 'harmosail_count_syscall']
        run([ld, '-r', '--gc-sections', '-u', 'darwin_uml_enter_guest', *roots, *engine, '-o', tmp/'el0.o'])
        if engine_only:
            shutil.copyfile(tmp/'el0.o', output)
            return
        device_objects = []
        seed = tmp/'disk.S'
        sources = [('harmosail_seed', 'disk.seed')]
        if (sdk/'root.seed').is_file():
            sources.append(('harmosail_root', 'root.seed'))
        if (sdk/'android-data.seed').is_file():
            sources.extend([('harmosail_android_data', 'android-data.seed'),
                            ('harmosail_android_args', 'android-command-line')])
        seed.write_text('.section .rodata,"a"\n' + ''.join(
            f'.global {label}_begin,{label}_end\n{label}_begin:\n.incbin "{name}"\n{label}_end:\n'
            for label, name in sources))
        run([*base, '-c', seed, '-o', tmp/'disk.o'])
        device_objects = [tmp/'disk.o']
        if (output.parent/'libharmosail_net.so').is_file():
            device_objects.extend(['-L'+str(output.parent), '-lharmosail_net', '-Wl,-rpath,$ORIGIN'])
        if full:
            name = 'libharmosail_kernarium_full.so'
            shutil.copyfile(Path(full) / name, output.parent / name)
            device_objects.extend(['-L' + str(output.parent), '-lharmosail_kernarium_full', '-Wl,-rpath,$ORIGIN'])
        if blocks:
            device_objects.extend(['-L'+str(output.parent), '-lharmosail_blocks', '-Wl,-rpath,$ORIGIN'])
        if virtio:
            device_objects.append('-lharmosail_virtio')
        identity = tmp / 'backend.c'
        identity.write_text('const char *harmosail_user_backend(void) { return "' +
                            ('kernarium' if full else 'mixed') + '"; }\n')
        run([*common, '-c', identity, '-o', tmp/'backend.o'])
        objects.append(tmp/'backend.o')
        script = tmp / 'backend.lds'
        script.write_text((sdk / 'kernel.lds').read_text().replace(
            'global: harmosail_native_run;',
            'global: harmosail_native_run; harmosail_user_backend; harmosail_set_aot_enabled;'))
        if os.getenv('HARMOSAIL_LOAD_FUSION_COUNTS') == '1':
            layout = script.read_text()
            anchor = 'global: harmosail_native_run;'
            if layout.count(anchor) != 1:
                raise ValueError('Cannot locate the ELF export list for the diagnostic kernel')
            script = tmp / 'diagnostic.lds'
            script.write_text(layout.replace(anchor, anchor + ' harmosail_bench_load_fusion;'))
        if syscall_census:
            layout = script.read_text()
            anchor = 'global: harmosail_native_run;'
            if layout.count(anchor) != 1: raise ValueError('Missing synthetic syscall census exports')
            script = tmp / 'syscalls.lds'
            script.write_text(layout.replace(anchor, anchor + ' harmosail_count_syscall;'))
        training_objects = []
        if train:
            # A UML guest may terminate without running host atexit handlers.
            # The serial phase observer requests a snapshot once help finishes.
            dump = tmp / 'dump.c'
            dump.write_text('extern void __llvm_profile_set_filename(const char *);\n'
                            'extern int __llvm_profile_write_file(void);\n'
                            'int harmosail_dump_decoder_profile(const char *path) {\n'
                            '  __llvm_profile_set_filename(path); return __llvm_profile_write_file();\n}\n')
            run([*common, '-c', dump, '-o', tmp/'dump.o'])
            training_objects = [tmp/'dump.o', '-fprofile-instr-generate']
            layout = script.read_text()
            anchor = 'global: harmosail_native_run;'
            if layout.count(anchor) != 1:
                raise ValueError('Cannot locate the training ELF export list')
            script = tmp / 'train.lds'
            script.write_text(layout.replace(anchor, anchor + ' harmosail_dump_decoder_profile;'))
        run([*base, '-fuse-ld=lld', '-shared' , '-nostartfiles', f'-Wl,-T,{script}',
             '-Wl,-Bsymbolic,-z,defs,-z,relro,-z,now,-z,noexecstack,--wrap=exit',
             '-Wl,-soname,' + output.name, 'kernel.o', *objects, tmp/'el0.o', *device_objects,
             *(['-lc++_shared' if ndk else '-lstdc++'] if roots else []),
             *training_objects, '-lm', *([] if ndk else ['-latomic']), '-o', tmp/'linked.so'])
        shutil.copyfile(tmp/'linked.so', output)


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('sdk', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--ndk', type=Path)
    p.add_argument('--engine-only', action='store_true', help='emit the target relocatable EL0 engine')
    p.add_argument('--reuse-devices', action='store_true',
                   help='link to verified device and engine DSOs already beside the output')
    p.add_argument('--mixed-dispatch', action='store_true', help='test the production block handoff in an engine-only object')
    a = p.parse_args()
    if a.mixed_dispatch and not a.engine_only:
        p.error('--mixed-dispatch requires --engine-only')
    link(a.sdk.resolve(), a.output.resolve(), a.ndk.resolve() if a.ndk else None, a.engine_only, a.reuse_devices, a.mixed_dispatch)
