#ifndef SINO_MM_PAGING_H
#define SINO_MM_PAGING_H

#include "../types.h"
#include "addr.h"
#include "page.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Two-level x86 paging: one page table maps 4 MiB with 1024 entries. */
#define TABLE_SHIFT 22
#define TABLE_BYTES (1u << TABLE_SHIFT)
#define TABLE_ENTRIES (TABLE_BYTES / PAGE_SIZE)

enum {
  PAGE_PRESENT = 1,
  PAGE_WRITE = 2,
  PAGE_USER = 4,
  PAGE_WRITE_THROUGH = 8,
  PAGE_CACHE_DISABLE = 16
};

static inline u32 pde_index(u32 va) {
  return va >> TABLE_SHIFT;
}
static inline u32 pte_index(u32 va) {
  return (va >> PAGE_SHIFT) & (TABLE_ENTRIES - 1);
}
static inline phys_t entry_address(u32 entry) {
  return entry & PAGE_MASK;
}
// 使用 | 把物理地址和权限位组合
static inline u32 make_entry(phys_t page, u32 flags) {
  return page | flags;
}

void paging_bootstrap(void);
void paging_kernel_init(void);
void paging_activate_kernel(void);

extern u32 direct_map_end;

/* A page directory is a kernel page named by its kpage pointer; CR3 takes
 * virt_to_phys of it. User PDEs are private and created on first use, the
 * supervisor PDEs are shared with the kernel directory. Page tables belong
 * to the directory; a mapped data page belongs to its mapping.
 * Kernel PDEs are frozen after paging_kernel_init; only PTE-level changes
 * are visible through all page directories. */
u32* paging_user_create(void);

u32 paging_user_flags(const u32* pd, u32 va);
u32 paging_user_count(const u32* pd, u32 base, u32 end);
void paging_activate(const u32* pd);

/* Kernel guards require a live kpage allocation. Initialize the token to zero
 * and keep it at the same address until unguard succeeds. Copying a token does
 * not transfer ownership. Guarded allocations cannot be freed/reused. */
typedef struct { u32 id; } KernelGuard;
int paging_kernel_guard(void* page, KernelGuard* owner);
int paging_kernel_unguard(KernelGuard* owner);
int paging_is_active(const u32* pd);
void paging_protect_selftest(void);

#ifdef __cplusplus
}
/* Pages needed from the published boot pool to build the permanent mappings. */
u32 paging_bootstrap_page_budget(u32 pageLimit);

enum class UserMapResult : u8 { Ok, TableNoMemory, Invalid };
// The same low-only allocation path is used by map and scheduler reservations.
u32* paging_user_reserve_table(const u32* pd);
/* Success transfers the data page to pd. Failure leaves it with the caller. */
UserMapResult paging_user_map(u32* pd, u32 va, phys_t page, int write, u32** reservedTable = nullptr);

enum class UserMigrationResult : u8 { Skipped, NoTable, Moved, NoDestination, RolledBack };
// The scheduler must verify private anonymous ownership in the target VMA.
UserMigrationResult paging_user_migrate_low(const u32* pd, u32 va);

struct PagingReleasePages {
  u32 low, high;
  u32 total() const { return low + high; }
};
// Unmap a half-open range. The result counts data mappings, excluding page tables.
PagingReleasePages paging_user_unmap(u32* pd, u32 base, u32 end);
PagingReleasePages paging_user_destroy(u32* pd);
u32 paging_user_table_count(const u32* pd);
mm::PagingCounts paging_user_table_info(const u32* pd, u32 va);
u32 paging_user_entry(const u32* pd, u32 va);
namespace mm { struct MaintenanceBudget; }
struct PagingReleaseCursor {
  u32 address;
  PagingReleasePages freed;
};
// Shared incremental unmap/destroy engine. The caller owns exclusion and pd.
bool paging_user_protect_step(u32* pd, u32& cursor, u32 end, bool write, mm::MaintenanceBudget& budget);
bool paging_user_release_step(u32*& pd, PagingReleaseCursor& cursor, u32 end,
                              bool destroy, mm::MaintenanceBudget& budget);
#endif
#endif
