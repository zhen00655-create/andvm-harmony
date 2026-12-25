#!/usr/bin/env bash
# Build the unabridged ARM64 UML kernel. Use a separate Kbuild configuration
# and a source tree without the early-boot checkpoint patch.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
linux=$1
out=$2
build=$out/full-kbuild
dest=$out/artifact/full
mkdir -p "$build" "$dest"
git -C "$linux" apply "$root/kernel/uml/full/skas.patch"
printf '%s\n' 'USER_CFLAGS += -DUML_HOST_DARWIN -ffixed-x18 -D_GNU_SOURCE' >> "$linux/arch/um/Makefile-os-Harmony"
export HARMOSAIL_DUAL_CPU=${HARMOSAIL_DUAL_CPU:-1}
if [[ ${HARMOSAIL_CPUSET_PROFILE:-0} == 1 ]]; then HARMOSAIL_DUAL_CPU=0; fi
config=$out/full.fragment
if [[ -f "$root/kernel/uml/android/android-uml.config" ]]; then
    cp "$root/kernel/uml/android/android-uml.config" "$config"
else
    cp "$root/kernel/uml/full/kernel.fragment" "$config"
fi
if [[ ${HARMOSAIL_CPUSET_PROFILE:-0} == 1 ]]; then
    cat "$root/kernel/uml/android/services.fragment" >>"$config"
    # Import the same IPv4/v6, netfilter and virtual Wi-Fi settings as the
    # fixed Android release. Both ends are headings in its pinned fragment.
    sed -n '/^# --- Core networking /,/^# --- Android security policy /p' \
        "$root/upstream/kernel/mainline-6.18/config/android.fragment" >>"$config"
    sed -n '/^CONFIG_HIDRAW=y$/,/^CONFIG_HID_MICROSOFT=y$/p' \
        "$root/upstream/kernel/mainline-6.18/config/android.fragment" >>"$config"
    printf '%s\n' CONFIG_SMP=y CONFIG_NR_CPUS=2 CONFIG_CPUSETS_V1=y >>"$config"
fi
if [[ $HARMOSAIL_DUAL_CPU == 1 ]]; then
    printf '%s\n' CONFIG_SMP=y CONFIG_NR_CPUS=2 >>"$config"
    printf '%s\n' 'USER_CFLAGS += -DHARMOSAIL_DUAL_CPU=1' >>"$linux/arch/um/Makefile-os-Harmony"
fi
git -C "$linux" apply --unidiff-zero "$root/kernel/uml/full/park-cpu.patch"
printf 'CONFIG_INITRAMFS_SOURCE="%s"\n' "$out/rootfs/rootfs.cpio" >> "$config"
os="$linux/arch/um/os-Harmony"
cp -R "$linux/arch/um/os-Darwin/." "$os/"
git -C "$linux" apply --directory=arch/um "$root/kernel/uml/full/os.patch"
git -C "$linux" apply --directory=arch/um/kernel "$root/kernel/uml/full/layout.patch"
git -C "$linux" apply --unidiff-zero "$root/kernel/uml/full/physical-zone.patch"
git -C "$linux" apply "$root/kernel/uml/full/aperture.patch"
cp "$linux/arch/um/os-Linux/irq.c" "$os/irq.c"
git -C "$linux" apply --directory=arch/um/os-Harmony "$root/kernel/uml/full/irq.patch"
cp "$root/kernel/uml/full/port/"* "$os/"
git -C "$linux" apply --unidiff-zero "$root/kernel/uml/full/ubd.patch"
git -C "$linux" apply --unidiff-zero "$root/kernel/uml/full/starter-console.patch"
# The embedded UBD completes requests on its ordered Linux workqueue.
echo 'ubd-objs := ubd_kern.o' >> "$linux/arch/um/drivers/Makefile"
# Register Kernarium's Ethernet driver and expose only the opened UBD image.
echo 'obj-$(CONFIG_INET) += darwin_net_kern.o' >> "$linux/arch/um/drivers/Makefile"
git -C "$linux" apply --unidiff-zero --directory=arch/um/os-Harmony "$root/kernel/uml/full/disk-file.patch"
export KBUILD_BUILD_USER=harmosail KBUILD_BUILD_HOST=actions
kmake=(make -C "$linux" O="$build" ARCH=um SUBARCH=arm64 UML_HOST_OS=Harmony LLVM=1 KCFLAGS=-fPIC)
KCONFIG_ALLCONFIG="$config" "${kmake[@]}" allnoconfig
if [[ ${HARMOSAIL_CPUSET_PROFILE:-0} == 1 ]]; then
    for feature in CPUSETS_V1 TRACE_GPU_MEM MACVLAN VIRT_WIFI IP6_NF_FILTER NETFILTER_XT_MATCH_QUOTA2 NETFILTER_XT_TARGET_IDLETIMER_NL_MSG UHID HIDRAW HID_GENERIC HID_MICROSOFT HID_PLAYSTATION PLAYSTATION_FF; do
        grep -qx "CONFIG_$feature=y" "$build/.config" || { echo "Missing Android service dependency: $feature" >&2; exit 1; }
    done
