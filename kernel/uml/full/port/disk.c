// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <limits.h>
#include <unistd.h>
#include "host.h"
#include "code_stamp.h"

extern const unsigned char harmosail_seed_begin[], harmosail_seed_end[];
extern const unsigned char harmosail_root_begin[], harmosail_root_end[];
extern const unsigned char harmosail_android_data_begin[] __attribute__((weak));
extern const unsigned char harmosail_android_data_end[] __attribute__((weak));
static int directory = -1;
static int starter_fd = -1;
enum { page_bytes = 4096 };
struct disk {
	const char *token, *image, *temporary;
	int fd;
	off_t size;
	const unsigned char *begin, *end;
};
static struct disk disks[] = {
	{"harmosail-data", "harmosail-data.ext4", ".harmosail-data.initializing", -1,
	 32L << 20, harmosail_seed_begin, harmosail_seed_end},
	{"harmosail-root", "harmosail-alpine.ext4", ".harmosail-root.initializing", -1,
	 256L << 20, harmosail_root_begin, harmosail_root_end},
};

enum { default_overlay_mib = 2 * 1024 };
static int migration_fd = -1;
static char overlay_name[192], overlay_temp[192];
static struct disk overlay = {"harmosail-overlay", overlay_name, overlay_temp, -1,
	256L << 20, harmosail_seed_begin, harmosail_seed_end};

static char android_name[192], android_temp[192];
static struct disk android_data = {"harmosail-android-data", android_name, android_temp, -1,
	4LL << 30, harmosail_android_data_begin, harmosail_android_data_end};

static int initialize(const struct disk *disk)
{
	int fd = disk->fd;
	if (ftruncate(fd, disk->size)) return -errno;
	for (const unsigned char *p = disk->begin; p < disk->end; p += 4 + page_bytes) {
		uint32_t page;
		if (disk->end - p < 4 + page_bytes) return -EINVAL;
		memcpy(&page, p, sizeof(page));
		if (page >= disk->size / page_bytes) return -EINVAL;
		ssize_t done = 0;
		while (done < page_bytes) {
			ssize_t n = pwrite(fd, p + 4 + done, page_bytes - done, (off_t)page * page_bytes + done);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return n ? -errno : -EIO;
			done += n;
		}
	}
	return fsync(fd) ? -errno : 0;
}

