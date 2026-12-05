#include <default_pmm.h>
#include <defs.h>
#include <error.h>
#include <kmalloc.h>
#include <memlayout.h>
#include <mmu.h>
#include <pmm.h>
#include <sbi.h>
#include <dtb.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>
#include <vmm.h>
#include <riscv.h>

// virtual address of physical page array
struct Page *pages;
// amount of physical memory (in pages)
size_t npage = 0;
// The kernel image is mapped at VA=KERNBASE and PA=info.base
uint_t va_pa_offset;
// memory starts at 0x80000000 in RISC-V
const size_t nbase = DRAM_BASE / PGSIZE;

// virtual address of boot-time page directory
pde_t *boot_pgdir_va = NULL;
// physical address of boot-time page directory
uintptr_t boot_pgdir_pa;

// physical memory management
const struct pmm_manager *pmm_manager;

static void check_alloc_page(void);
static void check_pgdir(void);
static void check_boot_pgdir(void);

// init_pmm_manager - initialize a pmm_manager instance
static void init_pmm_manager(void)
{
    pmm_manager = &default_pmm_manager;
    cprintf("memory management: %s\n", pmm_manager->name);
    pmm_manager->init();
}

// init_memmap - call pmm->init_memmap to build Page struct for free memory
static void init_memmap(struct Page *base, size_t n)
{
    pmm_manager->init_memmap(base, n);
}

// alloc_pages - call pmm->alloc_pages to allocate a continuous n*PAGESIZE
// memory
struct Page *alloc_pages(size_t n)
{
    struct Page *page = NULL;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        page = pmm_manager->alloc_pages(n);
    }
    local_intr_restore(intr_flag);
    return page;
}

// free_pages - call pmm->free_pages to free a continuous n*PAGESIZE memory
void free_pages(struct Page *base, size_t n)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        pmm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// nr_free_pages - call pmm->nr_free_pages to get the size (nr*PAGESIZE)
// of current free memory
size_t nr_free_pages(void)
{
    size_t ret;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        ret = pmm_manager->nr_free_pages();
    }
    local_intr_restore(intr_flag);
    return ret;
}

//lab2 restored page initialization
static void page_init(void)
{
    extern char end[];

    uint64_t mem_base = get_memory_base();
    uint64_t mem_size = get_memory_size();

    // The DTB range must be non-zero and base + size must not wrap around.
    if (mem_base == 0 || mem_size == 0 ||
        mem_base > (uint64_t)(uintptr_t)-1 - mem_size)
    {
        panic("invalid physical memory range from device tree");
    }
    // The RISC-V platform places DRAM at DRAM_BASE.
    if (mem_base != DRAM_BASE)
    {
        panic("unexpected DRAM base: 0x%016lx", (unsigned long)mem_base);
    }

    // The kernel image is mapped at VA=KERNBASE and PA=0x80200000.
    va_pa_offset = PHYSICAL_MEMORY_OFFSET;

    // The framework can only manage memory below PHYSICAL_MEMORY_END, which
    // equals KERNTOP - va_pa_offset in the current layout.
    uintptr_t mem_end = (uintptr_t)mem_base + (uintptr_t)mem_size;
    uintptr_t framework_end =
        (uintptr_t)KERNTOP - (uintptr_t)PHYSICAL_MEMORY_OFFSET;
    uintptr_t managed_end = mem_end < framework_end ? mem_end : framework_end;
    managed_end = ROUNDDOWN(managed_end, PGSIZE);
    if (managed_end <= (uintptr_t)mem_base)
    {
        panic("no manageable physical memory");
    }

    npage = PPN(managed_end);
    if (npage <= nbase)
    {
        panic("invalid physical page range");
    }

    // Place the descriptor array right after the kernel image.  It must be
    // page aligned and must not overlap the kernel image.
    pages = (struct Page *)ROUNDUP((uintptr_t)end, PGSIZE);
    if ((uintptr_t)pages < (uintptr_t)end || PGOFF((uintptr_t)pages) != 0)
    {
        panic("invalid page descriptor array address");
    }

    size_t page_count = npage - nbase;
    // Check both the array size computation and the address addition.
    if (page_count > (uintptr_t)-1 / sizeof(struct Page))
    {
        panic("page descriptor array is too large");
    }
    uintptr_t pages_end = (uintptr_t)pages + page_count * sizeof(struct Page);
    if (pages_end < (uintptr_t)pages)
    {
        panic("page descriptor address overflow");
    }

    // Initially mark every Page as reserved.  init_memmap() will clear the
    // flags of the pages that are actually handed to the allocator, so the
    // kernel image and the descriptor array stay reserved.
    for (size_t i = 0; i < page_count; i++)
    {
        pages[i].flags = 0;
        pages[i].property = 0;
        set_page_ref(&pages[i], 0);
        SetPageReserved(&pages[i]);
    }

    // The kernel image and the descriptor array occupy [mem_base, pages_end).
    // The free region starts at the first page boundary after the array.
    uintptr_t free_begin = ROUNDUP(PADDR(pages_end), PGSIZE);
    uintptr_t free_end = managed_end;
    if (free_begin < PADDR(pages_end) || PGOFF(free_begin) != 0)
    {
        panic("invalid free memory start");
    }

    cprintf("physical memory map:\n");
    cprintf("  memory: 0x%016lx, [0x%016lx, 0x%016lx].\n",
            (unsigned long)(managed_end - (uintptr_t)mem_base),
            (unsigned long)mem_base, (unsigned long)(managed_end - 1));
    cprintf("  pages: 0x%016lx, npage: 0x%016lx, free: [0x%016lx, 0x%016lx).\n",
            (unsigned long)pages, (unsigned long)npage,
            (unsigned long)free_begin, (unsigned long)free_end);

    // Only hand over complete free pages.
    if (free_begin < free_end)
    {
        init_memmap(pa2page(free_begin), (free_end - free_begin) / PGSIZE);
    }
}