fi
for feature in VMAP_STACK GNSS_KERNARIUM_VIRTIO SCHED_STACK_END_CHECK VIRTIO_VIDEO VIDEO_DEV VIRTIO_VSOCKETS PAGE_REPORTING BLK_CGROUP MEMCG_V1 SWAP ZRAM ZRAM_BACKEND_ZSTD BLK_DEV_DM DM_VERITY ANDROID_BINDER_IPC ANDROID_BINDERFS SUSPEND EROFS_FS BLK_DEV_LOOP FUSE_FS XFS_FS USER_NS CGROUP_BPF VETH NF_NAT NFT_NAT NF_TABLES_IPV4 NFT_COMPAT NETFILTER_XT_NAT IP_NF_NAT IP6_NF_FILTER SECURITY_SELINUX KERNARIUM_VIRTIO_BATTERY VIRTIO_INPUT INPUT_EVDEV SND_VIRTIO SSL VT_CONSOLE FRAMEBUFFER_CONSOLE DRM_VIRTIO_GPU FB_DEVICE DRM_FBDEV_EMULATION COMPAT_32BIT_TIME; do
    grep -qx "CONFIG_$feature=y" "$build/.config" || { echo "Missing guest kernel feature: $feature" >&2; exit 1; }
done
"${kmake[@]}" -j"$(nproc)" vmlinux_o init/version-timestamp.o
llvm-objcopy --strip-debug "$build/vmlinux.o" "$dest/vmlinux.o"
cp "$build/arch/um/kernel/vmlinux.lds" "$dest/kernel.lds"
cp "$build/.config" "$dest/kernel.config"
llvm-nm --defined-only "$dest/vmlinux.o" > "$dest/kernel-symbols.txt"
if [[ $HARMOSAIL_DUAL_CPU == 1 ]]; then
    llvm-objdump -dr --disassemble-symbols=harmosail_user_page_cached "$build/arch/um/os-Harmony/user_pages.o" > "$out/page-walker.asm"
    printf 'Direct carrier CPU lookup relocations in the dispatch-local page walker: '
    awk '/R_AARCH64_.*(CALL|JUMP).*uml_curr_cpu/ { n++ } END { print n+0 }' "$out/page-walker.asm"
fi
for symbol in linux_main start_kernel init_task setup_arch paging_init rest_init \
    schedule kernel_init kernel_execve load_elf_binary populate_rootfs; do
    grep -Eq "[[:space:]]$symbol$" "$dest/kernel-symbols.txt"
done
sdk=$dest/sdk
python3 "$root/scripts/export-uml-sdk.py" "$linux" "$build" "$sdk"
truncate -s 32M "$out/blank.ext4"
mke2fs -q -t ext4 -F -b 4096 -L harmosail-data -E lazy_itable_init=0,lazy_journal_init=0 "$out/blank.ext4"
python3 "$root/scripts/uml-disk-seed.py" "$out/blank.ext4" "$sdk/disk.seed"
"$root/scripts/build-uml-alpine.sh" "$out" "$sdk"
python3 "$root/scripts/export-uml-aarch32.py" "$root/upstream" "$sdk"
python3 "$root/scripts/export-uml-virtio.py" "$root/upstream" "$sdk"
vhost="$sdk/virtio"
for suite in connection_table_tests virtio_vsock_device_tests; do
    clang++ -O2 -std=c++20 -pthread -I"$vhost" -I"$vhost/platform" -I"$vhost/device/vhost_user" \
        -I"$vhost/device/vsock" -I"$root/upstream/tests/unit/require" \
        "$root/upstream/tests/unit/vsock/$suite.cpp" \
        "$vhost/device/vsock/"{connection_table,endpoint,host_events,virtio_vsock_device}.cpp -o "$out/$suite"
    "$out/$suite" >"$dest/vsock-$suite.txt"
