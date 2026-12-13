#include "address_space.h"
#include "page.h"
#include "kmalloc.h"
#include "test_fault.h"
#include "../panic.h"
#include "../klog.h"
namespace mm {
bool AddressLayout::anonymousRange(u32 base, u32 bytes) const {
  return base >= begin && base < end && bytes <= end - base &&
    (base >= reservedEnd || (base < reservedBegin && bytes <= reservedBegin - base));
}
bool AddressSpace::initialize() {
  static u64 nextIdentity;
  if (identity || pd || vma_root || nextIdentity == ~(u64)0) { return false; }
  layout = AddressLayout::native(); identity = ++nextIdentity;
  policy = {ANON_MAX_REGIONS, ANON_MAX_FRAGMENTS, layout.anonymousPages(), layout.anonymousPages()}; return true;
}
bool AddressSpace::insert(VmaNode* node, MappingAccess access) {
  if (!node || (access == MappingAccess::Ordinary ? closed() : transaction.phase != TransactionPhase::Commit) || node->startPage < layout.begin / PAGE_SIZE ||
      node->startPage >= layout.end / PAGE_SIZE || node->pageCount > layout.end / PAGE_SIZE - node->startPage) { return false; }
  const u32 base = node->startPage * PAGE_SIZE, bytes = node->pageCount * PAGE_SIZE;
  if (node->type == VmaType::Anonymous && !layout.anonymousRange(base, bytes)) { return false; }
  if ((node->type == VmaType::Stack || node->type == VmaType::Guard || node->type == VmaType::Params) &&
      (base < layout.reservedBegin || bytes > layout.reservedEnd - base || base >= layout.reservedEnd)) { return false; }
  if (node->type == VmaType::Image && (base >= layout.reservedBegin || bytes > layout.reservedBegin - base)) { return false; }
  if ((node->allocation && node->allocation->owner != this) || (node->type == VmaType::Anonymous && !node->allocation)) { return false; }
  if (!vma_insert(vma_root, node)) { return false; }
  if (node->allocation) {
    ++anonFragments; reservedPages += node->pageCount;
    ++node->allocation->fragments; node->allocation->reservedPages += node->pageCount;
  }
  return true;
}
bool AddressSpace::remove(VmaNode* node, MappingAccess access) {
  if ((access == MappingAccess::Ordinary ? closed() : transaction.phase != TransactionPhase::Commit) || !vma_remove(vma_root, node)) { return false; }
  if (node->allocation) {
    --anonFragments; reservedPages -= node->pageCount;
    --node->allocation->fragments; node->allocation->reservedPages -= node->pageCount;
  }
  return true;
}
VmAllocation* AddressSpace::createAllocation(u32 base, u32 pages) {
  static u64 nextIdentity;
  if (closed() || !pages || base < layout.begin / PAGE_SIZE || base >= layout.end / PAGE_SIZE ||
      pages > layout.end / PAGE_SIZE - base || !layout.anonymousRange(base * PAGE_SIZE, pages * PAGE_SIZE) ||
      allocationCount >= policy.allocations || nextIdentity == ~(u64)0) { return nullptr; }
  auto* record = static_cast<VmAllocation*>(kmalloc(sizeof(VmAllocation)));
  if (!record) { return nullptr; }
  *record = {}; record->owner = this; record->identity = ++nextIdentity;
  record->basePage = base; record->endPage = base + pages;
  record->next = allocations; if (allocations) { allocations->previous = record; }
  allocations = record; ++allocationCount; return record;
}
void AddressSpace::releaseAllocation(VmAllocation* record) {
  if (!record || record->owner != this || record->fragments || record->reservedPages) { panic("Allocation ownership", 0, 0); }
  if (record->previous) { record->previous->next = record->next; } else { allocations = record->next; }
  if (record->next) { record->next->previous = record->previous; }
  --allocationCount; kfree(record);
}
bool AddressSpace::findAnonymous(u32 pages, u32& basePage, u32 alignment) const {
  if (closed()) { return false; }
  const auto available = capacity();
  if (!pages || pages > available.largestPages) { return false; }
  return vma_find_gap(vma_root, layout.preferred / PAGE_SIZE, layout.end / PAGE_SIZE, pages, basePage, alignment) ||
    vma_find_gap(vma_root, layout.begin / PAGE_SIZE, layout.reservedBegin / PAGE_SIZE, pages, basePage, alignment);
}
AddressSpace::Capacity AddressSpace::capacity() const {
  const auto high = vma_capacity(vma_root, layout.preferred / PAGE_SIZE, layout.end / PAGE_SIZE);
  const auto low = vma_capacity(vma_root, layout.begin / PAGE_SIZE, layout.reservedBegin / PAGE_SIZE);
  return {high.freePages + low.freePages, high.largestPages > low.largestPages ? high.largestPages : low.largestPages};
}
PageResolution AddressSpace::inspect(u32 page, bool write, u32* visits) const {
  if (closed()) { return {PageAction::Blocked, nullptr}; }
  if (!pd || !page_aligned(page) || page < layout.begin || page >= layout.end) { return {PageAction::MissingMapping, nullptr}; }
  auto* n = vma_at_or_after(vma_root, page / PAGE_SIZE, visits);
  if (!n || n->startPage > page / PAGE_SIZE) { return {PageAction::MissingMapping, nullptr}; }
  if (n->type == VmaType::Guard || !n->hasFlag(VmaNode::Flag::Read) || (write && !n->hasFlag(VmaNode::Flag::Write))) {
    return {PageAction::PermissionDenied, n};
  }
  const u32 flags = paging_user_flags(pd, page);
  if (flags & PAGE_PRESENT) {
    if (!(flags & PAGE_USER)) { return {PageAction::PermissionDenied, n}; }
    // Logical read-only mappings and backing-page write faults are different decisions.
    // No COW/backing write-fault provider is installed by current mapping types.
    if (write && !(flags & PAGE_WRITE)) { return {PageAction::WriteProtected, n}; }
    return {PageAction::Ready, n};
  }
  return {n->type == VmaType::Anonymous ? PageAction::ZeroAnonymous : PageAction::MissingMapping, n};
}
UserPageAllocation AddressSpace::allocate(u32 va, bool write, bool anonymous, PageReservation* reservation) {
    if (closed() || !page_aligned(va) || va < layout.begin || va >= layout.end) { return {PHYS_NULL, UserPageStatus::Invalid}; }
    const bool reserved = reservation != nullptr;
#ifdef SINO_SHELL_BRIDGE
    if (mmtest::fail(pd, mmtest::Stage::Image)) {
      return {PHYS_NULL, UserPageStatus::DataNoMemory};
    }
    if (anonymous && mmtest::fail(pd, mmtest::Stage::ReclaimData)) {
      return {PHYS_NULL, UserPageStatus::DataNoMemory};
    }
    phys_t page = reserved && reservation->data ? reservation->data : anonymous && mmtest::fail(pd, mmtest::Stage::HighFallback)
      ? mmtest::allocateFallbackPage() : page_alloc();
#else
    (void)anonymous;
    phys_t page = reserved && reservation->data ? reservation->data : page_alloc();
#endif
    if (!page) {
      return {PHYS_NULL, UserPageStatus::DataNoMemory};
    }
    // A scheduler reservation belongs to this exact fault page, never to the
    // first page encountered while restarting an unrelated preparation span.
    if (reserved) { reservation->data = 0; }
    const auto mapped = paging_user_map(pd, va, page, write,
      reserved ? &reservation->table : nullptr);
    if (mapped == UserMapResult::Ok) {
      if (page < direct_map_end) {
        ++lowUserPages;
        if (anonymous) { ++lowAnonPages; }
      }

      return {page, UserPageStatus::Ok};
    }
    page_free(page);
    return {PHYS_NULL, mapped == UserMapResult::TableNoMemory ? UserPageStatus::TableNoMemory
                                                             : UserPageStatus::Invalid};
  }
UserPageStatus AddressSpace::prepare(u32 page, bool write, bool populate, PageReservation* reservation) {
  const auto resolution = inspect(page, write);
  switch (resolution.action) {
    case PageAction::Ready: return UserPageStatus::Ok;
    case PageAction::Blocked: return UserPageStatus::Blocked;
    case PageAction::WriteProtected: return UserPageStatus::WriteProtected;
    case PageAction::ZeroAnonymous: break;
    default: return UserPageStatus::Invalid;
  }
  if (!populate) { return UserPageStatus::Ok; }
  if (pages_used >= policy.residentPages) { return UserPageStatus::QuotaLimit; }
#ifdef SINO_SHELL_BRIDGE
  if (mmtest::fail(pd, mmtest::Stage::Anonymous)) { return UserPageStatus::DataNoMemory; }
#endif
  auto* n = resolution.region;
  const auto result = allocate(page, n->hasFlag(VmaNode::Flag::Write), true, reservation);
  if (result.status == UserPageStatus::Ok) {
    if (n->resident >= n->pageCount || pages_used >= policy.residentPages) { panic("Anonymous resident count", pages_used, n->resident); }
    ++pages_used; ++n->resident;
  }
  return result.status;
}
void address_space_selftest() {
  AddressSpace first{}, second{};
  if (!first.initialize() || first.initialize() || !second.initialize() || first.identity == second.identity) { panic("Address space identity", 0, 0); }
  first.pd = paging_user_create();
  VmaNode image{USER_BASE / PAGE_SIZE, 1, 0, 0, 0, VmaType::Image};
  VmaNode preferred{USER_STACK_END / PAGE_SIZE, (USER_END - USER_STACK_END) / PAGE_SIZE, 0, 0, 0, VmaType::Anonymous};
  VmaNode forbidden{USER_ARGUMENTS / PAGE_SIZE, 1, 0, 0, 0, VmaType::Anonymous};
  VmAllocation owner{}; owner.owner = &first; preferred.allocation = &owner;
  image.setFlag(VmaNode::Flag::Read, true);
  if (!first.pd || !first.insert(&image) || !first.insert(&preferred) || first.insert(&forbidden)) { panic("Address layout ownership", 0, 0); }
  u32 page = 0;
  const auto capacity = first.capacity();
  if (!first.findAnonymous(1, page) || page != USER_BASE / PAGE_SIZE + 1 ||
      capacity.totalPages != (USER_ARGUMENTS - USER_BASE) / PAGE_SIZE - 1 || capacity.totalPages != capacity.largestPages) { panic("Address fallback capacity", page, capacity.totalPages); }
  if (first.allocate(USER_BASE, false).status != UserPageStatus::Ok || first.prepare(USER_BASE, false, false) != UserPageStatus::Ok ||
      first.prepare(USER_BASE, true, false) != UserPageStatus::Invalid) { panic("Address logical protection", 0, 0); }
  image.setFlag(VmaNode::Flag::Write, true);
  if (first.prepare(USER_BASE, true, false) != UserPageStatus::WriteProtected) { panic("Address backing protection", 0, 0); }
  first.transaction.phase = TransactionPhase::Prepare;
  if (first.prepare(USER_BASE, false, false) != UserPageStatus::Blocked) { panic("Address transaction gate", 0, 0); }
  first.transaction = {};
  if (!first.remove(&image) || !first.remove(&preferred) || first.vma_root) { panic("Address detach ownership", 0, 0); }
  paging_user_destroy(first.pd); first.pd = nullptr;
  pr_debug("ADDRESS SPACE ownership and layout self-check passed\n");
}

}