// boot_map_segment - setup&enable the paging mechanism
// parameters
//  la:   linear address of this memory need to map (after x86 segment map)
//  size: memory size
//  pa:   physical address of this memory
//  perm: permission of this memory
static void boot_map_segment(pde_t *pgdir, uintptr_t la, size_t size,
                             uintptr_t pa, uint32_t perm)
{
    assert(PGOFF(la) == PGOFF(pa));
    size_t n = ROUNDUP(size + PGOFF(la), PGSIZE) / PGSIZE;
    la = ROUNDDOWN(la, PGSIZE);
    pa = ROUNDDOWN(pa, PGSIZE);
    for (; n > 0; n--, la += PGSIZE, pa += PGSIZE)
    {
        pte_t *ptep = get_pte(pgdir, la, 1);
        assert(ptep != NULL);
        *ptep = pte_create(pa >> PGSHIFT, PTE_V | perm);
    }
}

// boot_alloc_page - allocate one page using pmm->alloc_pages(1)
// return value: the kernel virtual address of this allocated page
// note: this function is used to get the memory for PDT(Page Directory
// Table)&PT(Page Table)
static void *boot_alloc_page(void)
{
    struct Page *p = alloc_page();
    if (p == NULL)
    {
        panic("boot_alloc_page failed.\n");
    }
    return page2kva(p);
}

// pmm_init - setup a pmm to manage physical memory, build PDT&PT to setup
// paging mechanism
//         - check the correctness of pmm & paging mechanism, print PDT&PT
void pmm_init(void)
{
    // We need to alloc/free the physical memory (granularity is 4KB or other
    // size).
    // So a framework of physical memory manager (struct pmm_manager)is defined
    // in pmm.h
    // First we should init a physical memory manager(pmm) based on the
    // framework.
    // Then pmm can alloc/free the physical memory.
    // Now the first_fit/best_fit/worst_fit/buddy_system pmm are available.
    init_pmm_manager();

    // detect physical memory space, reserve already used memory,
    // then use pmm->init_memmap to create free page list
    page_init();

    // use pmm->check to verify the correctness of the alloc/free function in a
    // pmm
    check_alloc_page();

    // create boot_pgdir, an initial page directory(Page Directory Table, PDT)
    extern char boot_page_table_sv39[];
    boot_pgdir_va = (pte_t *)boot_page_table_sv39;
    boot_pgdir_pa = PADDR(boot_pgdir_va);

    check_pgdir();

    static_assert(KERNBASE % PTSIZE == 0 && KERNTOP % PTSIZE == 0);

    // now the basic virtual memory map(see memalyout.h) is established.
    // check the correctness of the basic virtual memory map.
    check_boot_pgdir();

    kmalloc_init();
}