done
fixtures="$root/upstream/tests/unit"
clang++ -O2 -std=c++20 -pthread -I"$vhost" -I"$vhost/platform" -I"$vhost/device/vhost_user" \
    -I"$vhost/device/audio" -I"$fixtures/require" "$fixtures/audio/microphone_tests.cpp" \
    "$vhost/device/audio/"{microphone_capture_source,microphone_switch,virtio_sound_device,null_playback_sink}.cpp \
    -o "$out/microphone-tests"
"$out/microphone-tests"
for suite in virtio_video_tests virtio_video_encoder_tests; do
    clang++ -O2 -std=c++20 -pthread -include deque -I"$vhost" -I"$vhost/platform" \
        -I"$vhost/device/vhost_user" -I"$vhost/device/video" -I"$fixtures/require" -I"$fixtures/scratch" \
        -I"$root/upstream/tests/support/video" \
        "$fixtures/video/$suite.cpp" "$fixtures/scratch/scratch_directory.cpp" \
        "$vhost/device/video/"*.cpp "$vhost/device/vhost_user/shared_memory_regions.cpp" "$vhost/backing.cpp" \
        "$root/tests/video/linux-encoder-platform.cpp" -o "$out/$suite"
    "$out/$suite" >>"$dest/video-protocol.txt" 2>&1
    echo "$suite passed on the ARM64 host" >>"$dest/video-protocol.txt"
done
mkdir -p "$out/v4l2-fixtures"
clang++ -std=c++20 -Os -s -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$root/upstream/tests/integration/video" "$root/tests/video/guest-decode.cpp" -o "$out/v4l2-fixtures/guest-decode"
clang++ -std=c++20 -Os -s -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$root/upstream/tests/integration/video" "$root/tests/video/guest-encode.cpp" -o "$dest/video-encode.elf"
cp "$root/upstream/tests/support/video/"{h264-baseline,hevc-main}.{bin,raw} "$out/v4l2-fixtures/"
tar -czf "$dest/video-test.tar.gz" -C "$out/v4l2-fixtures" .
"$root/scripts/build-uml-network.sh" "$sdk" "$out" "$root/upstream"
python3 "$root/scripts/uml-dso-layout.py" "$build/arch/um/kernel/vmlinux.lds" "$sdk/kernel.lds"
"$root/scripts/prepare-uml-el0.sh" "$sdk"
python3 "$root/scripts/prepare-kernarium-blocks.py" "$root/upstream" "$sdk/blocks"
# Exercise two concurrent decoder entries before starting the single-vCPU guest.
(
    cd "$sdk"
    flags=(-O2 -fPIC -ffunction-sections -fdata-sections -Iel0 -Iel0/core -Isrc/arch/um/os-Harmony)
    clang "${flags[@]}" -Dsystrace_svc=unused_systrace_svc -Dg_trace=unused_trace \
        -c el0/core/cpu.c -o "$out/el0-test-cpu.o"
    clang "${flags[@]}" -pthread -Wl,--gc-sections "$root/tests/uml/full/el0-parallel.c" \
        el0/core/{decode,exec_fpsimd}.c el0/{execute,predecode}.c "$out/el0-test-cpu.o" -lm -o "$out/el0-parallel"
    "$out/el0-parallel" > "$dest/el0-parallel.txt"
)
python3 "$root/scripts/link-uml-target.py" "$sdk" "$out/libharmosail_linux.so"
llvm-nm -D --defined-only "$out/libharmosail_linux.so" | awk '$NF == "harmosail_set_desktop_requested" { seen=1 } END { exit !seen }'
for suite in nmea_writer_tests virtio_gnss_device_tests; do
    clang++ -O2 -std=c++20 -pthread -I"$fixtures/require" -I"$vhost" -I"$vhost/platform" \
        -I"$vhost/device/gnss" -I"$vhost/device/vhost_user" "$fixtures/gnss/$suite.cpp" \
        -L"$out" -Wl,-rpath,"$out" -lharmosail_virtio -o "$out/$suite"
    "$out/$suite" >> "$dest/gnss-tests.txt"
