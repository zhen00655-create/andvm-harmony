#!/usr/bin/env python3
"""Export the pinned Kernarium in-process vhost-user transport and host devices."""
from pathlib import Path
import shutil
import subprocess
import sys

upstream, sdk = map(Path, sys.argv[1:])
src = upstream/'darwin'
out = sdk/'virtio'
provider = Path(__file__).resolve().parents[1]/'kernel/uml/full/virtio'
input_files = [src/'device/input/virtio'/name for name in (
    'hardware_reports.cpp', 'hardware_reports.hpp',
    'held_input.cpp', 'held_input.hpp', 'hid_keyboard.cpp', 'hid_keyboard.hpp',
    'in_process_service.cpp', 'in_process_service.hpp', 'protocol.hpp', 'touchscreen.cpp',
    'touchscreen.hpp', 'virtio_input_device.cpp', 'virtio_input_device.hpp')]
audio_files = [src/'device/audio'/name for name in (
    'protocol.hpp', 'virtio_sound_device.hpp', 'virtio_sound_device.cpp', 'playback_sink.hpp',
    'capture_source.hpp', 'period_clock.hpp', 'silent_capture_source.cpp', 'null_playback_sink.cpp',
    'capture_ring.hpp', 'microphone_switch.cpp', 'microphone_switch.hpp',
    'microphone_capture_source.cpp', 'microphone_capture_source.hpp')]
video_files = [src/'device/video'/name for name in (
    'activity_log.hpp', 'raw_pitch.hpp', 'guest_buffers.hpp', 'guest_buffers.cpp',
    'video_capabilities.hpp', 'video_capabilities.cpp', 'virtio_video_device.hpp', 'virtio_video_device.cpp',
    'encoder_capabilities.hpp', 'encoder_capabilities.cpp', 'encoder_controls.hpp', 'encoder_controls.cpp',
    'virtio_video_encoder_device.hpp', 'virtio_video_encoder_device.cpp')]
gnss_files = [path for path in (src/'device/gnss').iterdir()
              if path.suffix in ('.cpp', '.hpp') and path.stem != 'synthetic_source']
for path in [*gnss_files, *audio_files, *input_files, *video_files, src/'platform/microphone_authorization.hpp',
             src/'platform/video_decoder.hpp', src/'platform/video_encoder.hpp', *(src/'device/vhost_user').glob('*.hpp'),
             *(src/'device/vhost_user').glob('*.cpp'),
             src/'device/battery/virtio_battery_device.cpp', src/'device/battery/virtio_battery_device.hpp',
             src/'device/battery/protocol.hpp', src/'device/gpu/protocol.hpp', src/'device/gpu/edid_timing.hpp',
             src/'device/gpu/context_memory_ledger.cpp', src/'device/gpu/context_memory_ledger.hpp',
             src/'device/gpu/scanout_framebuffer.cpp', src/'device/gpu/scanout_framebuffer.hpp', src/'memory/shared_backing.hpp',
             src/'platform/descriptor.hpp', src/'platform/guest_timer_mask.hpp', src/'platform/host_battery.hpp']:
    dest = out / path.relative_to(src)
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(path, dest)
capture = out/'device/audio/microphone_capture_source.cpp'
original_clock = 'return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);'
source = capture.read_text()
if source.count(original_clock) != 1:
    raise ValueError('Unexpected pinned microphone clock')
capture.write_text(source.replace(original_clock,
    'timespec now{};\n    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;\n'
    '    return std::uint64_t(now.tv_sec) * 1000000000ULL + now.tv_nsec;'))
# Upstream keeps its platform-independent EDID encoder in the GPU device
# translation unit along with the Darwin backend. Export only the encoder.
gpu_source = (src/'device/gpu/virtio_gpu_device.cpp').read_text()
begin = gpu_source.index('std::uint16_t physicalMillimeters(')
end = gpu_source.index('\n#if !UML_GPU_DEVICE_TESTING', begin)
encoder = gpu_source[begin:end]
if not encoder.rstrip().endswith('return edid;\n}'):
    raise ValueError('Unexpected pinned EDID encoder')
(out/'device/gpu/edid_encoder.hpp').write_text(
    '// SPDX-License-Identifier: GPL-2.0-or-later\n#pragma once\n'
    '#include "edid_timing.hpp"\n#include <string_view>\n'
    'namespace uml::gpu { namespace {\n' + encoder + '\n} }\n')
shutil.copyfile(upstream/'kernel/common/input/virtio_input_uml.h', out/'device/input/virtio/virtio_input_uml.h')
for name in ('virtio_video.h', 'virtio_video_v4l2_ids.h'):
    shutil.copyfile(upstream/'kernel/common/video'/name, out/'device/video'/name)
shutil.copyfile(provider/'video/wake_event.hpp', out/'device/video/wake_event.hpp')
codec = out/'video-codec'
codec.mkdir(exist_ok=True)
for name in ('video_encoder_bitstream.hpp', 'rbsp_writer.hpp', 'h264_stream.cpp', 'h264_stream.hpp',
             'hevc_stream.cpp', 'hevc_stream.hpp'):
    shutil.copyfile(src/'platform/apple'/name, codec/name)
for name in ('ohos_capabilities.cpp', 'ohos_decoder.cpp', 'ohos_encoder.cpp'):
    shutil.copyfile(provider/'video'/name, codec/name)
subprocess.run(['patch', '-p1', '-i', str(provider/'gnss/epoll.patch')], cwd=out, check=True)
subprocess.run(['patch', '-p1', '-i', str(provider/'video/eventfd.patch')], cwd=out, check=True)
subprocess.run(['patch', '-p1', '-i', str(provider/'video/encoder-epoll.patch')], cwd=out, check=True)
subprocess.run(['patch', '-p1', '-i', str(provider/'posix.patch')], cwd=out, check=True)
subprocess.run(['patch', '-p1', '-i', str(provider/'gpu-backing.patch')], cwd=out, check=True)
graphics = provider.parents[3]/'native/graphics'
shutil.copyfile(provider.parent/'port/device_region.h', out/'device_region.h')
for path in [*provider.glob('*.cpp'), *provider.glob('*.hpp'), graphics/'virgl_host.cpp', graphics/'virgl_host.hpp']:
    shutil.copyfile(path, out/path.name)

vsock = out/'device/vsock'
vsock.mkdir(parents=True, exist_ok=True)
for pair in ('connection_table', 'endpoint', 'in_process_service', 'virtio_vsock_device'):
    for suffix in ('.hpp', '.cpp'):
        shutil.copyfile(src/'device/vsock'/(pair+suffix), vsock/(pair+suffix))
shutil.copyfile(src/'device/vsock/protocol.hpp', vsock/'protocol.hpp')
for name in ('host_events.cpp', 'host_events.hpp'):
    shutil.copyfile(provider/'vsock'/name, vsock/name)
# Linux and Harmony use per-send suppression rather than SO_NOSIGPIPE.
device = vsock/'virtio_vsock_device.cpp'
contents = device.read_text()
for size in ('payload.size() - written', 'chunk.size() - connection.pendingOffset'):
    needle = size+');'
    if contents.count(needle) != 1:
        raise ValueError('Unexpected pinned Virtio vsock send operation')
    contents = contents.replace(needle, size+', MSG_NOSIGNAL);')
device.write_text(contents.replace('::write(', '::send('))
