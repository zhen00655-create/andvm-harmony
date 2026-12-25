#!/usr/bin/env python3
"""Build the in-process transport and Harmony device providers against the target libc."""
import argparse
import os
from pathlib import Path
import subprocess

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('sdk', type=Path)
p.add_argument('output', type=Path)
p.add_argument('--ndk', type=Path)
a = p.parse_args()
src = a.sdk.resolve()/'virtio'
cc = [os.environ.get('CXX', 'clang++')]
libs = []
if a.ndk:
    cc = [a.ndk/'llvm/bin/clang++', '--target=aarch64-linux-ohos', '--sysroot='+str(a.ndk/'sysroot')]
    libs.append('-lohbattery_info')
files = [*sorted((src/'device/vhost_user').glob('*.cpp')), src/'device/battery/virtio_battery_device.cpp',
         src/'backing.cpp', src/'battery.cpp']
if a.ndk and (src/'native_region.cpp').exists():
    files.append(src/'native_region.cpp')
if (src/'display.cpp').exists():
    files.extend([src/'display.cpp', src/'device/gpu/scanout_framebuffer.cpp'])
prefix = os.environ.get('HARMOSAIL_VIRGL_PREFIX')
if prefix:
    renderer = Path(prefix).resolve()
    cc.extend(['-DHARMOSAIL_VIRGL', '-I'+str(renderer/'include')])
    files.extend([src/'virgl_device.cpp', src/'virgl_host.cpp'])
    if a.ndk and (src/'desktop_surface.cpp').is_file():
        files.append(src/'desktop_surface.cpp')
        cc.append('-DHARMOSAIL_DESKTOP_SURFACE')
        libs.extend(['-lGLESv3', '-lnative_window', '-lhilog_ndk.z'])
    ledger = src/'device/gpu/context_memory_ledger.cpp'
    if ledger.is_file() and 'virgl_renderer_resource_get_storage_size' in (renderer/'include/virgl/virglrenderer.h').read_text():
        cc.append('-DHARMOSAIL_VIRGL_OWNERS')
        files.append(ledger)
    if (src/'venus_blobs.cpp').is_file():
        files.append(src/'venus_blobs.cpp')
        if (renderer/'share/licenses/venus-protocol/COPYING').is_file():
            cc.extend(['-DHARMOSAIL_VENUS', '-DVIRGL_RENDERER_UNSTABLE_APIS'])
            libs.append('-lvulkan')
            if a.ndk:
                libs.extend(['-lnative_window', '-lnative_buffer'])
    libs.extend([renderer/'lib/libvirglrenderer.a', renderer/'lib/libepoxy.a', '-lEGL', '-lm', '-ldl'])
if (src/'interaction_trace.cpp').is_file():
    files.append(src/'interaction_trace.cpp')
if (src/'touch.cpp').exists():
    files.extend([src/'touch.cpp', *sorted((src/'device/input/virtio').glob('*.cpp'))])
if (src/'vsock.cpp').exists():
    files.extend([src/'vsock.cpp', *sorted((src/'device/vsock').glob('*.cpp'))])
if (src/'video.cpp').exists():
    files.append(src/'video.cpp')
    if a.ndk:
        files.extend([*sorted((src/'device/video').glob('*.cpp')), *sorted((src/'video-codec').glob('*.cpp'))])
        cc.extend(['-Idevice/video', '-Ivideo-codec'])
        libs.extend(['-lnative_media_core', '-lnative_media_codecbase', '-lnative_media_vdec'])
        if (src/'video-codec/ohos_encoder.cpp').is_file():
            libs.append('-lnative_media_venc')
if (src/'gnss.cpp').exists():
    files.extend([src/'gnss.cpp', *sorted((src/'device/gnss').glob('*.cpp'))])
if (src/'audio.cpp').exists():
    files.extend([src/'audio.cpp', src/'audio_clock.cpp', *sorted((src/'device/audio').glob('*.cpp'))])
    if a.ndk:
        libs.extend(['-lohaudio', '-lhilog_ndk.z'])
        if (src/'microphone.cpp').is_file():
            files.append(src/'microphone.cpp')
            libs.append('-lability_access_control')
a.output.parent.mkdir(parents=True, exist_ok=True)
subprocess.run([*cc, '-std=c++20', '-O2', '-fPIC', '-shared', '-pthread', '-ffixed-x18',
                '-I.', '-Iplatform', '-Idevice/vhost_user', *files, *libs, '-Wl,-z,defs,-z,relro,-z,now',
                '-Wl,-soname,libharmosail_virtio.so', '-o', a.output.resolve()], cwd=src, check=True)