done
cc -I"$root/kernel/uml/full/port" "$root/tests/uml/full/runner.c" -ldl -o "$out/run-full"
if [[ $HARMOSAIL_DUAL_CPU == 1 ]]; then
    llvm-nm -D --defined-only "$out/libharmosail_linux.so" | awk '$NF == "harmosail_secondary_cpu_us" { seen=1 } END { exit !seen }'
    grep -qx CONFIG_SMP=y "$build/.config"
    grep -qx CONFIG_NR_CPUS=2 "$build/.config"
    musl-gcc -Os -s -static "$root/tests/uml/full/affinity.c" -o "$out/affinity"
    mkdir -p "$out/smp-data"
    HARMOSAIL_DATA_DIR="$out/smp-data" HARMOSAIL_AFFINITY="$out/affinity" \
        python3 "$root/tests/uml/full/shell.py" "$out/run-full" "$out/libharmosail_linux.so" "$dest/smp-console.txt"
fi
# The product runtime accepts only the complete engine. Run its lifecycle and
# graphics accounting checks against that same backend, not the legacy harness.
python3 "$root/scripts/compile-complete-kernarium.py" "$root/upstream" "$out/kernarium-linux" --linux-runner
HARMOSAIL_COMPLETE_BACKEND="$out/kernarium-linux" \
    python3 "$root/scripts/link-uml-target.py" "$sdk" "$out/pure/libharmosail_linux.so"
python3 "$root/scripts/check-kernarium-link.py" "$out/pure/libharmosail_linux.so"
c++ -std=c++17 -pthread -I"$root/native/runtime" "$root/native/runtime/uml_terminal.cpp" \
    "$root/tests/uml/full/session-statistics.cpp" -ldl -o "$out/session-statistics"
(
    disks=$(mktemp -d "$out/statistics-data.XXXXXX")
    trap 'rm -r "$disks"' EXIT
    musl-gcc -Os -s -static -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
        "$root/tests/uml/full/fb-scanout.c" -o "$out/fb-scanout-static"
    gzip -cn "$out/fb-scanout-static" | base64 -w 1024 >"$out/fb-scanout.b64"
    probe=()
    if [[ -f ${HARMOSAIL_VIRGL_PREFIX:-}/share/licenses/venus-protocol/COPYING ]]; then
        musl-gcc -Os -s -static -I"$HARMOSAIL_VIRGL_PREFIX/include" -I/usr/include/libdrm \
            -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
            "$root/tests/uml/full/graphics-memory.c" -o "$out/graphics-memory-static"
        gzip -cn "$out/graphics-memory-static" | base64 -w 1024 >"$out/graphics-memory.b64"
        probe=("$out/graphics-memory.b64")
    fi
    LD_LIBRARY_PATH="$out/pure${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$out/session-statistics" "$disks" "$out/fb-scanout.b64" "${probe[@]}" | tee "$dest/session-statistics.txt"
    if [[ $HARMOSAIL_DUAL_CPU == 1 ]]; then
        # Reopen the previous disk with fresh carriers and device threads. A
        # cold framebuffer update must succeed before adding the second load.
        LD_LIBRARY_PATH="$out/pure${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$out/session-statistics" "$disks" "$out/fb-scanout.b64" | tee "$dest/smp-scanout-reopen.txt"
    fi
)
mkdir -p "$out/shell-data"
HARMOSAIL_DATA_DIR="$out/shell-data" python3 "$root/tests/uml/full/shell.py" "$out/run-full" "$out/libharmosail_linux.so" "$dest/console.txt"
clang --target=armv7-linux-gnueabihf -nostdlib -static -fuse-ld=lld -Wl,-e,_start \
    "$root/tests/uml/full/armv7.S" -o "$dest/armv7-test.elf"
