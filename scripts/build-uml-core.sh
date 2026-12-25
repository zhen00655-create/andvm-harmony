#!/usr/bin/env bash
# Build the kernel side of the ARM64 UML port on an ARM64 Linux builder.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
upstream=$(cd "${1:?Kernarium checkout required}" && pwd)
linux=$(cd "${2:?Linux checkout required}" && pwd)
out=${3:?output directory required}
mkdir -p "$out"
out=$(cd "$out" && pwd)
line="$upstream/kernel/mainline-6.18"
# The caller supplies clean, disposable source checkouts.
[[ $(git -C "$upstream" rev-parse HEAD) == 9bda5e83127a1d56970eabe15f68be02083cfc22 ]]
source "$line/patches/metadata.env"
[[ $(git -C "$linux" rev-parse HEAD) == "$UML_KERNEL_UPSTREAM_COMMIT" ]]
[[ -z $(git -C "$linux" status --porcelain) ]]
series_paths=("$upstream/kernel/common/patches" "$line/patches/series")
if [[ ${4:-arm64} == x86-abi ]]; then
    x86="$line/slices/x86_64"
    source "$x86/patches/metadata.env"
    series_paths+=("$x86/patches/series")
elif [[ ${4:-arm64} != arm64 ]]; then
    echo "Unsupported UML kernel profile: $4" >&2
    exit 2
fi
for series in "${series_paths[@]}"; do
    while IFS=$'\t' read -r kind file; do
        case "$kind" in
            patch) git -C "$linux" apply --index --whitespace=nowarn "$series/$file" ;;
            ''|'#'*) ;;
            *) echo "Unknown patch record: $kind" >&2; exit 1 ;;
        esac
    done < "$series/series.tsv"
done
tree=$(git -C "$linux" write-tree)
[[ "$tree" == "$UML_KERNEL_FINAL_TREE" ]] || { echo "Unexpected patched tree $tree" >&2; exit 1; }
cp "$root/kernel/uml/Makefile-os-Harmony" "$linux/arch/um/"
git -C "$linux" apply "$root/kernel/uml/harmony-register-layout.patch"
cp -R "$root/kernel/uml/console" "$linux/arch/um/os-Harmony"
mkdir -p "$out/kbuild" "$out/artifact"
kmake=(make -C "$linux" O="$out/kbuild" ARCH=um SUBARCH=arm64 UML_HOST_OS=Harmony LLVM=1)
cat "$upstream/kernel/common/config/darwin-uml.fragment" "$line/config/mainline.fragment" > "$out/kbuild/.config"
if [[ ${4:-arm64} == x86-abi ]]; then
    cat "$x86/config/userspace.fragment" >> "$out/kbuild/.config"
    "${kmake[@]}" olddefconfig
    for config in UML_X86_64_USERSPACE_ONLY SYSCALL_USER_DISPATCH COMPAT PAGE_SIZE_4KB; do
        grep -qx "CONFIG_$config=y" "$out/kbuild/.config"
    done
    targets=(arch/um/kernel/um_arch.o arch/um/kernel/skas/syscall.o arch/arm64/um/x86_syscall_tables.o
             arch/arm64/um/x86_64_syscalls.o arch/arm64/um/x86_32_syscalls.o fs/binfmt_elf.o)
    "${kmake[@]}" -j"$(nproc)" "${targets[@]}"
    (
        cd "$out/kbuild"
        for object in "${targets[@]}"; do
            readelf -h "$object" | grep -q 'Machine:.*AArch64'
        done
        ld.lld -r "${targets[@]}" -o "$out/artifact/x86-abi.o"
        cp .config "$out/artifact/kernel.config"
    )
    llvm-nm --defined-only "$out/artifact/x86-abi.o" > "$out/artifact/abi-symbols.txt"
    for sym in linux_main load_elf_binary uml_x86_64_sys_call_table uml_x86_32_sys_call_table; do
        awk -v sym="$sym" '$NF == sym {found=1} END {exit !found}' "$out/artifact/abi-symbols.txt"
    done
    echo "upstream-tree=$tree" > "$out/artifact/source.txt"
    (cd "$out/artifact" && sha256sum x86-abi.o kernel.config abi-symbols.txt source.txt > SHA256SUMS)
    exit 0
fi
"${kmake[@]}" olddefconfig
targets=(arch/um/kernel/um_arch.o init/main.o kernel/printk/printk.o lib/cmdline.o)
console_objects=(arch/um/os-Harmony/console.o arch/um/os-Harmony/boot_format.o lib/ctype.o)
"${kmake[@]}" -j"$(nproc)" 'KCFLAGS=-ffunction-sections -fdata-sections' "${targets[@]}" "${console_objects[@]}"
(
    cd "$out/kbuild"
    ld.lld -r --gc-sections --wrap=vscnprintf -u harmosail_uml_check_console \
        kernel/printk/printk.o "${console_objects[@]}" -o "$out/artifact/early-console.o"
)
llvm-objcopy --strip-debug "$out/artifact/early-console.o"
cc "$root/tests/uml/console.c" "$out/artifact/early-console.o" -Wl,-z,defs -o "$out/test-console"
"$out/test-console"
for obj in "${targets[@]}"; do
    readelf -h "$out/kbuild/$obj" | grep -q 'Machine:.*AArch64'
    install -D "$out/kbuild/$obj" "$out/artifact/$obj"
done
for pair in 'arch/um/kernel/um_arch.o linux_main' 'init/main.o start_kernel' 'kernel/printk/printk.o _printk' 'lib/cmdline.o get_option'; do
    read -r obj sym <<< "$pair"
    llvm-nm --defined-only "$out/artifact/$obj" | awk -v sym="$sym" '$NF == sym {found=1} END {exit !found}'
done
cp "$out/kbuild/.config" "$out/artifact/kernel.config"
python3 "$upstream/kernel/common/abi/bridge_imports.py" --slice arm64 --print-expected > "$out/artifact/host-imports.txt"
printf '%s\n' "linux=$UML_KERNEL_UPSTREAM_COMMIT" "patched_tree=$tree" \
    "kernarium=$(git -C "$upstream" rev-parse HEAD)" "harmosail=$(git -C "$root" rev-parse HEAD)" \
    "busybox=1.36.1" "busybox_source_sha256=b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314" \
    "el0=$(git -C "$root/el0-source" rev-parse HEAD)" "libslirp=ce12dcddf710a71dc0de6450ec95edbadf8e9f66" "data_image=ext4-32MiB" "products=arm64-uml-native-shell,arm64-uml-boot-checkpoint" > "$out/artifact/source.txt"
"$root/scripts/build-uml-rootfs.sh" "$linux" "$out/rootfs"
echo 'e2fsprogs=1.47.3' >> "$out/artifact/source.txt"
sha256sum "$out/rootfs/e2fsprogs-1.47.3.tar.xz" | awk '{print "e2fsprogs_source_sha256=" $1}' >> "$out/artifact/source.txt"
"$root/scripts/build-uml-full.sh" "$linux" "$out"
"$root/scripts/build-uml-boot.sh" "$linux" "$out"
(cd "$out/artifact" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
