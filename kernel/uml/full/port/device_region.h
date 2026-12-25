/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <errno.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Kernel-only and legacy device libraries can omit the native buffer provider. */
#if defined(__OHOS__) && !defined(HARMOSAIL_GPU_REGION_PROVIDER)
#define HARMOSAIL_OPTIONAL_REGION __attribute__((weak))
#else
#define HARMOSAIL_OPTIONAL_REGION
#endif
void harmosail_gpu_region_directory(const char *path) HARMOSAIL_OPTIONAL_REGION;
int harmosail_gpu_regions_ready(void) HARMOSAIL_OPTIONAL_REGION;
off_t harmosail_gpu_region_lookup(int token, int *backing) HARMOSAIL_OPTIONAL_REGION;
int harmosail_gpu_region_publish(int backing, off_t bytes) HARMOSAIL_OPTIONAL_REGION;
void harmosail_gpu_region_retain(int token) HARMOSAIL_OPTIONAL_REGION;
void harmosail_gpu_region_release(int token) HARMOSAIL_OPTIONAL_REGION;
#undef HARMOSAIL_OPTIONAL_REGION
#ifdef __cplusplus
}
#endif

/* Ordinary transport blobs still require a fixed-size writable descriptor. */
static inline off_t harmosail_shared_region_size(int fd)
{
#ifdef __OHOS__
	const int fixed = F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL;
	int flags = fcntl(fd, F_GETFL);
	int seals = fcntl(fd, F_GET_SEALS);
	if (flags < 0 || (flags & O_ACCMODE) != O_RDWR ||
	    seals < 0 || (seals & fixed) != fixed || (seals & F_SEAL_WRITE))
		return -1;
	off_t previous = lseek(fd, 0, SEEK_CUR);
	if (previous < 0)
		return -1;
	off_t size = lseek(fd, 0, SEEK_END);
	return lseek(fd, previous, SEEK_SET) == previous ? size : -1;
#else
	struct stat st;
	return fstat(fd, &st) == 0 ? st.st_size : -1;
#endif
}

static inline off_t harmosail_device_region_size(int fd)
{
#ifdef __OHOS__
	if (&harmosail_gpu_region_lookup) {
		off_t size = harmosail_gpu_region_lookup(fd, NULL);
		if (size >= 0) return size;
	}
#endif
	return harmosail_shared_region_size(fd);
}

/* A failed native lookup cannot turn an identity file into a shared buffer. */
static inline void *harmosail_device_region_map(void *address, size_t length, int prot,
                                             int flags, int fd, off_t offset)
{
	int backing = -1;
	off_t extent = -1;
#ifdef __OHOS__
	if (&harmosail_gpu_region_lookup)
		extent = harmosail_gpu_region_lookup(fd, &backing);
	if (extent >= 0 && backing < 0) return MAP_FAILED;
#endif
	if (extent < 0) extent = harmosail_shared_region_size(fd);
	void *view = MAP_FAILED;
	if (offset >= 0 && offset <= extent && length && length <= (size_t)(extent - offset) &&
		!(prot & ~(PROT_READ | PROT_WRITE))) {
		view = mmap(address, length, prot, flags, backing >= 0 ? backing : fd, offset);
	} else {
		errno = EINVAL;
	}
	if (backing >= 0) close(backing);
	return view;
}
