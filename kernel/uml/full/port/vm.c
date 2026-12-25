// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>
#include "bridge.h"
#include "host.h"
#include "code_stamp.h"
#include "device_region.h"
#ifdef CONFIG_SMP
#include <smp.h>
#include "el0_epoch.h"
#endif

static void wait_for_el0_readers(void)
{
#ifdef CONFIG_SMP
	harmosail_el0_synchronize(uml_curr_cpu());
#endif
}

extern char __harmosail_window_begin[], __harmosail_window_end[];
static int valid_span(void *address, unsigned long size)
{
	uintptr_t p = (uintptr_t)address, end = (uintptr_t)__harmosail_window_end;
	return size && !(p & 4095) && !(size & 4095) &&
		p >= (uintptr_t)__harmosail_window_begin && p <= end && size <= end - p;
}

int darwin_uml_vm_map(void *p, int fd, unsigned long long off, unsigned long len,
		      int prot, int code, int writable)
{
	(void)code; (void)writable;
	if (!valid_span(p, len)) { errno = EINVAL; return -1; }
	/* The signed image contains all native kernel code. Guest pages are data. */
	return mmap(p, len, prot & (PROT_READ | PROT_WRITE), MAP_FIXED | MAP_SHARED,
		    fd, off) == MAP_FAILED ? -1 : 0;
}
int harmosail_device_view_fits(int fd, unsigned long long off, unsigned long len)
{
	off_t size = harmosail_device_region_size(fd);
	return size >= 0 && off <= (uint64_t)size && len <= (uint64_t)size - off;
}

/* The returned view is private to the page walker and has no execute access. */
void *harmosail_map_device_view(int fd, unsigned long long off, unsigned long len)
{
	void *p = harmosail_device_region_map(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, off);
	return p == MAP_FAILED ? NULL : p;
}
void harmosail_unmap_device_view(void *view, unsigned long len)
{
	if (view) {
		wait_for_el0_readers();
		munmap(view, len);
	}
}
int darwin_uml_vm_protect(void *p, unsigned long len, int prot)
{
	if (!valid_span(p, len)) { errno = EINVAL; return -1; }
	return mprotect(p, len, prot & (PROT_READ | PROT_WRITE));
}
int darwin_uml_vm_unmap(void *p, unsigned long len)
{
	if (!valid_span(p, len)) { errno = EINVAL; return -1; }
	return mmap(p, len, PROT_NONE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)
		== MAP_FAILED ? -1 : 0;
}
int darwin_uml_vm_drop(void *p, unsigned long len)
{
	if (!valid_span(p, len)) { errno = EINVAL; return -1; }
	return madvise(p, len, MADV_DONTNEED);
}
int darwin_uml_physmem_release(unsigned long long off, unsigned long long len)
{
	/* Linux's page-reporting driver has isolated this entire free range
	 * from the allocator. Punch it from the session's private RAM file.
	 * Existing shared mappings then fault zero pages on first use. */
	struct stat st;
	int fd = harmosail_ram_fd();
	if (fstat(fd, &st)) return -1;
	if (!len || ((off | len) & 4095) || off > (uint64_t)st.st_size ||
	    len > (uint64_t)st.st_size - off) {
		errno = EINVAL;
		return -1;
	}
	harmosail_forget_frames(fd, off, len);
	wait_for_el0_readers();
	return fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t)off, (off_t)len);
}
int darwin_uml_physmem_commit(unsigned long long off, unsigned long long len)
{
	/* The entire sparse backing file remains available over a session. */
	(void)off; (void)len; return 0;
}

int darwin_uml_open(const char *path, int flags, int mode)
{
	(void)mode;
	int fd = harmosail_disk_for_path(path);
	if (fd >= 0 && !(flags & (O_TRUNC | O_CREAT)))
		return fcntl(fd, F_DUPFD_CLOEXEC, 0);
	errno = ENOENT; return -1;
}

/* EL0 reads PTEs directly. Local translations expire when the decoder
 * returns. Linux invalidations wait for sibling readers of obsolete PTEs. */
int darwin_uml_vm_map_generation(unsigned long gen, void *addr, int fd, unsigned long long off,
				 unsigned long len, int prot, int code, int writable)
{
    int immutable = code == 3 && !writable && (prot & PROT_EXEC) && !(prot & PROT_WRITE);
    if (harmosail_map_code(gen, (unsigned long)addr, fd, off, len, immutable))
        wait_for_el0_readers();
    return 0;
}
int darwin_uml_vm_unmap_generation(unsigned long gen, void *addr, unsigned long len)
{
	harmosail_unmap_code(gen, (unsigned long)addr, len);
	wait_for_el0_readers();
	return 0;
}
int darwin_uml_vm_activate(unsigned long gen) { return 0; }
int darwin_uml_vm_batch_begin(unsigned long gen) { return 0; }
int darwin_uml_vm_batch_end(void) { return 0; }
int darwin_uml_vm_walker_lock(unsigned long gen) { return 0; }
int darwin_uml_vm_walker_unlock(unsigned long gen) { return 0; }
int darwin_uml_vm_destroy(unsigned long gen)
{
	harmosail_forget_space(gen);
	wait_for_el0_readers();
	return 0;
}
int darwin_uml_vm_flush_generation(unsigned long gen)
{
	harmosail_forget_space(gen);
	wait_for_el0_readers();
	return 0;
}
int darwin_uml_vm_invalidate_code(unsigned long gen, unsigned long va, unsigned long len) {
    harmosail_revoke_code();
    wait_for_el0_readers();
    return 0;
}
int darwin_uml_vm_invalidate_code_frame(unsigned long gen, unsigned long va, unsigned long len,
					int fd, unsigned long long off) {
    if (fd < 0 || (off & 4095) || !len || len > 4096 - (va & 4095))
        harmosail_revoke_code();
    else
        harmosail_forget_frames(fd, off, 4096);
    wait_for_el0_readers();
    return 0;
}
int darwin_uml_vm_sync_from_backing(unsigned long va) { return 0; }
int darwin_uml_vm_sync_from_buffer(unsigned long va, const void *buf, unsigned long len) { return 0; }
int darwin_uml_vm_discard_if_stale(unsigned long va, int fd, unsigned long long off) { return 0; }
extern void *harmosail_user_page(unsigned long address, int access);
int darwin_uml_vm_retry_fault(unsigned long va, int exec, int write)
{
	return harmosail_user_page(va, exec ? 2 : write) != NULL;
}

#include <sys/ioctl.h>
int darwin_uml_fcntl(int fd, int cmd, long arg) { return fcntl(fd, cmd, arg); }
int darwin_uml_ioctl(int fd, unsigned long cmd, void *arg) { return ioctl(fd, cmd, arg); }
int darwin_uml_close(int fd) { return close(fd); }
