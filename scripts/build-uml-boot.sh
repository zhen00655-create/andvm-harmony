#!/usr/bin/env bash
# Called after the upstream tree and standard object build have been verified.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
linux=$1
out=$2
git -C "$linux" apply "$root/kernel/uml/boot-checkpoint.patch"
cp "$root/kernel/uml/bootstrap/"{boot.c,boot.h,rootfs.c} "$linux/arch/um/os-Harmony/"
printf '%s\n' 'obj-y += boot.o rootfs.o' >> "$linux/arch/um/os-Harmony/Makefile"
build="$out/boot-kbuild"
mkdir -p "$build"
cp "$out/rootfs/rootfs.cpio" "$out/artifact/rootfs.cpio"
cp "$out/kbuild/.config" "$build/.config"
"$linux/scripts/config" --file "$build/.config" --set-str INITRAMFS_SOURCE "$out/rootfs/rootfs.cpio" -e INITRAMFS_COMPRESSION_NONE
"$linux/scripts/config" --file "$build/.config" --set-val KERNEL_STACK_ORDER 6 -d SCHED_AUTOGROUP -d CGROUPS -d SMP -d DEBUG_KERNEL -d KALLSYMS -d BUILDID -d STACKPROTECTOR
make_boot=(make -C "$linux" O="$build" ARCH=um SUBARCH=arm64 UML_HOST_OS=Harmony LLVM=1 HARMOSAIL_BOOT_CHECKPOINT=1)
export KBUILD_BUILD_USER=harmosail KBUILD_BUILD_HOST=actions
"${make_boot[@]}" olddefconfig
objs=(arch/um/kernel/um_arch.o arch/um/kernel/physmem.o arch/um/os-Harmony/boot.o arch/um/os-Harmony/boot_format.o init/main.o init/version-timestamp.o kernel/printk/printk.o kernel/fork.o kernel/cpu.o lib/ctype.o lib/cmdline.o lib/vsprintf.o lib/kstrtox.o arch/um/os-Harmony/rootfs.o lib/earlycpio.o lib/string.o usr/initramfs_data.o)
"${make_boot[@]}" -j"$(nproc)" 'KCFLAGS=-DHARMOSAIL_BOOT_CHECKPOINT -ffunction-sections -fdata-sections -fPIC' "${objs[@]}"
(
 cd "$build"
 ld.lld -r --gc-sections -T "$root/kernel/uml/bootstrap/setup.ld" --wrap=exit --wrap=warn_slowpath_fmt --wrap=vprintk --wrap=vscnprintf \
    -u harmosail_enter -u harmosail_stack_bytes "${objs[@]}" -o "$out/artifact/uml-boot.o"
 llvm-objdump -dr --disassemble-symbols=harmosail_enter,linux_main,start_uml,start_kernel \
     "$out/artifact/uml-boot.o" > "$out/artifact/boot-calls.txt"
 for symbol in linux_main harmosail_setup_ram start_uml start_kernel boot_cpu_init _printk; do
     grep -Eq "R_AARCH64_(CALL|JUMP)26[[:space:]]+$symbol$" "$out/artifact/boot-calls.txt"
 done
 llvm-objcopy --keep-global-symbol=harmosail_enter --keep-global-symbol=harmosail_stack_bytes --strip-debug "$out/artifact/uml-boot.o"
 llvm-nm -u "$out/artifact/uml-boot.o"
)
cp "$build/.config" "$out/artifact/boot.config"

c++ -std=c++17 -pthread -I"$root/native/runtime" "$root/tests/uml/boot.cpp" \
    "$root/native/runtime/uml_boot.cpp" "$out/artifact/uml-boot.o" -o "$out/test-boot"
