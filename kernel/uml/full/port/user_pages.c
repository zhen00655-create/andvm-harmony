// SPDX-License-Identifier: GPL-2.0-only
#include <linux/mm.h>
#include <linux/sched.h>
#include <as-layout.h>
#include <mem.h>

#ifdef CONFIG_SMP
/* This query reads the carrier's TLS and has no side effects. In this
 * non-scheduling translation unit, current, access_ok and TASK_SIZE may
 * expand to the same query several times in a single page-table walk. */
extern int uml_curr_cpu(void) __attribute__((pure));
#endif

int harmosail_live_backing(const void *live, unsigned long long *offset);
int harmosail_live_backing(const void *live, unsigned long long *offset)
{
    unsigned long address = (unsigned long)live;
    if ((address & ~PAGE_MASK) || address < uml_reserved || address >= high_physmem)
        return -1;
    return phys_mapping(address - uml_physmem, offset);
}
void *harmosail_user_page(unsigned long addr, int access);
void *harmosail_user_page_cached(void **dispatch_mm, unsigned long addr, int access);

/* The caller starts with a null cookie on every return from the Linux
 * scheduler to EL0. The task cannot change inside that bounded dispatch.
 * Only cache the task's mm. Read live PTEs and enforce access at each miss. */
void *harmosail_user_page_cached(void **dispatch_mm, unsigned long addr, int access)
{
	struct mm_struct *mm = *dispatch_mm;
	if (!mm) {
		mm = current->mm;
		*dispatch_mm = mm;
	}
	if (!mm || !access_ok((void __user *)addr, 1)) return NULL;
	pgd_t *pgd = pgd_offset(mm, addr);
	if (pgd_none(*pgd) || pgd_bad(*pgd)) return NULL;
	p4d_t *p4d = p4d_offset(pgd, addr);
	if (p4d_none(*p4d) || p4d_bad(*p4d)) return NULL;
	pud_t *pud = pud_offset(p4d, addr);
	if (pud_none(*pud) || pud_bad(*pud)) return NULL;
	pmd_t *pmd = pmd_offset(pud, addr);
	if (pmd_none(*pmd) || pmd_bad(*pmd)) return NULL;
	pte_t entry = ptep_get(pte_offset_kernel(pmd, addr));
	if (!pte_present(entry) || !pte_young(entry) || (access == 1 && !pte_dirty(entry)) ||
	    (access == 2 ? !pte_exec(entry) :
	    access == 1 ? !pte_write(entry) : !pte_read(entry))) return NULL;
	unsigned long phys = PFN_PHYS(pte_pfn(entry));
	if (phys < uml_reserved - uml_physmem)
		return NULL;
	if (phys >= high_physmem - uml_physmem) {
		void *view = access == 2 ? NULL : harmosail_device_page(phys);
		return view ? (char *)view + offset_in_page(addr) : NULL;
	}
	return (char *)__va(phys) + offset_in_page(addr);
}

void *harmosail_user_page(unsigned long addr, int access)
{
	void *mm = NULL;
	return harmosail_user_page_cached(&mm, addr, access);
}
