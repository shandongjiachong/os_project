#ifdef LAB5_COW_TEST
#include <vmm.h>
#include <pmm.h>
#include <kmalloc.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <error.h>

//lab5 challenge 2411259: test-only checks; no vulnerable copyout is exported.
static struct mm_struct *test_mm(void)
{
    struct mm_struct *mm = mm_create();
    struct Page *root = alloc_page();
    assert(mm != NULL && root != NULL);
    set_page_ref(root, 1);
    mm->pgdir = page2kva(root);
    memcpy(mm->pgdir, boot_pgdir_va, PGSIZE);
    return mm;
}

static void drop_mm(struct mm_struct *mm)
{
    exit_mmap(mm);
    free_page(kva2page(mm->pgdir));
    mm_destroy(mm);
}

static struct Page *mapped(struct mm_struct *mm, uintptr_t va)
{
    struct Page *p = get_page(mm->pgdir, va, NULL);
    assert(p != NULL);
    return p;
}

void check_cow(void)
{
    size_t before = nr_free_pages() * PGSIZE + kmalloc_free_bytes();
    struct mm_struct *parent = test_mm(), *child = test_mm();
    assert(mm_map(parent, UTEXT, 2 * PGSIZE, VM_READ | VM_WRITE, NULL) == 0);
    assert(mm_map(parent, UTEXT + 2 * PGSIZE, PGSIZE, VM_READ, NULL) == 0);
    // A writable VMA whose page is absent must still reject kernel writes.
    assert(mm_map(parent, UTEXT + 4 * PGSIZE, PGSIZE, VM_READ | VM_WRITE, NULL) == 0);
    for (int i = 0; i < 3; ++i)
    {
        struct Page *p = alloc_page();
        assert(p != NULL);
        memset(page2kva(p), 'A' + i, PGSIZE);
        assert(page_insert(parent->pgdir, p, UTEXT + i * PGSIZE,
                           PTE_U | PTE_R | ((i < 2) ? PTE_W : 0)) == 0);
    }
    assert(dup_mmap(child, parent) == 0);
    struct Page *shared = mapped(parent, UTEXT);
    pte_t *pp = get_pte(parent->pgdir, UTEXT, 0);
    pte_t *cp = get_pte(child->pgdir, UTEXT, 0);
    assert(shared == mapped(child, UTEXT) && page_ref(shared) == 2);
    assert((*pp & PTE_COW) && (*cp & PTE_COW) && !(*pp & PTE_W) && !(*cp & PTE_W));
    assert(!(get_pte(child->pgdir, UTEXT + 2 * PGSIZE, 0)[0] & PTE_COW));
    cprintf("[COW kernel] shared physical page and protected PTEs: PASS\n");

    // Force allocation failure, proving both mappings and refcounts survive.
    list_entry_t held;
    list_init(&held);
    struct Page *p;
    while ((p = alloc_page()) != NULL)
        list_add(&held, &p->page_link);
    pte_t saved = *cp;
    assert(cow_make_writable(child, UTEXT) == -E_NO_MEM);
    assert(*cp == saved && page_ref(shared) == 2);
    while (!list_empty(&held))
    {
        list_entry_t *entry = list_next(&held);
        list_del(entry);
        free_page(le2page(entry, page_link));
    }
    cprintf("[COW kernel] allocation-failure rollback: PASS\n");

    assert(cow_make_writable(child, UTEXT) == 0);
    assert(mapped(child, UTEXT) != shared && page_ref(shared) == 1);
    assert(*(char *)page2kva(mapped(child, UTEXT)) == 'A');
    size_t free_before = nr_free_pages();
    assert(cow_make_writable(parent, UTEXT) == 0);
    assert(mapped(parent, UTEXT) == shared && nr_free_pages() == free_before);
    assert((*pp & PTE_W) && !(*pp & PTE_COW));
    cprintf("[COW kernel] shared split and exclusive reuse: PASS\n");

    const char bytes[4] = {'1', '2', '3', '4'};
    assert(copy_to_user(child, (void *)(UTEXT + PGSIZE - 2), bytes, sizeof(bytes)));
    assert(((char *)page2kva(mapped(child, UTEXT)))[PGSIZE - 2] == '1');
    assert(((char *)page2kva(mapped(child, UTEXT + PGSIZE)))[0] == '3');
    assert(((char *)page2kva(mapped(parent, UTEXT)))[PGSIZE - 2] == 'A');
    assert(((char *)page2kva(mapped(parent, UTEXT + PGSIZE)))[0] == 'B');
    assert(!copy_to_user(child, (void *)(UTEXT + 4 * PGSIZE), bytes, 1));
    cprintf("[COW kernel] cross-page copyout and unmapped rejection: PASS\n");

    // Controlled Dirty-COW-like bypass: kernel aliases ignore user write bits.
    // This intentionally unsafe write exists only in this opt-in self-test.
    uintptr_t ro = UTEXT + 2 * PGSIZE;
    struct Page *backing = mapped(parent, ro);
    assert(backing == mapped(child, ro));
    *(volatile char *)page2kva(backing) = 'X';
    assert(*(char *)page2kva(mapped(child, ro)) == 'X');
    *(char *)page2kva(backing) = 'C';
    assert(cow_make_writable(child, ro) == -E_INVAL);
    assert(!copy_to_user(child, (void *)ro, bytes, 1));
    assert(*(char *)page2kva(backing) == 'C');
    cprintf("[COW kernel] unsafe alias bypass reproduced; safe copyout rejects it: PASS\n");

    // Interleave resolve, fork, write: an old successful check is insufficient.
    struct Page *cached = mapped(child, UTEXT);
    struct mm_struct *third = test_mm();
    assert(dup_mmap(third, child) == 0);
    *(char *)page2kva(cached) = 'Z';
    assert(*(char *)page2kva(mapped(third, UTEXT)) == 'Z');
    *(char *)page2kva(cached) = 'A';
    assert(copy_to_user(child, (void *)UTEXT, bytes, 1));
    assert(mapped(child, UTEXT) != cached);
    assert(*(char *)page2kva(mapped(third, UTEXT)) == 'A');
    cprintf("[COW kernel] stale-check interleaving and revalidation: PASS\n");

    drop_mm(third);
    drop_mm(child);
    drop_mm(parent);
    assert(before == nr_free_pages() * PGSIZE + kmalloc_free_bytes());
    cprintf("[COW kernel] reference counts and full cleanup: PASS\n");
}
#endif
