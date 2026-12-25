// SPDX-License-Identifier: GPL-2.0-only
#include <linux/earlycpio.h>
#include <linux/elf.h>
#include <linux/initrd.h>
#include <linux/printk.h>
#include <linux/string.h>

int harmosail_inspect_rootfs(void);

/* The same built-in archive is input to Linux's rootfs initcall later in boot. */
int harmosail_inspect_rootfs(void)
{
	struct cpio_data init, shell;
	Elf64_Ehdr header;
	static const char shebang[] = "#!/bin/sh\n";

	init = find_cpio_data("init", __initramfs_start, __initramfs_size, NULL);
	shell = find_cpio_data("bin/busybox", __initramfs_start, __initramfs_size, NULL);
	if (!init.data || init.name[0] || init.size < sizeof(shebang) - 1 ||
	    memcmp(init.data, shebang, sizeof(shebang) - 1) ||
	    !shell.data || shell.name[0] || shell.size < sizeof(header))
		return -ENOEXEC;
	memcpy(&header, shell.data, sizeof(header));
	if (memcmp(header.e_ident, ELFMAG, SELFMAG) ||
	    header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_ident[EI_DATA] != ELFDATA2LSB ||
	    header.e_machine != EM_AARCH64 || header.e_type != ET_EXEC)
		return -ENOEXEC;
	pr_info("HarmoSail initramfs: /init and AArch64 /bin/busybox, %lu bytes\n",
		__initramfs_size);
	return 0;
}