musl-gcc -Os -s -static -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
    "$root/tests/uml/full/audio.c" -o "$dest/audio-test.elf"
musl-gcc -Os -s -static -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
    "$root/tests/uml/full/binder.c" -o "$dest/binder-test.elf"
musl-gcc -Os -s -static -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
    "$root/tests/uml/full/vsock.c" -o "$dest/vsock-test.elf"
# Compact glibc executables for the Debian serial test on the phone.
mkdir -p "$out/debian-cpu"
for name in debug-stop user-memory; do
    cc -O2 -s "$root/tests/uml/full/$name.c" -o "$out/debian-cpu/$name"
done
tar -czf "$dest/debian-cpu.tar.gz" -C "$out/debian-cpu" debug-stop user-memory
cc -O2 -s -static "$root/tests/uml/full/debug-stop.c" -o "$dest/debug-stop.elf"
cc -O2 -s -static "$root/tests/uml/full/user-memory.c" -o "$dest/user-memory.elf"
cc -O2 -s -static -I/usr/include/libdrm "$root/tests/uml/full/kms.c" -ldrm -o "$dest/kms-test.elf"
if [[ -n ${HARMOSAIL_VIRGL_PREFIX:-} ]]; then
    musl-gcc -Os -s -static -I"$HARMOSAIL_VIRGL_PREFIX/include" -I/usr/include/libdrm \
        -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
        "$root/tests/uml/full/virgl.c" -o "$dest/virgl-test.elf"
fi
if [[ -f ${HARMOSAIL_VIRGL_PREFIX:-}/share/licenses/venus-protocol/COPYING ]]; then
    cc -Os -s "$root/tests/uml/full/venus-memory.c" -lvulkan -o "$dest/venus-memory.elf"
    cc -Os -s -I"$HARMOSAIL_VIRGL_PREFIX/include" -I/usr/include/libdrm \
        "$root/tests/uml/full/graphics-memory.c" -o "$dest/graphics-memory.elf"
    cc -O2 -s -static -DHARMOSAIL_TEST_SCANOUT_BLOB -I"$HARMOSAIL_VIRGL_PREFIX/include" -I/usr/include/libdrm \
        "$root/tests/uml/full/kms.c" -ldrm -o "$dest/kms-blob-test.elf"
    cc -Os -s -Wl,--gc-sections -DHARMOSAIL_TEST_SCANOUT_BLOB -I"$HARMOSAIL_VIRGL_PREFIX/include" -I/usr/include/libdrm \
        "$root/tests/uml/full/kms.c" -Wl,-Bstatic -ldrm -Wl,-Bdynamic -o "$out/kms-blob-debian"
    gzip -cn "$out/kms-blob-debian" >"$dest/kms-blob-debian.gz"
    musl-gcc -Os -s -static -I"$HARMOSAIL_VIRGL_PREFIX/include" -I/usr/include/libdrm \
        -idirafter /usr/include -idirafter "/usr/include/$(cc -dumpmachine)" \
        "$root/tests/uml/full/venus.c" -o "$dest/venus-test.elf"
fi
HARMOSAIL_DATA_DIR="$out/shell-data" HARMOSAIL_TEST_BATTERY=1 python3 "$root/tests/uml/full/devices.py" "$out/run-full" "$out/libharmosail_linux.so" "$dest"
HARMOSAIL_DATA_DIR="$out/shell-data" python3 "$root/tests/uml/full/ram-reclaim.py" \
    "$out/run-full" "$out/libharmosail_linux.so" "$dest/ram-reclaim.txt"
git -C "$linux" apply --unidiff-zero -R "$root/kernel/uml/full/physical-zone.patch"
git -C "$linux" apply -R --directory=arch/um/kernel "$root/kernel/uml/full/layout.patch"
git -C "$linux" apply -R "$root/kernel/uml/full/skas.patch"
cp "$root/kernel/uml/Makefile-os-Harmony" "$linux/arch/um/"
cp "$root/kernel/uml/console/Makefile" "$linux/arch/um/os-Harmony/Makefile"
