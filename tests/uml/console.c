// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int harmosail_uml_check_console(unsigned int, void (*)(const char *, unsigned int));
static char output[512];

static void collect(const char *data, unsigned int length)
{
	if (!length || length >= sizeof(output))
		abort();
	memcpy(output, data, length);
	output[length] = 0;
}

int main(void)
{
	const unsigned int values[] = {0xcafebabe, 0x1248};
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
		char suffix[32];
		snprintf(suffix, sizeof(suffix), "early console %08x\n", values[i]);
		output[0] = 0;
		if (harmosail_uml_check_console(values[i], collect) ||
		    strncmp(output, "UML 6.18.60", 11) || !strstr(output, suffix))
			return 1;
		fputs(output, stdout);
	}
	return 0;
}
