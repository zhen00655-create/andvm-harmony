// SPDX-License-Identifier: GPL-2.0-only
/* Keep fbcon from painting its cursor over the guest's framebuffer test. */
#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static unsigned char pixels[640 * 480 * 4];
int main(void)
{
	int tty = open("/dev/tty0", O_RDWR);
	int fb = open("/dev/fb0", O_RDWR);
	int original;
	if (tty < 0 || fb < 0 || ioctl(tty, KDGETMODE, &original) ||
	    ioctl(tty, KDSETMODE, KD_GRAPHICS)) {
		perror("acquire framebuffer VT");
		return 1;
	}
	int status = 1;
	memset(pixels, 'B', sizeof(pixels));
	for (size_t offset = 0; offset < sizeof(pixels);) {
		ssize_t n = write(fb, pixels + offset, sizeof(pixels) - offset);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { perror("write framebuffer"); goto release; }
		offset += n;
	}
	if (lseek(fb, 0, SEEK_SET) < 0) { perror("rewind framebuffer"); goto release; }
	for (size_t offset = 0; offset < sizeof(pixels);) {
		unsigned char sample[4096];
		ssize_t n = read(fb, sample, sizeof(sample));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0 || (size_t)n > sizeof(pixels) - offset ||
		    memcmp(sample, pixels + offset, (size_t)n)) {
			fprintf(stderr, "guest framebuffer mismatch at byte %zu\n", offset);
			goto release;
		}
		offset += n;
	}
	puts("screen-written");
	fflush(stdout);
	int c = getchar();
	status = c == '\n' ? 0 : 1;
release:
	if (ioctl(tty, KDSETMODE, original)) { perror("restore VT mode"); status = 1; }
	close(fb);
	close(tty);
	return status;
}
