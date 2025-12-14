#include <os/mm.h>
#include <os/string.h>

typedef struct free_page_node {
    struct free_page_node *next;
} free_page_node_t;

// NOTE: A/C-core
static ptr_t kernMemCurr = FREEMEM_KERNEL;
static free_page_node_t *free_page_list = NULL;

ptr_t allocPage(int numPage)
{
    if (numPage == 1 && free_page_list != NULL) {
        free_page_node_t *node = free_page_list;
        free_page_list = node->next;
        return (ptr_t)node;
    }

    // align PAGE_SIZE
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    kernMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
}

// NOTE: Only need for S-core to alloc 2MB large page
#ifdef S_CORE
static ptr_t largePageMemCurr = LARGE_PAGE_FREEMEM;
ptr_t allocLargePage(int numPage)
{
    // align LARGE_PAGE_SIZE
    ptr_t ret = ROUND(largePageMemCurr, LARGE_PAGE_SIZE);
    largePageMemCurr = ret + numPage * LARGE_PAGE_SIZE;
    return ret;    
}
#endif

void freePage(ptr_t baseAddr)
{
    if (baseAddr == 0) {
        return;
    }

    free_page_node_t *node = (free_page_node_t *)baseAddr;
    node->next = free_page_list;
    free_page_list = node;
}

void *kmalloc(size_t size)
{
    if (size == 0) {
        return NULL;
    }

    size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    return (void *)allocPage((int)pages);
}


/* this is used for mapping kernel virtual address into user page table */
void share_pgtable(uintptr_t dest_pgdir, uintptr_t src_pgdir)
{
    clear_pgdir(dest_pgdir);

    PTE *dst = (PTE *)dest_pgdir;
    PTE *src = (PTE *)src_pgdir;

    size_t kernel_begin = NUM_PTE_ENTRY / 2;
    for (size_t i = kernel_begin; i < NUM_PTE_ENTRY; ++i) {
        dst[i] = src[i];
    }
}

/* allocate physical page for `va`, mapping it into `pgdir`,
   return the kernel virtual address for the page
   */
uintptr_t alloc_page_helper(uintptr_t va, uintptr_t pgdir)
{
    uintptr_t vpn2 = (va >> (NORMAL_PAGE_SHIFT + 2 * PPN_BITS)) & (NUM_PTE_ENTRY - 1);
    uintptr_t vpn1 = (va >> (NORMAL_PAGE_SHIFT + PPN_BITS)) & (NUM_PTE_ENTRY - 1);
    uintptr_t vpn0 = (va >> NORMAL_PAGE_SHIFT) & (NUM_PTE_ENTRY - 1);

    PTE *pgdir_kva = (PTE *)pgdir;

    if (get_attribute(pgdir_kva[vpn2], _PAGE_PRESENT) == 0) {
        uintptr_t new_pmd = allocPage(1);
        clear_pgdir(new_pmd);
        pgdir_kva[vpn2] = 0;
        set_pfn(&pgdir_kva[vpn2], kva2pa(new_pmd) >> NORMAL_PAGE_SHIFT);
        set_attribute(&pgdir_kva[vpn2], _PAGE_PRESENT);
    }

    PTE *pmd = (PTE *)pa2kva(get_pa(pgdir_kva[vpn2]));

    if (get_attribute(pmd[vpn1], _PAGE_PRESENT) == 0) {
        uintptr_t new_pt = allocPage(1);
        clear_pgdir(new_pt);
        pmd[vpn1] = 0;
        set_pfn(&pmd[vpn1], kva2pa(new_pt) >> NORMAL_PAGE_SHIFT);
        set_attribute(&pmd[vpn1], _PAGE_PRESENT);
    }

    PTE *pte_page = (PTE *)pa2kva(get_pa(pmd[vpn1]));

    if (get_attribute(pte_page[vpn0], _PAGE_PRESENT) != 0) {
        return pa2kva(get_pa(pte_page[vpn0]));
    }

    uintptr_t page_kva = allocPage(1);
    uintptr_t page_pa = kva2pa(page_kva);

    memset((void *)page_kva, 0, PAGE_SIZE);

    pte_page[vpn0] = 0;
    set_pfn(&pte_page[vpn0], page_pa >> NORMAL_PAGE_SHIFT);
    set_attribute(&pte_page[vpn0], _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                                   _PAGE_EXEC | _PAGE_USER | _PAGE_ACCESSED |
                                   _PAGE_DIRTY);

    return page_kva;
}

uintptr_t shm_page_get(int key)
{
    // TODO [P4-task4] shm_page_get:
    return 0;
}

void shm_page_dt(uintptr_t addr)
{
    // TODO [P4-task4] shm_page_dt:
    (void)addr;
}