// get_pte - get pte and return the kernel virtual address of this pte for la
//        - if the PT contians this pte didn't exist, alloc a page for PT
// parameter:
//  pgdir:  the kernel virtual base address of PDT
//  la:     the linear address need to map
//  create: a logical value to decide if alloc a page for PT
// return vaule: the kernel virtual address of this pte
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create)
{
    pde_t *pdep1 = &pgdir[PDX1(la)];
    if (!(*pdep1 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep1 = pte_create(page2ppn(page), PTE_U | PTE_V);
    }

    pde_t *pdep0 = &((pde_t *)KADDR(PDE_ADDR(*pdep1)))[PDX0(la)];
    if (!(*pdep0 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep0 = pte_create(page2ppn(page), PTE_U | PTE_V);
    }
    return &((pte_t *)KADDR(PDE_ADDR(*pdep0)))[PTX(la)];
}

// get_page - get related Page struct for linear address la using PDT pgdir
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep_store != NULL)
    {
        *ptep_store = ptep;
    }
    if (ptep != NULL && *ptep & PTE_V)
    {
        return pte2page(*ptep);
    }
    return NULL;
}

// page_remove_pte - free an Page sturct which is related linear address la
//                - and clean(invalidate) pte which is related linear address la
// note: PT is changed, so the TLB need to be invalidate
static inline void page_remove_pte(pde_t *pgdir, uintptr_t la, pte_t *ptep)
{
    if (*ptep & PTE_V)
    {
        struct Page *page = pte2page(*ptep);
        page_ref_dec(page);
        if (page_ref(page) == 0)
        {
            free_page(page);
        }
        *ptep = 0;
        tlb_invalidate(pgdir, la);
    }
}

void unmap_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    do
    {
        pte_t *ptep = get_pte(pgdir, start, 0);
        if (ptep == NULL)
        {
            start = ROUNDDOWN(start + PTSIZE, PTSIZE);
            continue;
        }
        if (*ptep != 0)
        {
            page_remove_pte(pgdir, start, ptep);
        }
        start += PGSIZE;
    } while (start != 0 && start < end);
}

static bool
page_table_empty(pte_t *table)
{
    for (size_t i = 0; i < NPTEENTRY; i++)
    {
        if (table[i] & PTE_V)
        {
            return 0;
        }
    }
    return 1;
}

void
exit_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    for (uintptr_t addr = ROUNDDOWN(start, PTSIZE); addr < end;)
    {
        pde_t *root = &pgdir[PDX1(addr)];
        uintptr_t next_dir = ROUNDDOWN(addr, PDSIZE) + PDSIZE;
        if (!(*root & PTE_V))
        {
            addr = next_dir;
            continue;
        }
        pde_t *directory = page2kva(pde2page(*root));
        for (; addr < end && addr < next_dir; addr += PTSIZE)
        {
            pde_t *entry = &directory[PDX0(addr)];
            if (*entry & PTE_V)
            {
                struct Page *page = pde2page(*entry);
                if (page_table_empty(page2kva(page)))
                {
                    *entry = 0;
                    free_page(page);
                }
            }
        }
        // Other VMAs can use the same directory through different entries.
        if (page_table_empty(directory))
        {
            struct Page *page = pde2page(*root);
            *root = 0;
            free_page(page);
        }
    }
}

//lab5 challenge 2411259: fork shares data pages, with separate page tables.
int copy_range_cow(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));
    bool intr_flag;
    int ret = 0;
    local_intr_save(intr_flag);
    for (uintptr_t addr = start; addr < end; addr += PGSIZE)
    {
        pte_t *src = get_pte(from, addr, 0);
        if (src == NULL || !(*src & PTE_V))
            continue;
        uint32_t perm = *src & (PTE_USER | PTE_A | PTE_D | PTE_COW);
        if (perm & PTE_W)
            perm = (perm & ~PTE_W) | PTE_COW;
        ret = page_insert(to, pte2page(*src), addr, perm);
        if (ret != 0)
            break;
        // Publish the child first; a failed mapping leaves the parent intact.
        *src = pte_create(PTE_ADDR(*src) >> PGSHIFT, perm);
        tlb_invalidate(from, addr);
    }
    local_intr_restore(intr_flag);
    return ret;
}

//lab5 function3 2412224 copy_range
int
copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    for (uintptr_t addr = start; addr < end;)
    {
        pte_t *entry = get_pte(from, addr, 0);
        if (entry == NULL)
        {
            addr = ROUNDDOWN(addr, PTSIZE) + PTSIZE;
            continue;
        }
        if (*entry & PTE_V)
        {
            uint32_t permissions = *entry & PTE_USER;
            struct Page *source = pte2page(*entry);
            struct Page *page = source;
            if (!share)
            {
                page = alloc_page();
                if (page == NULL)
                {
                    return -E_NO_MEM;
                }
                memcpy(page2kva(page), page2kva(source), PGSIZE);
            }
            int ret = page_insert(to, page, addr, permissions);
            if (ret != 0)
            {
                if (!share)
                {
                    free_page(page);
                }
                return ret;
            }
        }
        addr += PGSIZE;
    }
    return 0;
}


