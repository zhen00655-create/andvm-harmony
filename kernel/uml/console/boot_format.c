// SPDX-License-Identifier: GPL-2.0-only
/*
 * The console-only link has no scheduler, symbols or pointer formatter yet.
 * Use Linux's freestanding boot formatter for this diagnostic. A full kernel
 * uses its ordinary lib/vsprintf.o and does not link this translation unit.
 */
#define vsnprintf harmosail_boot_vsnprintf
#define snprintf harmosail_boot_snprintf
#include "../../../drivers/firmware/efi/libstub/vsprintf.c"

int __wrap_vscnprintf(char *buf, size_t size, const char *fmt, va_list args);
int __wrap_vscnprintf(char *buf, size_t size, const char *fmt, va_list args)
{
	int length = harmosail_boot_vsnprintf(buf, size, fmt, args);

	if (!size || length < 0)
		return 0;
	return (size_t)length < size ? length : size - 1;
}