static int open_disk(struct disk *disk, unsigned root_mib)
{
	struct stat st;
	disk->fd = openat(directory, disk->image, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
	if (disk->fd < 0 && errno == ENOENT) {
		if (!disk->begin || !disk->end) return -ENOENT;
		if (unlinkat(directory, disk->temporary, 0) && errno != ENOENT) return -errno;
		disk->fd = openat(directory, disk->temporary, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
		if (disk->fd < 0) return -errno;
		int err = initialize(disk);
		if (err) return err;
		if (renameat(directory, disk->temporary, directory, disk->image) || fsync(directory)) return -errno;
	}
	if (disk->fd < 0 || fstat(disk->fd, &st)) return -errno;
	if (!S_ISREG(st.st_mode)) return -EINVAL;
	if (disk == &disks[0]) return st.st_size == disk->size ? 0 : -EINVAL;
	if (st.st_size < disk->size || st.st_size % page_bytes) return -EINVAL;
	off_t requested = (off_t)root_mib << 20;
	if (requested <= st.st_size) return 0;
	if (ftruncate(disk->fd, requested) || fsync(disk->fd)) return -errno;
	return 0;
}

static int check_gpt(int fd)
{
	char signature[8];
	struct stat st;
	if (fstat(fd, &st)) return -errno;
	if (!S_ISREG(st.st_mode) || st.st_size % 512 ||
	    pread(fd, signature, sizeof(signature), 512) != sizeof(signature) ||
	    memcmp(signature, "EFI PART", sizeof(signature)))
		return -EINVAL;
	return 0;
}

extern void harmosail_enable_block_reuse(int enabled) __attribute__((weak));
extern void harmosail_aot_bind_disk(int fd) __attribute__((weak));
static int aot_enabled = 1;
void harmosail_set_aot_enabled(int enabled) { aot_enabled = !!enabled; }

/* Opt-in disk migration. Only the selected GPT can be attached and the
 * guest sees a read-only device. The sealed image never contains private data. */
static int open_migration_source(void)
{
    char name[162];
    int marker = openat(directory, ".harmosail-migrate-source", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (marker < 0) return errno == ENOENT ? 0 : -errno;
    struct stat st;
    ssize_t length = fstat(marker, &st) || !S_ISREG(st.st_mode) ? -1 : read(marker, name, sizeof(name));
    close(marker);
    if (length < 20 || (size_t)length >= sizeof(name)) return -EINVAL;
    if (name[length-1] == '\n') --length;
    name[length] = 0;
    if (strncmp(name, "harmosail-vm-", 13) || strcmp(name + length - 4, ".img") ||
        strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != (size_t)length)
        return -EINVAL;
    migration_fd = openat(directory, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (migration_fd < 0) return -errno;
    int err = check_gpt(migration_fd);
    if (err) return err;
    if (fstat(migration_fd, &st)) return -errno;
    if (st.st_size > overlay.size) overlay.size = st.st_size;
    return 0;
}

static int open_starter(const char *image, unsigned root_mib)
{
	// Only names created in the app's imported-image directory are accepted.
	const char *prefix = "harmosail-vm-";
	size_t len = strlen(image);
	if (len < strlen(prefix) + 5 || len > 160 || strncmp(image, prefix, strlen(prefix)) ||
	    strspn(image, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != len)
		return -EINVAL;
	int layered = !strcmp(image + len - 6, ".erofs");
	int android = !strcmp(image + len - 8, ".android");
	if (!layered && !android && strcmp(image + len - 4, ".img")) return -EINVAL;
	starter_fd = openat(directory, image, (layered || android ? O_RDONLY : O_RDWR) | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (starter_fd < 0) return -errno;
	struct stat st;
	if (fstat(starter_fd, &st)) return -errno;
	if (!S_ISREG(st.st_mode) || st.st_size % 512) return -EINVAL;
	if (layered) {
		uint32_t magic;
		if (pread(starter_fd, &magic, sizeof(magic), 1024) != sizeof(magic) || magic != 0xe0f5e1e2)
			return -EINVAL;
		if (aot_enabled && harmosail_aot_bind_disk && faccessat(directory, ".harmosail-disable-aot", F_OK, 0) && errno == ENOENT)
			harmosail_aot_bind_disk(starter_fd);
		int reuse = faccessat(directory, ".harmosail-disable-code-cache", F_OK, 0) && errno == ENOENT;
		if (harmosail_enable_block_reuse) harmosail_enable_block_reuse(reuse);
		harmosail_track_immutable(1);
		snprintf(overlay_name, sizeof(overlay_name), "%s.state.ext4", image);
		snprintf(overlay_temp, sizeof(overlay_temp), ".%s.state.initializing", image);
		int err = open_migration_source();
		return err ? err : open_disk(&overlay, root_mib > default_overlay_mib ? root_mib : default_overlay_mib);
	}
	int err = check_gpt(starter_fd);
	if (err || !android) return err;
	snprintf(android_name, sizeof(android_name), "%s.userdata", image);
	snprintf(android_temp, sizeof(android_temp), ".%s.userdata.initializing", image);
	err = open_disk(&android_data, 0);
	return err ? err : check_gpt(android_data.fd);
}

int harmosail_disk_start(const char *dir, unsigned root_mib, const char *image)
{
	if (root_mib != 0 && root_mib != 1024 && root_mib != 2048 && root_mib != 4096 && root_mib != 8192) return -EINVAL;
	directory = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (directory < 0 || flock(directory, LOCK_EX | LOCK_NB)) return -errno;
	if (harmosail_aot_bind_disk) harmosail_aot_bind_disk(-1);
	harmosail_track_immutable(0);
	if (image && *image) {
		int err = open_starter(image, root_mib);
		if (err) return err;
	} else {
		for (size_t i = 0; i < sizeof(disks)/sizeof(*disks); ++i) {
			int err = open_disk(&disks[i], root_mib);
			if (err) return err;
		}
	}
	if (harmosail_space_monitor_enabled()) harmosail_marker_open(directory, image);
	return 0;
}

/* Sample the filesystem containing the live UBD image. A debug launch may
 * lower the measurement with the same private cache fixture as the boot guard. */
int harmosail_disk_free_mib(int test_limit)
{
	struct statvfs info;
	if (directory < 0 || fstatvfs(directory, &info) || !info.f_frsize) return -1;
	uint64_t mib = (info.f_bavail > UINT64_MAX / info.f_frsize ? UINT64_MAX :
		(uint64_t)info.f_bavail * info.f_frsize) >> 20;
	if (test_limit) {
		int fd = openat(directory, "../cache/harmosail-test-free-space-mib", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
		if (fd >= 0) {
			char buf[16];
			ssize_t count = read(fd, buf, sizeof(buf));
			close(fd);
			if (count > 0 && count < (ssize_t)sizeof(buf)) {
				buf[count] = 0;
				size_t digits = strspn(buf, "0123456789");
				if (digits && digits <= 9 && (buf[digits] == 0 || !strcmp(buf + digits, "\n"))) {
					unsigned long limit = strtoul(buf, NULL, 10);
					if (limit < mib) mib = limit;
				}
			}
		}
	}
	return mib > INT_MAX ? INT_MAX : (int)mib;
}

int harmosail_disk_for_path(const char *path)
{
	if (!strcmp(path, android_data.token)) return android_data.fd;
	if (!strcmp(path, "harmosail-migration-source")) return migration_fd;
	if (!strcmp(path, overlay.token)) return overlay.fd;
	if (!strcmp(path, "harmosail-starter")) return starter_fd;
	for (size_t i = 0; i < sizeof(disks)/sizeof(*disks); ++i)
		if (!strcmp(path, disks[i].token)) return disks[i].fd;
	return -1;
}

void harmosail_disk_close(void)
{
	if (android_data.fd >= 0) close(android_data.fd);
	android_data.fd = -1;
	if (migration_fd >= 0) close(migration_fd);
	migration_fd = -1;
	if (overlay.fd >= 0) close(overlay.fd);
	overlay.fd = -1;
	if (starter_fd >= 0) close(starter_fd);
	starter_fd = -1;
	for (size_t i = 0; i < sizeof(disks)/sizeof(*disks); ++i) {
		if (disks[i].fd >= 0) close(disks[i].fd);
		disks[i].fd = -1;
	}
	harmosail_marker_close();
	if (directory >= 0) close(directory);
	directory = -1;
}