//lab4 restored page mappings
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm)
{
    pte_t *ptep = get_pte(pgdir, la, 1);
    if (ptep == NULL)
    {
        return -E_NO_MEM;
    }
    // the new mapping takes one reference of this physical page
    page_ref_inc(page);
    if (*ptep & PTE_V)
    {
        struct Page *old_page = pte2page(*ptep);
        if (old_page == page)
        {
            // remap the same page: only the permission is updated,
            // so drop the reference just taken above
            page_ref_dec(page);
        }
        else
        {
            // remove the stale mapping, which also drops its reference
            page_remove_pte(pgdir, la, ptep);
        }
    }
    *ptep = pte_create(page2ppn(page), perm);
    tlb_invalidate(pgdir, la);
    return 0;
}

void page_remove(pde_t *pgdir, uintptr_t la)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep != NULL)
    {
        page_remove_pte(pgdir, la, ptep);
    }
}


// invalidate a TLB entry, but only if the page tables being
// edited are the ones currently in use by the processor.
void tlb_invalidate(pde_t *pgdir, uintptr_t la)
{
    asm volatile("sfence.vma %0" : : "r"(la));
}

// pgdir_alloc_page - call alloc_page & page_insert functions to
//                  - allocate a page size memory & setup an addr map
//                  - pa<->la with linear address la and the PDT pgdir
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm)
{
    struct Page *page = alloc_page();
    if (page != NULL)
    {
        if (page_insert(pgdir, page, la, perm) != 0)
        {
            free_page(page);
            return NULL;
        }
        // swap_map_swappable(check_mm_struct, la, page, 0);
        page->pra_vaddr = la;
        assert(page_ref(page) == 1);
        // cprintf("get No. %d  page: pra_vaddr %x, pra_link.prev %x,
        // pra_link_next %x in pgdir_alloc_page\n", (page-pages),
        // page->pra_vaddr,page->pra_page_link.prev,
        // page->pra_page_link.next);
    }

    return page;
}

static void check_alloc_page(void)
{
    pmm_manager->check();
    cprintf("check_alloc_page() succeeded!\n");
}

