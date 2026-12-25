// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/string.h>
#include <linux/fs.h>

static bool deferred;
static int requested;
static int capture_allowed;
void harmosail_set_capture_allowed(int value);
void harmosail_set_capture_allowed(int value)
{
    WRITE_ONCE(capture_allowed, !!value);
}
static ssize_t read_capture(struct file *file, char __user *buf, size_t n, loff_t *pos)
{
    return simple_read_from_buffer(buf, n, pos, READ_ONCE(capture_allowed) ? "1\n" : "0\n", 2);
}
static const struct proc_ops capture_ops = { .proc_read = read_capture };


static int __init defer_plasma(char *value)
{
	deferred = !strcmp(value, "on-demand");
	return 1;
}
__setup("harmosail_desktop=", defer_plasma);

/* Called from the HarmonyOS view thread. Linux tasks and the scheduler are
 * accessed exclusively by the carrier threads. */
void harmosail_set_desktop_requested(int value);
void harmosail_set_desktop_requested(int value)
{
	WRITE_ONCE(requested, value);
}

static ssize_t await_desktop(struct file *file, char __user *buf, size_t n, loff_t *pos)
{
	if (!n || *pos >= 2)
		return 0;
	while (!READ_ONCE(requested))
		if (msleep_interruptible(500))
			return -ERESTARTSYS;
	return simple_read_from_buffer(buf, n, pos, "1\n", 2);
}

static const struct proc_ops desktop_ops = { .proc_read = await_desktop };

static int __init register_desktop_request(void)
{
	if (!proc_create("harmosail_capture_allowed", 0444, NULL, &capture_ops)) return -ENOMEM;
	if (deferred && !proc_create("harmosail_desktop_request", 0444, NULL, &desktop_ops))
		return -ENOMEM;
	return 0;
}
late_initcall(register_desktop_request);
