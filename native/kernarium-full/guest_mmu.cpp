// SPDX-License-Identifier: GPL-2.0-or-later
// Guest VM notifications for the complete software MMU. The native kernel
// window continues to use HarmoSail's POSIX mappings in port/vm.c.
#include "uml_darwin_static_mmu.h"
#include "uml_tlb_sync_ranges.h"
#include <cerrno>

extern "C" {
int darwin_uml_vm_map_generation(unsigned long g, void *addr, int fd, unsigned long long offset,
        unsigned long len, int prot, int code, int writable) {
    return darwin_uml_static_vm_map_generation(g, addr, fd, offset, len, prot, code, writable);
}
int darwin_uml_vm_unmap_generation(unsigned long g, void *addr, unsigned long len) {
    return darwin_uml_static_vm_unmap_generation(g, addr, len);
}
int darwin_uml_vm_flush_generation(unsigned long g) { return darwin_uml_static_vm_flush_generation(g); }
int darwin_uml_vm_activate(unsigned long g) { return darwin_uml_static_vm_activate(g); }
int darwin_uml_vm_destroy(unsigned long g) { return darwin_uml_static_vm_destroy(g); }
int darwin_uml_vm_batch_begin(unsigned long g) { return darwin_uml_static_vm_batch_begin(g); }
int darwin_uml_vm_batch_end() {
    const int rc = darwin_uml_static_vm_batch_end();
    return rc == -EAGAIN ? DARWIN_UML_VM_BATCH_REJECTED : rc;
}
int darwin_uml_vm_walker_lock(unsigned long g) { return darwin_uml_static_vm_walker_lock(g); }
int darwin_uml_vm_walker_unlock(unsigned long g) { return darwin_uml_static_vm_walker_unlock(g); }
int darwin_uml_vm_invalidate_code(unsigned long g, unsigned long addr, unsigned long len) {
    return darwin_uml_static_vm_invalidate_code_generation(g, addr, len);
}
int darwin_uml_vm_invalidate_code_frame(unsigned long g, unsigned long addr, unsigned long len,
        int fd, unsigned long long offset) {
    return darwin_uml_static_vm_invalidate_code_frame(g, addr, len, fd, offset);
}
int darwin_uml_vm_discard_if_stale(unsigned long addr, int fd, unsigned long long offset) {
    return darwin_uml_static_vm_discard_if_stale(addr, fd, offset);
}
int darwin_uml_vm_retry_fault(unsigned long addr, int exec, int write) {
    return darwin_uml_static_vm_retry_fault(addr, exec, write);
}
int darwin_uml_vm_sync_from_buffer(unsigned long addr, const void *data, unsigned long len) {
    return darwin_uml_static_vm_copy_kernel_write(addr, data, len);
}
}