static void check_pgdir(void)
{
    // assert(npage <= KMEMSIZE / PGSIZE);
    // The memory starts at 2GB in RISC-V
    // so npage is always larger than KMEMSIZE / PGSIZE
    size_t nr_free_store;

    nr_free_store = nr_free_pages();

    assert(npage <= KERNTOP / PGSIZE);
    assert(boot_pgdir_va != NULL && (uint32_t)PGOFF(boot_pgdir_va) == 0);
    assert(get_page(boot_pgdir_va, 0x0, NULL) == NULL);

    struct Page *p1, *p2;
    p1 = alloc_page();
    assert(page_insert(boot_pgdir_va, p1, 0x0, 0) == 0);

    pte_t *ptep;
    assert((ptep = get_pte(boot_pgdir_va, 0x0, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert(page_ref(p1) == 1);

    ptep = (pte_t *)KADDR(PDE_ADDR(boot_pgdir_va[0]));
    ptep = (pte_t *)KADDR(PDE_ADDR(ptep[0])) + 1;
    assert(get_pte(boot_pgdir_va, PGSIZE, 0) == ptep);

    p2 = alloc_page();
    assert(page_insert(boot_pgdir_va, p2, PGSIZE, PTE_U | PTE_W) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(*ptep & PTE_U);
    assert(*ptep & PTE_W);
    assert(boot_pgdir_va[0] & PTE_U);
    assert(page_ref(p2) == 1);

    assert(page_insert(boot_pgdir_va, p1, PGSIZE, 0) == 0);
    assert(page_ref(p1) == 2);
    assert(page_ref(p2) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert((*ptep & PTE_U) == 0);

    page_remove(boot_pgdir_va, 0x0);
    assert(page_ref(p1) == 1);
    assert(page_ref(p2) == 0);

    page_remove(boot_pgdir_va, PGSIZE);
    assert(page_ref(p1) == 0);
    assert(page_ref(p2) == 0);

    assert(page_ref(pde2page(boot_pgdir_va[0])) == 1);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_pgdir() succeeded!\n");
}

static void check_boot_pgdir(void)
{
    size_t nr_free_store;
    pte_t *ptep;
    int i;

    nr_free_store = nr_free_pages();

    for (i = ROUNDDOWN(KERNBASE, PGSIZE); i < npage * PGSIZE; i += PGSIZE)
    {
        assert((ptep = get_pte(boot_pgdir_va, (uintptr_t)KADDR(i), 0)) != NULL);
        assert(PTE_ADDR(*ptep) == i);
    }

    assert(boot_pgdir_va[0] == 0);

    struct Page *p;
    p = alloc_page();
    assert(page_insert(boot_pgdir_va, p, 0x100, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 1);
    assert(page_insert(boot_pgdir_va, p, 0x100 + PGSIZE, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 2);

    const char *str = "ucore: Hello world!!";
    strcpy((void *)0x100, str);
    assert(strcmp((void *)0x100, (void *)(0x100 + PGSIZE)) == 0);

    *(char *)(page2kva(p) + 0x100) = '\0';
    assert(strlen((const char *)0x100) == 0);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(p);
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_boot_pgdir() succeeded!\n");
}

// perm2str - use string 'u,r,w,-' to present the permission
static const char *perm2str(int perm)
{
    static char str[4];
    str[0] = (perm & PTE_U) ? 'u' : '-';
    str[1] = 'r';
    str[2] = (perm & PTE_W) ? 'w' : '-';
    str[3] = '\0';
    return str;
}

// get_pgtable_items - In [left, right] range of PDT or PT, find a continuous
// linear addr space
//                  - (left_store*X_SIZE~right_store*X_SIZE) for PDT or PT
//                  - X_SIZE=PTSIZE=4M, if PDT; X_SIZE=PGSIZE=4K, if PT
// paramemters:
//  left:        no use ???
//  right:       the high side of table's range
//  start:       the low side of table's range
//  table:       the beginning addr of table
//  left_store:  the pointer of the high side of table's next range
//  right_store: the pointer of the low side of table's next range
//  return value: 0 - not a invalid item range, perm - a valid item range with
//  perm permission
static int get_pgtable_items(size_t left, size_t right, size_t start,
                             uintptr_t *table, size_t *left_store,
                             size_t *right_store)
{
    if (start >= right)
    {
        return 0;
    }
    while (start < right && !(table[start] & PTE_V))
    {
        start++;
    }
    if (start < right)
    {
        if (left_store != NULL)
        {
            *left_store = start;
        }
        int perm = (table[start++] & PTE_USER);
        while (start < right && (table[start] & PTE_USER) == perm)
        {
            start++;
        }
        if (right_store != NULL)
        {
            *right_store = start;
        }
        return perm;
    }
    return 0;
}

// Walk Sv39 tables without creating mappings; also handle large-page leaves.
static void print_pgdir_level(pde_t *table, uintptr_t base, unsigned int level)
{
    uintptr_t span = (uintptr_t)PGSIZE << (9 * level);
    for (size_t i = 0; i < NPTEENTRY; ++i)
    {
        pte_t entry = table[i];
        if (!(entry & PTE_V))
            continue;
        uintptr_t va = base | (i * span);
        if (entry & (PTE_R | PTE_W | PTE_X))
        {
            // Sign-extend Sv39 bit 38 for kernel virtual addresses.
            uintptr_t canonical = (va & ((uintptr_t)1 << 38))
                                      ? va | ~(((uintptr_t)1 << 39) - 1) : va;
            cprintf("  L%u [0x%016lx, 0x%016lx) -> 0x%016lx %c%c%c%c\n",
                    level, (unsigned long)canonical,
                    (unsigned long)(canonical + span),
                    (unsigned long)PTE_ADDR(entry),
                    (entry & PTE_U) ? 'u' : '-', (entry & PTE_R) ? 'r' : '-',
                    (entry & PTE_W) ? 'w' : '-', (entry & PTE_X) ? 'x' : '-');
        }
        else if (level > 0)
            print_pgdir_level((pde_t *)KADDR(PTE_ADDR(entry)), va, level - 1);
    }
}

void print_pgdir(void)
{
    uintptr_t satp = read_csr(satp);
    // 从 satp 中提取根页表物理地址。
    uintptr_t root_pa = (satp & (((uintptr_t)1 << 44) - 1)) << PGSHIFT;
    cprintf("Sv39 page table (root PA 0x%016lx):\n", (unsigned long)root_pa);
    // 从 Sv39 最高级页表开始遍历。
    print_pgdir_level((pde_t *)KADDR(root_pa), 0, 2);
}
