// SPDX-License-Identifier: GPL-2.0-only
#include <linux/console.h>
#include <linux/printk.h>
#include <generated/utsrelease.h>

typedef void (*harmosail_console_write)(const char *data, unsigned int length);
static harmosail_console_write host_write;

static void write_console(struct console *con, const char *data, unsigned int length)
{
	host_write(data, length);
}

static struct console harmosail_boot_console = {
	.name = "harmosail",
	.flags = CON_BOOT,
	.index = -1,
	.write = write_console,
};

/* Called once at a time, before scheduling and before any other console exists. */
int harmosail_uml_check_console(unsigned int challenge, harmosail_console_write write);

int harmosail_uml_check_console(unsigned int challenge, harmosail_console_write write)
{
	if (!write || early_console)
		return -1;
	host_write = write;
	early_console = &harmosail_boot_console;
	early_printk("UML %s early console %08x\n", UTS_RELEASE, challenge);
	early_console = NULL;
	host_write = NULL;
	return 0;
}
