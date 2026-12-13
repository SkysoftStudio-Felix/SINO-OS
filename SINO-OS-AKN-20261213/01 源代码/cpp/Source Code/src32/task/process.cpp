#include "../klog.h"
/* Preemption only at user boundaries. Kernel remains non-preemptible. */
#include "internal.h"
#include "../identifiers.h"
#include "../mm/kmalloc.h"
#include "../mm/paging.h"
#include "../mm/kmap.h"
#include "../mm/uaccess.h"
#include "../mm/vma.h"
#include "../mm/range.h"
#include "../object.h"
#include "../vfs/legacy.h"
#include "../storage.h"
#include "../net.h"
#include "../rtc.h"
#include "../filesys.h"
#include "../pipe.h"
#include "../terminal.h"
#include "../locale.h"
#include "../console.h"
#include "../lib/kstring.h"
#include "../mm/page.h"
#include "../mm/test_fault.h"
#include "../panic.h"
#include "../sync/irq.h"

namespace task {
  /* 进程和线程使用固定数组，上限 64 x 4（Stage 7 扩容）。
  * 线性扫描在 64 进程规模下仍可接受；句柄、Object 和 PID 编码已同步调整。 */
  typedef struct {
    CliInfo cli;
    char path[128];
    u8 *buffer[3];
    u32 input_bytes, input_position, length[2], deadline, timed, incomplete;
    u32 pending_directory, directory_rights;
    u32 pending_pipe[3]; /* Object index + 1, owned until transferred to child. */
  } RunData;
  static_assert(sizeof(RunData) <= PAGE_SIZE, "run metadata fits one page");
  static u32 run_count;
  static void run_free(RunData* run) {
    if (!run) {
      return;
    }
    if (run->pending_directory) {
      object_unref((int)run->pending_directory - 1);
    }
    for (int i = 0; i < 3; i++) {
      if (run->pending_pipe[i]) {
        object_unref((int)run->pending_pipe[i] - 1);
      }
    }
    for (int i = 0; i < 3; i++) {
      if (run->buffer[i]) {
        object_cleanup_charge(mm::MaintenanceWork::Unmap);
        kpage_free(run->buffer[i]);
      }
    }
    object_cleanup_charge(mm::MaintenanceWork::Unmap);
    kpage_free(run);
    run_count--;
  }
  static struct {
    int used, complete;
    ProcessCompletion result;
    RunData* run;
  } completions[PROCESS_COMPLETIONS];
  void completionRelease(int index) {
    if (index >= 0 && index < PROCESS_COMPLETIONS) {
      run_free(completions[index].run);
      memset(&completions[index], 0, sizeof(completions[index]));
    }
  }
  void streamRelease(int value) {
    object_unref(value / 3);
  }
  Process processes[MaxProcesses];
  Process* current;
  int currentThread = -1;
  static ids::ProcessPool<MaxProcesses, 7, 0x00ffffffu> processIds;
  static u32 transactionOwners[(MaxProcesses + 31) / 32], transactionNext;
  static void transactionIndex(Process& p, bool enabled) {
    const u32 slot = (u32)(&p - processes), bit = 1u << (slot % 32);
    if (enabled) { transactionOwners[slot / 32] |= bit; } else { transactionOwners[slot / 32] &= ~bit; }
  }
  bool transactionWork() { for (u32 word : transactionOwners) { if (word) { return true; } } return false; }

  Process* findProcess(u32 pid) {
    int slot = processIds.lookup(pid);
    if (slot < 0) { return nullptr; }
    Process& p = processes[slot];
    return p.state && p.pid == pid ? &p : nullptr;
  }
  static Process* completionProcess(const Object& object) {
    Process* process = findProcess(completions[object.value].result.pid);
    const u32 index = (u32)(&object - objects) + 1;
    return process && process->completion_object == index ? process : nullptr;
  }
  static struct {
    u32 pid;
    char name[64];
  } leases[MaxProcesses];
  static u32 gdt[12], tss[26];
  static void descriptor(int i, u32 base, u32 limit, u32 access, u32 flags) {
    gdt[i * 2] = (limit & 65535) | (base << 16);
    gdt[i * 2 + 1] = (base & 0xff000000) | ((base >> 16) & 255) | (access << 8) |
    (limit & 0xf0000) | (flags << 20);
  }
  void init(void) {
    initScheduler();
    KernelStack::selfTest();
    memset(gdt, 0, sizeof(gdt));
    descriptor(1, 0, 0xfffff, 0x9a, 12);
    descriptor(2, 0, 0xfffff, 0x92, 12);
    descriptor(3, 0, 0xfffff, 0xfa, 12);
    descriptor(4, 0, 0xfffff, 0xf2, 12);
    tss[2] = 16;
    tss[25] = sizeof(tss) << 16;
    descriptor(5, (u32)tss, sizeof(tss) - 1, 0x89, 0);
    struct PACKED {
      u16 limit;
      u32 base;
    } p = {sizeof(gdt) - 1, (u32)gdt};
    __asm__ volatile("lgdt %0; mov $0x28,%%ax; ltr %%ax" ::"m"(p)
      : "eax", "memory");
    object_tests();
    pr_debug("USER GDT/TSS ready, CPL3 selectors 1B/23, I/O denied\n");
  }
  static void serviceCleanupBudget(mm::MaintenanceBudget& budget, Process* selected = nullptr);
  void abandonProcess(Process& p) {
    const bool building = p.life == ProcessLife::Building;
    if (p.life == ProcessLife::Cleaning) { return; }
    p.life = ProcessLife::Cleaning; p.state = 2; p.space.closing = true;
    p.cleanup.phase = CleanupPhase::Transaction;
    p.cleanup.expectedLow = p.space.lowUserPages; p.cleanup.initialPages = p.space.pages_used;
    p.cleanup.pages.address = p.space.layout.begin;
    p.cleanup.lowBefore = page_pool_low().free; p.cleanup.highBefore = page_pool_high().free;
    p.cleanup.freeBefore = free_pages;
    memory_maintenance_stats.releasedLow += p.space.transaction.releasedLow;
    memory_maintenance_stats.releasedHigh += p.space.transaction.releasedHigh;
    p.space.transaction.releasedLow = p.space.transaction.releasedHigh = 0; transactionIndex(p, false);
    revokeReclaim(p); detachProcess(p); queueReap(p);
    if (building) {
      mm::MaintenanceStats stats{}; mm::MaintenanceBudget batch{}; batch.begin(stats);
      serviceCleanupBudget(batch, &p);
      object_cleanup_step(batch);
      if (p.life == ProcessLife::Cleaning) { serviceCleanupBudget(batch, &p); }
    }
  }
  static void publishCleanup(Process& p) {
    const u32 record = p.completion_object;
    if (!record) { return; }
    p.completion_object = 0;
    if (p.pid) {
      const int slot = objects[record - 1].value;
      completions[slot].result = ProcessCompletion{sizeof(ProcessCompletion), 1, p.pid, p.reason,
        p.reason == PROCESS_EXITED ? p.code : 0, p.fault_vector, {0, 0}};
      completions[slot].complete = 1;
      if (completions[slot].run && p.reason != PROCESS_EXITED) { completions[slot].run->incomplete = 1; }
      notify(record, WaitReason::COMPLETION, true);
      terminal::completionPublished(p.consoleCompletion, p.pid);
    }
    object_unref((int)record - 1);
  }
  static bool reclaimEligible(const Process& process);
  static bool cleanupBatch(Process& p, mm::MaintenanceBudget& budget) {
    using Work = mm::MaintenanceWork;
    auto& c = p.cleanup;
    if (c.groupBarrier && c.groupBarrier != p.pid) {
      auto* leader = findProcess(c.groupBarrier);
      if (leader && leader->cleanup.phase == CleanupPhase::Group) { return false; }
    }
    ObjectReleaseScope scope(&c.objects, &budget);
    while (budget.available(4)) {
      switch (c.phase) {
        case CleanupPhase::Group: {
          if (c.slot == MaxProcesses) { c.slot = 0; c.phase = CleanupPhase::Transaction; break; }
          budget.take(Work::Owner);
          auto& peer = processes[c.slot++];
          if (peer.group_id == p.group_id && reclaimEligible(peer)) {
            // Every group member is revoked before any member closes its handles.
            ObjectReleaseScope peerScope(&peer.cleanup.objects, &budget);
            peer.reclaimPeer = true; peer.retire(PROCESS_KILLED, 0);
            peer.cleanup.groupBarrier = p.pid;
          }
          break;
        }
        case CleanupPhase::Transaction:
          if (!mm::range_abort_step(p.space, budget)) { return false; }
          c.phase = CleanupPhase::Threads; break;
        case CleanupPhase::Threads:
          if (c.slot == MaxThreads) { c.slot = 0; c.phase = CleanupPhase::Handles; break; }
          if (auto& r = c.reservations[c.slot]; r.data) { budget.take(Work::Unmap); page_free(r.data); r.data = 0; }
          if (auto& r = c.reservations[c.slot]; r.table) { budget.take(Work::Unmap); kpage_free(r.table); r.table = nullptr; }
          p.thread[c.slot++].dropJoinRecord(); break;
        case CleanupPhase::Handles:
          if (c.slot == HANDLES) { c.slot = 0; c.phase = CleanupPhase::Interactive; break; }
          if (auto& h = p.handles[c.slot]; h.generation) {
            if (!budget.available(64)) { return false; }
            handle_close(p.handles, (h.cookie << 8) | (c.slot + 1));
          } else { budget.take(Work::Validate); }
          ++c.slot; break;
        case CleanupPhase::Interactive:
          if (p.interactive) { budget.take(Work::Unmap); kpage_free(p.interactive); p.interactive = nullptr; }
          c.phase = CleanupPhase::Vmas; c.node = p.space.vma_root; break;
        case CleanupPhase::Vmas: {
          auto* n = c.node;
          if (!n) { c.phase = CleanupPhase::Allocations; break; }
          budget.take(Work::Vma);
          if (n->left) { c.node = n->left; break; }
          if (n->right) { c.node = n->right; break; }
          budget.take(Work::Index); budget.take(Work::Unmap);
          forgetReclaim(p, *n);
          c.node = n->parent;
          if (!c.node) { p.space.vma_root = nullptr; }
          else if (c.node->left == n) { c.node->left = nullptr; }
          else { c.node->right = nullptr; }
          kfree(n); break;
        }
        case CleanupPhase::Allocations:
          if (p.space.allocations) {
            budget.take(Work::Unmap);
            auto* record = p.space.allocations; p.space.allocations = record->next; kfree(record); break;
          }
          p.space.allocationCount = p.space.anonFragments = p.space.reservedPages = 0;
          c.phase = CleanupPhase::Paging; break;
        case CleanupPhase::Paging:
          if (!paging_user_release_step(p.space.pd, c.pages, p.space.layout.end, true, budget)) { return false; }
          if (c.expectedLow != c.pages.freed.low || c.initialPages > c.pages.freed.total()) {
            panic("Cleanup mapping ownership", c.expectedLow, c.pages.freed.low);
          }
          p.space.lowUserPages = p.space.lowAnonPages = p.space.pages_used = 0;
          c.phase = CleanupPhase::Stack; break;
        case CleanupPhase::Stack:
          if (!budget.available(KernelStack::TotalPages + 1)) { return false; }
          budget.take(Work::Unmap, p.kernelStack.pageCount()); budget.take(Work::Validate);
          p.kernelStack.release(); c.phase = CleanupPhase::Leases; break;
        case CleanupPhase::Leases:
          if (!p.pid || c.slot == MaxProcesses) { c.phase = CleanupPhase::Objects; break; }
          budget.take(Work::Owner);
          if (leases[c.slot].pid == p.pid) { leases[c.slot].pid = 0; }
          ++c.slot; break;
        case CleanupPhase::Objects:
          if (c.objects.pending) { return false; }
          c.phase = CleanupPhase::Publish; break;
        case CleanupPhase::Publish:
          publishCleanup(p); c.phase = CleanupPhase::Final; break;
        case CleanupPhase::Final: return !c.objects.pending;
        default: panic("Invalid cleanup phase", p.pid, (u32)c.phase);
      }
    }
    return false;
  }
  static void serviceCleanupBudget(mm::MaintenanceBudget& budget, Process* selected) {
    Process* p = selected ? selected : takeReap();
    if (selected && p->reapLink.owner) { p->reapLink.owner->erase(*p); }
    if (!p) { return; }
#ifdef SINO_SHELL_BRIDGE
    if (p->space.pd) { mmtest::clear(p->space.pd); }
#endif
    const u32 low = page_pool_low().free, high = page_pool_high().free;
    ++memory_maintenance_stats.cleanupRounds;
    const bool done = cleanupBatch(*p, budget);
    auto& c = p->cleanup;
    c.releasedLow += page_pool_low().free - low; c.releasedHigh += page_pool_high().free - high;
    if (!done) { queueReap(*p); return; }
    const u32 lowFreed = c.releasedLow + c.objects.releasedLow, highFreed = c.releasedHigh + c.objects.releasedHigh;
    memory_maintenance_stats.releasedLow += lowFreed; memory_maintenance_stats.releasedHigh += highFreed;
    if (c.reclaimLog || p->reclaimPeer) {
      pr_debug(p->reclaimPeer ? "MEM reclaim peer pid=" : "MEM reclaim pid="); pr_debug_hex(p->pid);
      if (p->reclaimPeer) { pr_debug(" group="); pr_debug_hex(p->group_id); }
      else {
        pr_debug(" priority="); pr_debug_hex((u32)(i32)p->reclaim_priority);
        pr_debug(" pages="); pr_debug_hex(c.initialPages);
      }
      pr_debug(" pass="); pr_debug_hex(task_schedule_stats.passes);
      if (!p->reclaimPeer) {
        pr_debug(" before="); pr_debug_hex(c.freeBefore);
        pr_debug(" after="); pr_debug_hex(c.freeBefore + lowFreed + highFreed);
      }
      pr_debug(" low_before="); pr_debug_hex(c.lowBefore);
      pr_debug(" low_after="); pr_debug_hex(c.lowBefore + lowFreed);
      pr_debug(" high_before="); pr_debug_hex(c.highBefore);
      pr_debug(" high_after="); pr_debug_hex(c.highBefore + highFreed); pr_debug("\n");
    }
    const u32 pid = p->pid, slot = (u32)(p - processes);
    memset((void*)p, 0, sizeof(*p));
    if (pid ? !processIds.release(pid) : !processIds.abort(slot)) { panic("PID cleanup release", pid, slot); }
    if (!pid) { ++identifier_stats.abortedProcesses; ++memory_maintenance_stats.cleanupAborted; }
    else { ++memory_maintenance_stats.cleanupFinished; }
  }
  void serviceCleanup() { serviceCleanupBudget(maintenanceBudget); }
  static mm::PageReservation* reservationFor(Process* p, u32 va) {
    if (p != current || currentThread < 0) { return nullptr; }
    auto& request = p->thread[currentThread].memory;
    return request.active() && request.page == va && request.space == &p->space && request.lifetime == p->space.identity
      ? static_cast<mm::PageReservation*>(&request) : nullptr;
  }
  static mm::UserPageAllocation allocateStartupPage(Process* p, u32 va, int write) {
    return p->space.allocate(va, write);
  }
  using mm::VmaNode;
  using mm::VmaType;

  static u32 unmap_user_pages(Process* p, u32 base, u32 end, bool anonymous = false) {
    const auto freed = paging_user_unmap(p->space.pd, base, end);
    if (freed.low > p->space.lowUserPages) {
      panic("Low user page count", freed.low, p->space.lowUserPages);
    }
    p->space.lowUserPages -= freed.low;
    if (anonymous) {
      if (freed.low > p->space.lowAnonPages) { panic("Low anonymous page count", p->pid, freed.low); }
      p->space.lowAnonPages -= freed.low;
      if (freed.low) { refreshLowReclaim(*p); }
    }
    return freed.total();
  }

  static bool insertRegion(Process* p, VmaNode* n) {
    if (!p->space.insert(n)) { return false; }
    refreshReclaim(*p, *n); return true;
  }
  static bool removeRegion(Process* p, VmaNode* n) {
    if (!n) { return false; }
    forgetReclaim(*p, *n);
    return p->space.remove(n);
  }
  static VmaNode* anon_region(Process* p, u32 base) {
    if (!base || !page_aligned(base)) { return nullptr; }
    VmaNode* region = mm::vma_find_exact(p->space.vma_root, base / PAGE_SIZE);
    return region && region->type == VmaType::Anonymous && region->allocation &&
      region->allocation->basePage == base / PAGE_SIZE ? region : nullptr;
  }
  static bool can_purge(const VmaNode& region) { return canPurge(region); }
  static void schedule_purge(const VmaNode& region) {
    if (can_purge(region)) {
      requestPoolReclaim();
      if (page_watermark() != PageWatermark::Normal) { requestReclaim(); }
    }
  }
  static u32 anon_map(Process* p, u32 bytes) {
    if (!bytes || !page_ceil_checked(bytes, &bytes)) { return S_INVALID; }
    auto& space = p->space;
    const u32 pages = bytes / PAGE_SIZE;
    if (space.anonFragments >= space.policy.fragments || space.allocationCount >= space.policy.allocations ||
        bytes > ANON_MAX_BYTES || space.reservedPages > space.policy.reservedPages || pages > space.policy.reservedPages - space.reservedPages) {
      noteMemoryFailure(0, false, UserPageStatus::QuotaLimit); return S_LIMIT;
    }
    u32 basePage;
    if (!space.findAnonymous(pages, basePage)) { noteMemoryFailure(0, false, UserPageStatus::AddressLimit); return S_LIMIT; }
    if (p->reclaim_priority >= (i16)ReclaimClass::Background && page_watermark() != PageWatermark::Normal) {
      noteMemoryFailure(0, false, UserPageStatus::Admission); return S_NOMEM;
    }
    auto* allocation = space.createAllocation(basePage, pages);
    if (!allocation) { noteMemoryFailure(0, false, UserPageStatus::MetadataNoMemory); return S_LIMIT; }
    auto* region = static_cast<VmaNode*>(kmalloc(sizeof(VmaNode)));
    if (!region) { space.releaseAllocation(allocation); return S_LIMIT; }
    *region = VmaNode{basePage, pages, 0, 0, 0, VmaType::Anonymous};
    region->allocation = allocation;
    region->setFlag(VmaNode::Flag::Read, true); region->setFlag(VmaNode::Flag::Write, true);
    if (!insertRegion(p, region)) { kfree(region); space.releaseAllocation(allocation); return S_LIMIT; }
    return basePage * PAGE_SIZE;
  }
  static int startRange(Frame* frame, mm::TransactionKind kind, u32 base, u32 bytes, u32 protection = 0) {
    const bool whole = kind == mm::TransactionKind::UnmapAllocation;
    const bool write = protection == (u32)MemoryProtection::ReadWrite;
    if (!base || !page_aligned(base) || (!whole && (!bytes || !page_aligned(bytes) || !current->space.layout.anonymousRange(base, bytes))) ||
        (kind == mm::TransactionKind::Protect && !write && protection != (u32)MemoryProtection::Read)) { return S_INVALID; }
    mm::begin_range(current->space, {kind, base, whole ? base : base + bytes, write, true, kind == mm::TransactionKind::UnmapRange}, currentThread);
    transactionIndex(*current, true); closeAccess(*current);
#ifdef SINO_SHELL_BRIDGE
    if (current->space.traceRange) { pr_debug("MEM range prepare pid="); pr_debug_hex(current->pid); pr_debug("\n"); }
#endif
    leave(frame); enqueueReady(current->thread[currentThread]);
    return S_AGAIN;
  }
  static int anon_purgeable(Process* p, u32 base, AnonPurgeableOp operation) {
    VmaNode* region = anon_region(p, base);
    if (!region) { return S_INVALID; }
    switch (operation) {
      case AnonPurgeableOp::Clear:
        if (region->lock_count) { return S_BUSY; }
        region->setFlag(VmaNode::Flag::Purgeable, false);
        refreshReclaim(*p, *region);
        return S_OK;
      case AnonPurgeableOp::Mark:
        if (region->allocation->fragments != 1) { return S_INVALID; }
        if (!region->hasFlag(VmaNode::Flag::Write)) { return S_INVALID; }
        if (region->hasFlag(VmaNode::Flag::Purgeable) && region->hasFlag(VmaNode::Flag::Purged)) {
          if (!region->lock_count) { return S_BUSY; }
          // A locked owner may acknowledge that it rebuilt the contents.
          region->setFlag(VmaNode::Flag::Purged, false);
        }
        if (!region->hasFlag(VmaNode::Flag::Purgeable)) {
          region->setFlag(VmaNode::Flag::Purgeable, true);

          schedule_purge(*region);
        }
        refreshReclaim(*p, *region);
        return S_OK;
      case AnonPurgeableOp::Query:
        return region->hasFlag(VmaNode::Flag::Purged) ? S_CHANGED : S_OK;
    }
    return S_INVALID;
  }

  static int anon_lock(Process* p, u32 base, bool lock) {
    VmaNode* region = anon_region(p, base);
    if (!region || !region->hasFlag(VmaNode::Flag::Purgeable)) { return S_INVALID; }
    if (lock) {
      if (region->lock_count == 0xffffu) { return S_LIMIT; }
      ++region->lock_count;
    } else {
      if (!region->lock_count) { return S_INVALID; }
      --region->lock_count;
      if (!region->lock_count) {

        schedule_purge(*region);
      }
    }
    refreshReclaim(*p, *region);
    return S_OK;
  }

  UserPageStatus resolveUserPage(Process& p, u32 page, bool write, bool populate) {
    const auto low = p.space.lowAnonPages, pages = p.space.pages_used;
    const auto result = p.space.prepare(page, write, populate, reservationFor(&p, page));
    if (low != p.space.lowAnonPages) { refreshLowReclaim(p); }
    if (pages != p.space.pages_used) {
      auto* region = mm::vma_find(p.space.vma_root, page / PAGE_SIZE);
      refreshReclaim(p, *region);
      if (can_purge(*region)) { requestPoolReclaim(); }
      const auto watermark = page_watermark();
      if (watermark == PageWatermark::Critical || (watermark == PageWatermark::Low && can_purge(*region))) { requestReclaim(); }
    }
    return result;
  }
  mm::AddressSpace* userAddressSpace(const u32* pd) {
    return current && current->space.pd == pd ? &current->space : nullptr;
  }
  int prepareUserPage(u32* pd, u32 page, bool write) {
    auto* space = userAddressSpace(pd);
    if (!space) { return S_INVALID; }
    const auto status = resolveUserPage(*current, page, write);
    noteMemoryFailure(page, write, status);
    if (status == UserPageStatus::Ok) { return S_OK; }
    if (status == UserPageStatus::Blocked) { return S_AGAIN; }
    if (status == UserPageStatus::QuotaLimit) { return S_LIMIT; }
    return status == UserPageStatus::DataNoMemory || status == UserPageStatus::TableNoMemory ? S_NOMEM : S_INVALID;
  }
  static int register_mapping(Process* p, u32 base, u32 bytes, VmaType type, bool writable, bool code = false) {
#ifdef SINO_SHELL_BRIDGE
    if (mmtest::fail(p->space.pd, mmtest::Stage::Vma)) { return S_NOMEM; }
#endif
    auto* node = static_cast<VmaNode*>(kmalloc(sizeof(VmaNode)));
    if (!node) { return S_NOMEM; }
    *node = VmaNode{base / PAGE_SIZE, bytes / PAGE_SIZE, 0, 0, 0, type};
    node->setFlag(VmaNode::Flag::Read, type != VmaType::Guard);
    node->setFlag(VmaNode::Flag::Write, writable);
    node->setFlag(VmaNode::Flag::Execute, code);
    if (!insertRegion(p, node)) {
      kfree(node);
      return S_INVALID;
    }
    return S_OK;
  }
  static void remove_stack_vma(Process* p, u32 base, VmaType type) {
    VmaNode* node = mm::vma_find_exact(p->space.vma_root, base / PAGE_SIZE);
    if (!node || node->type != type || !removeRegion(p, node)) {
      panic("User stack VMA ownership", p->pid, base);
    }
    kfree(node);
  }
  static void release_user_stack(Process* p, u32 top) {
    const u32 start = top - UserStackBytes;
    if (unmap_user_pages(p, start, top) != UserStackBytes / PAGE_SIZE) {
      panic("User stack backing", p->pid, top);
    }
    remove_stack_vma(p, start, VmaType::Stack);
    remove_stack_vma(p, start - UserStackGuardBytes, VmaType::Guard);
  }
  static int alloc_user_stack(Process* p, u32 top) {
    const u32 start = top - UserStackBytes;
    const u32 guard = start - UserStackGuardBytes;
    const int guardStatus = register_mapping(p, guard, UserStackGuardBytes, VmaType::Guard, false);
    if (guardStatus != S_OK) { return guardStatus; }
    const int stackStatus = register_mapping(p, start, UserStackBytes, VmaType::Stack, true);
    if (stackStatus != S_OK) {
      remove_stack_vma(p, guard, VmaType::Guard);
      return stackStatus;
    }
    for (u32 va = start; va < top; va += PAGE_SIZE) {
      const auto allocation = allocateStartupPage(p, va, 1);
      if (!allocation.page) {
        unmap_user_pages(p, start, va);
        remove_stack_vma(p, start, VmaType::Stack);
        remove_stack_vma(p, guard, VmaType::Guard);
        return allocation.status == UserPageStatus::Invalid ? S_INVALID : S_NOMEM;
      }
    }
    return S_OK;
  }
#ifdef SINO_SHELL_BRIDGE
  static void check_launch_mappings(Process* p) {
    u32 count = 0;
    for (auto* node = mm::vma_first(p->space.vma_root); node; node = mm::vma_next(node)) {
      const bool guard = node->type == VmaType::Guard;
      if (guard && node->flags) { panic("Launch Guard VMA permissions", node->startPage, node->flags); }
      const u32 flags = guard ? 0 : PAGE_PRESENT | PAGE_USER | (node->hasFlag(VmaNode::Flag::Write) ? PAGE_WRITE : 0);
      for (u32 i = 0; i < node->pageCount; ++i) {
        const u32 va = (node->startPage + i) * PAGE_SIZE;
        if (paging_user_flags(p->space.pd, va) != flags) { panic("Launch VMA permissions", va, flags); }
      }
      if (!guard) { count += node->pageCount; }
    }
    if (count != paging_user_count(p->space.pd, USER_BASE, USER_END)) { panic("Launch VMA coverage", count, p->pid); }
    pr_debug("Launch VMA coverage passed\n");
  }
  /* Test-only mappings for the strict paging probe on the read-only boot disk. */
  static int paging_probe_setup(Process* p, int exhaust) {
    const u32 boundary = (pde_index(USER_DYNAMIC_BASE) + 1) * TABLE_BYTES;
    const u32 cross = boundary - PAGE_SIZE;
    const u32 high = USER_DYNAMIC_END - PAGE_SIZE;
    if (!allocateStartupPage(p, cross, 1).page || !allocateStartupPage(p, boundary, 1).page) {
      return S_NOMEM;
    }

    u32 before = free_pages;
    if (allocateStartupPage(p, cross, 0).status != UserPageStatus::Invalid || free_pages != before) {
      return S_INVALID;
    }
    if (!allocateStartupPage(p, high, 0).page) {
      return S_NOMEM;
    }
    unmap_user_pages(p, high, high + PAGE_SIZE);
    if (free_pages != before) {
      return S_INVALID;
    }
    if (!exhaust) {
      if (!allocateStartupPage(p, high, 0).page) { return S_NOMEM; }
      int status = register_mapping(p, cross, PAGE_SIZE, VmaType::Probe, true);
      if (status != S_OK) { return status; }
      status = register_mapping(p, boundary, PAGE_SIZE, VmaType::Probe, true);
      if (status != S_OK) { return status; }
      return register_mapping(p, high, PAGE_SIZE, VmaType::Probe, false);
    }

    // 数据页实际分配成功，仅使此页目录的下一次页表分配失败，检查回滚。
    mmtest::arm(p->space.pd, mmtest::Stage::Table, 0);
    const bool failed_cleanly = allocateStartupPage(p, high, 0).status == UserPageStatus::TableNoMemory &&
                                !paging_user_flags(p->space.pd, high);
    if (!failed_cleanly || free_pages != before) {
      return S_INVALID;
    }
    pr_debug("PAGING probe table OOM rollback passed\n");
    return S_NOMEM;
  }
#endif
  void pipeWake(const Object* endpoint) {
    const u32 object = (u32)(endpoint - objects) + 1;
    const WaitReason reason = endpoint->type == ObjType::PIPE_WRITE
      ? WaitReason::PIPE_READ : WaitReason::PIPE_WRITE;
    if (!endpoint->refs) {
      notify(object, reason, true);
      return;
    }
    u32 peer = pipe_peer(endpoint);
    if (peer) {
      const u32 flags = (u32)pipe_ready(&objects[peer - 1]);
      if (flags & (STREAM_READABLE | STREAM_WRITABLE)) {
        notify(object, reason);
      }
    }
  }
  int launch(const char* path, u32 caps) {
    return launchArgs(path, caps, "");
  }
  static int launch_policy(const char*, u32, const char*, u32, int, bool console = false,
                           const Process* groupParent = nullptr, bool* adopted = nullptr);
  int launchArgs(const char* path, u32 caps, const char* arguments) {
    return launch_policy(path, caps, arguments, PROCESS_COMPAT, -1);
  }
  int launchStrict(const char* path, const char* arguments) {
    return launch_policy(path, 0, arguments, PROCESS_STRICT, -1);
  }
  int workspaceFrontend(u32 pid) {
    Process* p = findProcess(pid);
    return p ? p->workspace_frontend : 0;
  }
  static int desktop_run(u32 operation, const DesktopRun* request) {
    if (request->path[sizeof(request->path) - 1] ||
      request->argument[sizeof(request->argument) - 1]) {
      return S_INVALID;
    }
    if (operation != DESKTOP_RUN_APP && operation != DESKTOP_RUN_STRICT) {
      return S_INVALID;
    }

    char path[VFS_PATH];
    if (request->path[0] != '/' || vfs_canonical(request->path, path) < 0) {
      return S_INVALID;
    }
    int node = vfs_lookup(path);
    if (node < 0) {
      return S_NOTFOUND;
    }
    int home = vfs_lookup("/home/user"), boot = vfs_lookup("/boot");
    int parent = nodes[node].parent;
    while (parent > 0 && parent != home && parent != boot) {
      parent = nodes[parent].parent;
    }
    u32 len = strlen(nodes[node].name);
    if (parent <= 0 || nodes[node].dir || len < 5 ||
      !streq(nodes[node].name + len - 4, ".snx") ||
      (parent == boot && (!nodes[node].readonly || nodes[node].boot < 0))) {
      return S_DENIED;
    }
    if (operation == DESKTOP_RUN_STRICT) {
      return launchStrict(path, request->argument);
    }
    return launchArgs(path, CAP_HOME, request->argument);
  }
  int desktopRun(u32 shell, u32 operation, const DesktopRun* request) {
    if (operation == DESKTOP_KILL) {
      u32 target;
      memcpy(&target, request->path, sizeof(target));
      Process* p = findProcess(target);
      return p ? (p->desktop_owner == shell ? kill(target, 0) : S_DENIED) : S_NOTFOUND;
    }
    int pid = desktop_run(operation, request);
    Process* p = findProcess((u32)pid);
    if (p) { p->desktop_owner = shell; }
    return pid;
  }
  // SNX 加载工作区仅归创建路径所有。依赖单核、内核不可抢占、装载不挂起且不递归
  // 进入来保证串行，禁止 IRQ/回调重入。读取、校验和全部映像复制完成前不能复用。
  // 若增加内核线程、异步 I/O 或可挂起加载，应先改成每次加载独占并负责回收的缓冲。
  static u8 image_scratch[MAX_FILE];
  static int launch_policy(const char* path, u32 caps, const char* arguments,
    u32 policy, int completion, bool console, const Process* groupParent, bool* adopted) {
    int n = vfs_lookup(path);
    if (n < 0) {
      return S_NOTFOUND;
    }
    if (nodes[n].dir || nodes[n].size < sizeof(NativeHeader) ||
      nodes[n].size > MAX_FILE) {
      return S_INVALID;
    }
    u8* bytes = image_scratch;
    if (vfs_read(n, bytes, MAX_FILE) < 0) {
      return S_IO;
    }
    const NativeHeader* h = (const NativeHeader*)bytes;
    if (!native_header_valid(h, nodes[n].size)) {
      return S_INVALID;
    }
    if (strlen(arguments) > 255) { return S_LIMIT; }
    int reserved = processIds.reserve();
    if (reserved < 0) { identifier_stats.processLimits++; return S_LIMIT; }
    Process* p = &processes[reserved];
    if (p->state) { panic("PID slot still owned", reserved, p->pid); }
    memset((void*)p, 0, sizeof(*p));
    p->state = 3; p->life = ProcessLife::Building;
    p->completion_object = (u32)(completion + 1);
    if (adopted) { *adopted = true; }
    p->reclaim_priority = (i16)(policy == PROCESS_STRICT ? ReclaimClass::Background
                                                       : ReclaimClass::InteractiveBackground);
    if (console) { p->reclaim_priority = (i16)ReclaimClass::Service; }
    if (!p->space.initialize()) { abandonProcess(*p); return S_LIMIT; }
    p->space.pd = paging_user_create();
    if (!p->space.pd || p->kernelStack.allocate() != S_OK) {
      abandonProcess(*p);
      return S_NOMEM;
    }
    RunData* run = completion >= 0 ? completions[objects[completion].value].run : 0;
    if (run && groupParent) {
      constexpr int ChildPriorityOffset = 100;
      int score = groupParent->reclaim_priority + ChildPriorityOffset;
      const int maxScore = (int)ReclaimClass::Background;
      const int minScore = (int)ReclaimClass::Foreground;
      if (score > maxScore) { score = maxScore; }
      else if (score < minScore) { score = minScore; }
      p->reclaim_priority = (i16)score;
    }
#ifdef SINO_SHELL_BRIDGE
    // 仅按只读 /boot 节点身份和精确模式启用；可写副本、普通镜像无此能力。
    const char* probe_mode = arguments;
    if (run) {
      probe_mode = run->cli.argc == 1 ? run->cli.bytes : "";
    }
    if (policy == PROCESS_STRICT && n == vfs_lookup("/boot/memv2.snx") &&
      streq(probe_mode, "oom-image")) {
      mmtest::arm(p->space.pd, mmtest::Stage::Image, 8);
    }
    if (policy == PROCESS_STRICT && n == vfs_lookup("/boot/memv2.snx") &&
        streq(probe_mode, "oom-vma-image")) {
      mmtest::arm(p->space.pd, mmtest::Stage::Vma, 1);
    }
    if (policy == PROCESS_STRICT && n == vfs_lookup("/boot/fstest.snx") &&
      (streq(probe_mode, "anon-oom") || streq(probe_mode, "anon-fault-oom"))) {
      mmtest::arm(p->space.pd, mmtest::Stage::Anonymous, 1, true);
    }
#endif
    for (u32 offset = 0; offset < h->memory_bytes; offset += PAGE_SIZE) {
      phys_t page = allocateStartupPage(p, USER_BASE + offset, offset >= h->data_offset).page;
      if (!page) {
        abandonProcess(*p);
        return S_NOMEM;
      }
      u32 length = h->image_bytes > offset ? h->image_bytes - offset : 0;
      if (length > PAGE_SIZE) {
        length = PAGE_SIZE;
      }
      if (length) {
        void* mapped = kmap(page);
        memcpy(mapped, bytes + offset, length);
        kunmap(mapped);
      }
    }
    u32 imageBytes = 0;
    int status = register_mapping(p, USER_BASE, h->data_offset, VmaType::Image, false, true);
    if (!page_ceil_checked(h->memory_bytes, &imageBytes)) { status = S_INVALID; }
    if (status == S_OK && imageBytes > h->data_offset) {
      status = register_mapping(p, USER_BASE + h->data_offset, imageBytes - h->data_offset, VmaType::Image, true);
    }
    if (status != S_OK) { abandonProcess(*p); return status; }
    phys_t params_page = allocateStartupPage(p, USER_ARGUMENTS, 0).page;
    if (!params_page) {
      abandonProcess(*p);
      return S_NOMEM;
    }
    char executable[128];
    vfs_path(n, executable);
    status = register_mapping(p, USER_ARGUMENTS, PAGE_SIZE, VmaType::Params, false);
    if (status != S_OK) { abandonProcess(*p); return status; }
    u8* params = (u8*)kmap(params_page);
    memcpy(params, arguments, strlen(arguments) + 1);
    memcpy(params + 256, executable, strlen(executable) + 1);
    kunmap(params);
    status = alloc_user_stack(p, USER_MAIN_STACK_TOP);
    if (status != S_OK) {
      abandonProcess(*p);
      return status;
    }
#ifdef SINO_SHELL_BRIDGE
    // The completion parent needs the existing compatibility launch authority.
    // Its exact read-only probe selector may inject preparation failure too.
    if ((policy == PROCESS_STRICT || streq(probe_mode, "wait-completion")) && nodes[n].readonly && nodes[n].boot >= 0 &&
        n == vfs_lookup("/boot/reclaim.snx")) {
      const bool copy = streq(probe_mode, "copy");
      if (streq(probe_mode, "cleanup-gate") || streq(probe_mode, "cleanup-timeout")) {
        pr_debug("MM CLEANUP pd="); pr_debug_hex(virt_to_phys(p->space.pd)); pr_debug("\n");
      }
      if (streq(probe_mode, "range-rollback")) { mmtest::arm(p->space.pd, mmtest::Stage::Fragment, 1); }
      p->space.traceRange = streq(probe_mode, "mp-retry-write") || streq(probe_mode, "range-metadata") || streq(probe_mode, "range-cancel") ||
        streq(probe_mode, "range-unmap") || streq(probe_mode, "range-rollback") ||
        streq(probe_mode, "range-gate") || streq(probe_mode, "range-timeout");
      if (p->space.traceRange) { pr_debug("MM RANGE pd="); pr_debug_hex(virt_to_phys(p->space.pd)); pr_debug("\n"); }
      const bool repeat = streq(probe_mode, "fault");
      if (copy || repeat || streq(probe_mode, "protect") || streq(probe_mode, "mp-retry-read") ||
          streq(probe_mode, "pool-recovery") || streq(probe_mode, "pool-recovery-fail") ||
          streq(probe_mode, "pool-release")) {
        p->reclaim_priority = (i16)ReclaimClass::Service;
      }
      // These probes use global admission as a barrier while exercising pool allocation.
      p->poolProbeProtected = streq(probe_mode, "pool-populate") || streq(probe_mode, "pool-denied");
      if (streq(probe_mode, "budget-fair")) {
        p->reclaim_priority = (i16)ReclaimClass::Service;
        mmtest::arm(p->space.pd, mmtest::Stage::HighFallback, 512, true);
      } else if (streq(probe_mode, "wait-pipe") || streq(probe_mode, "wait-retry") ||
          streq(probe_mode, "wait-timeout") || streq(probe_mode, "wait-close") ||
          streq(probe_mode, "wait-cancel") || streq(probe_mode, "wait-unmap") || streq(probe_mode, "wait-completion") ||
          streq(probe_mode, "wait-join") || streq(probe_mode, "wait-join-timeout") ||
          streq(probe_mode, "wait-peer-close") || streq(probe_mode, "wait-terminal") ||
          streq(probe_mode, "wait-terminal-hard")) {
        mmtest::arm(p->space.pd, mmtest::Stage::Anonymous,
          streq(probe_mode, "wait-retry") || streq(probe_mode, "wait-timeout") ? 1 : 0,
          streq(probe_mode, "wait-close") || streq(probe_mode, "wait-peer-close") ||
          streq(probe_mode, "wait-unmap") || streq(probe_mode, "wait-cancel") ||
          streq(probe_mode, "wait-terminal-hard"));
      } else if (streq(probe_mode, "wait-table")) {
        mmtest::arm(p->space.pd, mmtest::Stage::Table, 0);
      } else if (copy || repeat || streq(probe_mode, "retry") || streq(probe_mode, "mp-retry-read") || streq(probe_mode, "mp-retry-write")) {
        mmtest::arm(p->space.pd, mmtest::Stage::ReclaimData, 0, repeat);
      } else if (streq(probe_mode, "e1-oom")) {
        mmtest::arm(p->space.pd, mmtest::Stage::Fragment, 1);
      } else if (streq(probe_mode, "e2-oom")) {
        mmtest::arm(p->space.pd, mmtest::Stage::Fragment, 0);
      } else if (streq(probe_mode, "table-copy") || streq(probe_mode, "table-fault") ||
                 streq(probe_mode, "table-fault-hard") || streq(probe_mode, "table-peers") ||
                 streq(probe_mode, "table-cancel")) {
        mmtest::arm(p->space.pd, mmtest::Stage::Table, 0, streq(probe_mode, "table-fault-hard"));
      } else if (streq(probe_mode, "table-pressure")) {
        mmtest::arm(p->space.pd, mmtest::Stage::TablePressure, 0);
      } else if (streq(probe_mode, "pool-recovery") || streq(probe_mode, "pool-recovery-fail")) {
        const auto next = streq(probe_mode, "pool-recovery-fail") ? mmtest::Stage::MigrationHigh
                                                                : mmtest::Stage::HighFallback;
        mmtest::arm(p->space.pd, mmtest::Stage::HighFallback, 0, false, next);
        pr_debug("MM POOL OWNER pd=");
        pr_debug_hex(virt_to_phys(p->space.pd));
        pr_debug("\n");
      } else if (streq(probe_mode, "pool-hold-low")) {
        mmtest::arm(p->space.pd, mmtest::Stage::HighFallback, 0, false, mmtest::Stage::HighFallback);
      }
    }
    if (policy == PROCESS_STRICT && n == vfs_lookup("/boot/poltest.snx") &&
      (streq(arguments, "paging-c") || streq(arguments, "paging-c-fault") ||
      streq(arguments, "paging-c-oom"))) {
      int status = paging_probe_setup(p, streq(arguments, "paging-c-oom"));
      if (status != S_OK) {
        abandonProcess(*p);
        return status;
      }
      check_launch_mappings(p);
    }
    if (policy == PROCESS_STRICT && n == vfs_lookup("/boot/memv2.snx")) {
      if (streq(probe_mode, "wide")) { check_launch_mappings(p); }
      // Each worker failure probe first creates and joins one worker to sample its address.
      if (streq(probe_mode, "oom-vma-guard")) { mmtest::arm(p->space.pd, mmtest::Stage::Vma, 2); }
      else if (streq(probe_mode, "oom-vma-stack")) { mmtest::arm(p->space.pd, mmtest::Stage::Vma, 3); }
      else if (streq(probe_mode, "oom-stack-data")) { mmtest::arm(p->space.pd, mmtest::Stage::Image, UserStackBytes / PAGE_SIZE + 2); }
      else if (streq(probe_mode, "oom-stack-object")) { mmtest::arm(p->space.pd, mmtest::Stage::ThreadObject, 1); }
    }
#endif
    if (run) {
      if (run->pending_directory) {
        int h = handle_open(p->handles, (int)run->pending_directory - 1, run->directory_rights);
        if (h < 0) { abandonProcess(*p); return h; }
        p->directory = (u32)h;
        run->pending_directory = 0; /* Transfer the pending reference to the child. */
      }
      u32* handles[3] = {&run->cli.in, &run->cli.out, &run->cli.err};
      for (int i = 0; i < 3; i++) {
        int bound = run->pending_pipe[i] != 0;
        int stream = bound ? (int)run->pending_pipe[i] - 1
        : object_new(ObjType::STREAM, completion * 3 + i);
        if (stream < 0) { abandonProcess(*p); return stream; }
        if (!bound) {
          objects[completion].refs++;
        } /* Finite streams pin the run. */
        int handle = handle_open(p->handles, stream, i == 0 ? 1 : 2);
        if (handle < 0) {
          if (!bound) {
            object_unref(stream);
          }
          abandonProcess(*p); return handle;
        }
        if (bound) {
          run->pending_pipe[i] = 0;
        } /* Reference now belongs to child. */
        *handles[i] = (u32)handle;
      }
    }
    // 提交之后不再执行会失败的资源分配；完整 PID 先绑定完成记录，再进入就绪队列。
    p->pid = processIds.commit((u32)reserved);
    if (!p->pid) { panic("PID commit state", reserved, 0); }
    p->group_id = groupParent ? groupParent->group_id : p->pid;
    identifier_stats.processes++;
    p->completion_object = (u32)(completion + 1);
    if (completion >= 0) {
      completions[objects[completion].value].result.pid = p->pid;
    }
    p->policy = policy;
    p->input_frontend = p->workspace_frontend = console;
    p->state = 1; p->life = ProcessLife::Live;
    if (p->reclaim_priority >= 0 && page_watermark_low() == PageWatermark::Critical) {
      requestPoolReclaim();
    }
    p->caps = caps & 7; /* Boot utilities have no write, network or management
    grant, regardless of launcher. */
    u32 j = 0;
    while (nodes[n].name[j] && j < 31) {
      p->name[j] = nodes[n].name[j];
      j++;
    }
    p->thread[0].initialize(p, 0, USER_BASE + h->entry, USER_MAIN_STACK_TOP);
    if (run && run->timed) {
      armTimer(p->timer, run->deadline, TimerKind::Run, p);
    }
    pr_debug("PROCESS start ");
    pr_debug(p->name);
    pr_debug(" pid=");
    pr_debug_hex(p->pid);
    pr_debug(" reclaim=");
    pr_debug_hex((u32)(i32)p->reclaim_priority);
    pr_debug("\n");
    if (groupParent) {
      pr_debug("PROCESS group pid=");
      pr_debug_hex(p->pid);
      pr_debug(" id=");
      pr_debug_hex(p->group_id);
      pr_debug("\n");
    }
    return (int)p->pid;
  }
  /* Both old tracked launches and bounded runs use the same startup transaction. */
  int launchConsole(void) {
    return launch_policy("/boot/conhost.snx", 0, "", PROCESS_COMPAT, -1, true);
  }
  static int tracked_launch(Handle* owner, const char* path, const char* args, RunData* run,
                            const Process* groupParent = nullptr) {
    int slot;
    for (slot = 0; slot < PROCESS_COMPLETIONS && completions[slot].used; slot++){
      ;
    }
    if (slot == PROCESS_COMPLETIONS) { run_free(run); return S_LIMIT; }
    completions[slot].used = 1;
    completions[slot].run = run;
    int object = object_new(ObjType::PROCESS, slot);
    if (object < 0) { completionRelease(slot); return object; }
    int handle = handle_open(owner, object, PROCESS_WAIT | PROCESS_CANCEL);
    if (handle < 0) { object_unref(object); return handle; }
    objects[object].refs++;
    bool adopted = false;
    int pid = launch_policy(path, 0, args, PROCESS_STRICT, object, false, groupParent, &adopted);
    if (pid < 0) {
      handle_close(owner, (u32)handle);
      if (!adopted) { object_unref(object); }
      return pid;
    }
    return handle;
  }
  int interactiveResult(Handle* owner, u32 handle,
    ProcessCompletion* out) {
    Object* o = handle_get(owner, handle, ObjType::PROCESS, PROCESS_WAIT);
    if (!o) {
      return S_BADHANDLE;
    }
    if (!completions[o->value].complete) {
      return S_AGAIN;
    }
    *out = completions[o->value].result;
    return 0;
  }
  int interactiveStart(Handle* owner, const InteractiveSpec* spec,
    int directory, void* session, u32 shellPid, u32* pid) {
    if (spec->size != sizeof(*spec) || spec->version != 1 ||
      spec->argc > RUN_ARGC || spec->bytes > RUN_ARGS ||
      (spec->rights & ~(FS_RIGHTS & ~FS_DELEGATE)) ||
      (!directory && spec->rights)) {
      return S_INVALID;
    }
    u32 next = 0;
    for (u32 i = 0; i < spec->argc; i++) {
      if (spec->offsets[i] != next || next >= spec->bytes) {
        return S_INVALID;
      }
      while (next < spec->bytes && spec->argv[next]) {
        next++;
      }
      if (next == spec->bytes) {
        return S_INVALID;
      }
      next++;
    }
    if (next != spec->bytes) {
      return S_INVALID;
    }
    int reader = spec->program == IX_READTOOLS || spec->program == IX_BOOTTOOLS;
    int boot_copy = spec->program == IX_BOOTCOPY;
    int writer = spec->program == IX_WRITETOOLS || boot_copy;
    const char* path = spec->program==IX_SHELL ? "/boot/gsh.snx" : spec->program==IX_COMMAND ? "/boot/gcmd.snx" : writer ? "/boot/writer.snx" : reader ? "/boot/tview.snx" : "/boot/brokerqa.snx";
    if (spec->program != 1 && spec->program != 2 && spec->program!=IX_SHELL && spec->program!=IX_COMMAND && !reader && !writer) {
      return S_DENIED;
    }
    if (spec->program != IX_SHELL && !writer &&
      (spec->rights & ~(FS_READ|FS_LOOKUP|FS_ENUM))) {
      return S_DENIED;
    }
    if (boot_copy &&
      spec->rights != (FS_READ | FS_LOOKUP | FS_WRITE | FS_CREATE)) {
      return S_DENIED;
    }
    if (spec->program == IX_COMMAND && spec->rights) {
      return S_DENIED;
    }
    int n = vfs_lookup(path);
    if (n < 0 || !nodes[n].readonly || nodes[n].boot < 0) {
      return S_DENIED;
    }
    const Process* shell = shellPid ? findProcess(shellPid) : nullptr;
    if (shellPid && (!shell || shell->state != 1 || !shell->interactive)) {
      return S_CLOSED;
    }
    int grant = -1;
    if (spec->rights) {
      grant = filesys_acquire_directory(owner, directory, spec->rights);
      if (grant < 0) {
        return grant;
      }
    }
    CliInfo* cli = (CliInfo*)kpage_alloc();
    if (!cli) {
      if (grant >= 0) {
        object_unref(grant);
      }
      return S_NOMEM;
    }
    cli->size = sizeof(*cli);
    cli->version = 1;
    cli->argc = spec->argc;
    cli->argv_bytes = spec->bytes;
    memcpy(cli->offsets, spec->offsets, sizeof(cli->offsets));
    memcpy(cli->bytes, spec->argv, spec->bytes);
    int h = tracked_launch(owner, path, "", nullptr, shell);
    if (h < 0) {
      kpage_free(cli);
      if (grant >= 0) {
        object_unref(grant);
      }
      return h;
    }
    Process* child = terminalTarget(owner, h);
    if (!child) {
      kpage_free(cli);
      if (grant >= 0) {
        object_unref(grant);
      }
      handle_close(owner, h);
      return S_IO;
    }
    *pid = child->pid;
    Handle* handles = child->handles;
    child->interactive = cli;
    int status = 0;
    if (grant >= 0) {
      status = handle_open(handles, grant, spec->rights);
      if (status >= 0) {
        child->directory = status;
      }
      else {
        object_unref(grant);
      }
    }
    if (status >= 0 && boot_copy) {
      status = filesys_boot_reader(handles);
      if (status >= 0) {
        child->boot_directory = status;
      }
    }
    if (status >= 0) {
      status = terminal_bind_interactive(session, handles, *pid, cli);
    }
    if (status < 0) {
      child->retire(PROCESS_CANCELED, 0);
      handle_close(owner, h);
      return status;
    }
    child->consoleCompletion = terminal::controlIdentity(session);
    return h;
  }
  void runLimits(RunLimits* out) {
    *out = (RunLimits){
      sizeof(RunLimits), 1,         RUN_COUNT, RUN_ARGC,   RUN_ARGS,
      RUN_BYTES,         RUN_BYTES, RUN_BYTES, RUN_IO_MAX, RUN_TIMEOUT_MAX};
  }
  int runStart(Handle* owner, const RunSpec* spec) {
    return runStartDirectory(owner, spec, 0, 0);
  }
  int runStartDirectory(Handle* owner, const RunSpec* spec, u32 directory, u32 rights) {
    return runStartBound(owner, spec, directory, rights, 0);
  }
  /* 【简化实现：运行记录与捕获耦合】即使三个标准流均绑定管道，仍占 RUN_COUNT
  * （当前 2）额度并分配三页有限输入/捕获缓冲，限制了多阶段管线。
  * 替换方向：将进程启动、完成观察与有限捕获分开，仅为使用捕获的角色分配
  * 缓冲；管线成员先全部启动，再统一等待，启动失败时关闭端点并回收已启动成员。 */
  int runStartBound(Handle* owner, const RunSpec* spec, u32 directory, u32 rights,
    const u32* streams, const Process* parent) {
    if (spec->size != sizeof(RunSpec) || spec->version != 1 || spec->flags ||
      spec->reserved || spec->argc > RUN_ARGC || spec->argv_bytes > RUN_ARGS ||
      spec->input_bytes > RUN_BYTES || spec->timeout_ticks > RUN_TIMEOUT_MAX ||
      (!spec->argc && spec->argv_bytes)) {
      return S_INVALID;
    }
    if ((!directory && rights) || (directory && !rights)) {
      return S_INVALID;
    }
    if (streams && streams[0] && spec->input_bytes) {
      return S_INVALID;
    }
    if (run_count >= RUN_COUNT) {
      return S_LIMIT;
    }
    RunData* run = (RunData*)kpage_alloc();
    if (!run) {
      return S_NOMEM;
    }
    run_count++;
    for (int i = 0; i < 3; i++) {
      run->buffer[i] = (u8*)kpage_alloc();
      if (!run->buffer[i]) { run_free(run); return S_NOMEM; }
    }
    /* Caller has bounded and validated these kernel/user input ranges. */
    const char* path = (const char*)spec->path;
    u32 path_size = 0;
    while (path_size < sizeof(run->path) && path[path_size]) {
      path_size++;
    }
    if (path_size == sizeof(run->path) || path[0] != '/' ||
      vfs_canonical(path, run->path) < 0) { run_free(run); return S_INVALID; }
    run->cli.size = sizeof(CliInfo); run->cli.version = 1;
    run->cli.argc = spec->argc; run->cli.argv_bytes = spec->argv_bytes;
    if (spec->argc) {
      memcpy(run->cli.offsets, (void*)spec->offsets, spec->argc * 4);
    }
    if (spec->argv_bytes) {
      memcpy(run->cli.bytes, (void*)spec->argv, spec->argv_bytes);
    }
    u32 next = 0;
    for (u32 i = 0; i < spec->argc; i++) {
      if (run->cli.offsets[i] != next || next >= spec->argv_bytes) { run_free(run); return S_INVALID; }
      while (next < spec->argv_bytes && run->cli.bytes[next]) {
        next++;
      }
      if (next == spec->argv_bytes) { run_free(run); return S_INVALID; }
      next++;
    }
    if (next != spec->argv_bytes) { run_free(run); return S_INVALID; }
    run->input_bytes = spec->input_bytes;
    if (spec->input_bytes) {
      memcpy(run->buffer[0], (void*)spec->input, spec->input_bytes);
    }
    run->timed = spec->timeout_ticks != 0;
    run->deadline = ticks + spec->timeout_ticks;
    if (directory) {
      int object = filesys_acquire_directory(owner, directory, rights);
      if (object < 0) { run_free(run); return object; }
      run->pending_directory = (u32)object + 1;
      run->directory_rights = rights;
    }
    if (streams) {
      for (int i = 0; i < 3; i++) {
        if (streams[i]) {
          int object = pipe_acquire(owner, streams[i], i != 0);
          if (object < 0) { run_free(run); return object; }
          run->pending_pipe[i] = (u32)object + 1;
        }
      }
    }
    return tracked_launch(owner, run->path, "", run, parent);
  }
  static int run_result(const Object* object, RunResult* out) {
    int slot = object->value;
    RunData* run = completions[slot].run;
    if (!run) {
      return S_INVALID;
    }
    if (!completions[slot].complete) {
      return S_AGAIN;
    }
    *out = (RunResult){completions[slot].result, run->input_position,
      run->length[0], run->length[1], run->incomplete};
    return 0;
  }
  int runResult(Handle* owner, u32 handle, RunResult* out) {
    Object* object = handle_get(owner, handle, ObjType::PROCESS, PROCESS_WAIT);
    return object ? run_result(object, out) : S_BADHANDLE;
  }
  int runRead(Handle* owner, u32 handle, u32 role, u32 offset, void* out, u32 cap) {
    RunResult result;
    int status = runResult(owner, handle, &result);
    if (status) {
      return status;
    }
    if (role < 1 || role > 2 || cap > RUN_IO_MAX) {
      return S_INVALID;
    }
    Object* object = handle_get(owner, handle, ObjType::PROCESS, PROCESS_WAIT);
    RunData* run = completions[object->value].run;
    if (offset > run->length[role - 1]) {
      return S_INVALID;
    }
    u32 bytes = run->length[role - 1] - offset;
    if (bytes > cap) {
      bytes = cap;
    }
    if (bytes) {
      memcpy(out, run->buffer[role] + offset, bytes);
    }
    return (int)bytes;
  }
  int cancelOwned(Handle* owner, u32 handle) {
    Object* object = handle_get(owner, handle, ObjType::PROCESS, PROCESS_CANCEL);
    if (!object) {
      return S_BADHANDLE;
    }
    if (completions[object->value].complete) {
      return 0;
    }
    Process* process = completionProcess(*object);
    if (!process) {
      return S_NOTFOUND;
    }
    process->retire(PROCESS_CANCELED, 0);
    return S_OK;
  }
  Process* terminalTarget(Handle* owner, u32 handle) {
    Object* object = handle_get(owner, handle, ObjType::PROCESS, PROCESS_WAIT | PROCESS_CANCEL);
    if (!object || completions[object->value].complete) {
      return nullptr;
    }
    Process* process = completionProcess(*object);
    return process && process->state == 1 && process->policy == PROCESS_STRICT
      ? process : nullptr;
  }
  Handle* interactiveHandles(u32 pid) {
    Process* p = findProcess(pid);
    return p && p->state == 1 && p->interactive ? p->handles : nullptr;
  }
  void terminalForeground(u32 pid, bool foreground) {
    Process* p = findProcess(pid);
    if (!p || p->state != 1 || !p->interactive) {
      return;
    }
    const i16 priority = (i16)(foreground ? ReclaimClass::Foreground
                                          : ReclaimClass::InteractiveBackground);
    if (p->reclaim_priority != priority) {
      p->reclaim_priority = priority;
      requestPoolReclaim();
      pr_debug("PROCESS foreground ");
      pr_debug(p->name);
      pr_debug(" pid=");
      pr_debug_hex(pid);
      pr_debug(" reclaim=");
      pr_debug_hex((u32)(i32)priority);
      pr_debug("\n");
    }
  }
  int terminalCancel(u32 pid) {
    Process* p = findProcess(pid);
    if (!p) { return S_NOTFOUND; }
    p->retire(PROCESS_CANCELED, 0);
    return S_OK;
  }
  int kill(u32 pid, i32 code) {
    Process* p = findProcess(pid);
    if (!p) { return S_NOTFOUND; }
    if (p->state != 2) { p->retire(PROCESS_KILLED, code); }
    return S_OK; // First terminal event wins, including pending reaping.
  }
  static int homepath(u32 address, char* path, int writing) {
    char raw[VFS_PATH];
    u32* user_pd = current->space.pd;
    UACCESS_TRY(copy_string_from_user(user_pd, raw, address, sizeof(raw)));
    if (raw[0] != '/') {
      return S_INVALID;
    }
    if (vfs_canonical(raw, path) < 0) {
      return S_INVALID;
    }
    if (!writing) {
      return 0;
    }
    if (!(current->caps & CAP_HOME)) {
      return S_DENIED;
    }
    const char* home = "/home/user/";
    for (u32 i = 0; home[i]; i++) {
      if (path[i] != home[i]) {
        return S_DENIED;
      }
    }
    return 0;
  }
  void leave(Frame* f) {
    Thread* t = &current->thread[currentThread];
    memcpy(&t->saved, f, sizeof(UserFrame));
    user_switch_out = 1;
    paging_activate_kernel();
  }
  static Object* pipe_handle(u32 handle, int reading) {
    return handle_get(current->handles, handle, reading ? ObjType::PIPE_READ : ObjType::PIPE_WRITE,
      reading ? 1 : 2);
  }
  static int transfer_pipe(Object* endpoint, int reading, u32 buffer, u32 bytes) {
    if (bytes > RUN_IO_MAX) {
      return S_INVALID;
    }
    if (bytes) {
      UACCESS_TRY(uaccess_prepare(current->space.pd, buffer, bytes, reading ? UserAccess::WRITE : UserAccess::READ));
    }
    int result = pipe_transfer(endpoint, reading, (void*)buffer, bytes);
    if (result > 0) {
      pipeWake(endpoint);
      u32 peer = pipe_peer(endpoint);
      if (peer) { pipeWake(&objects[peer - 1]); }
    }
    return result;
  }
  static int user_completion_result(Frame* f, const Object* object) {
    int run_query = f->eax == SYS_RUN_RESULT;
    if (!object) {
      return S_BADHANDLE;
    }
    u32 bytes = run_query ? sizeof(RunResult) : sizeof(ProcessCompletion);
    if (f->edx == RESULT_BLOCK_FLAG ? f->esi > STREAM_WAIT_MAX : f->edx < bytes) {
      return S_INVALID;
    }
    UACCESS_TRY(uaccess_prepare(current->space.pd, f->ecx, bytes, UserAccess::WRITE));
    if (!object) {
      return S_BADHANDLE;
    }
    if (run_query) {
      RunResult result;
      int status = run_result(object, &result);
      if (status == S_OK) {
        memcpy((void*)f->ecx, &result, bytes);
      }
      return status;
    }
    if (!completions[object->value].complete) {
      return S_AGAIN;
    }
    memcpy((void*)f->ecx, &completions[object->value].result, bytes);
    return S_OK;
  }
  static ids::Counter<0x0fffffffu> threadGeneration;
  static bool threadCode(u32 address) {
    if (address < USER_BASE + sizeof(NativeHeader)) { return false; }
    const VmaNode* node = mm::vma_find(current->space.vma_root, address / PAGE_SIZE);
    return node && node->type == VmaType::Image && node->hasFlag(VmaNode::Flag::Execute) &&
           paging_user_flags(current->space.pd, address) == (PAGE_PRESENT | PAGE_USER);
  }
  static Thread* threadTarget(u32 tid) {
    u32 slot = (tid & 7u) - 1;
    if (slot >= MaxThreads) { return nullptr; }
    Thread& t = current->thread[slot];
    return t.tid == tid && tid && t.state != ThreadState::UNUSED ? &t : nullptr;
  }
  static int createThread(u32 address, u32 bytes, u32 reserved) {
    if (bytes != sizeof(ThreadCreateSpec) || reserved) { return S_INVALID; }
    ThreadCreateSpec spec;
    UACCESS_TRY(copy_from_user(current->space.pd, &spec, address, sizeof(spec)));
    if (spec.size != sizeof(spec) || spec.version != 1 || spec.flags > 1 ||
        !threadCode(spec.entry) || !threadCode(spec.trampoline)) { return S_INVALID; }
    // 28 位全局代数 + 3 位槽号；不回绕。提交前的失败不消耗 TID。
    if (!threadGeneration.available()) { identifier_stats.threadLimits++; return S_LIMIT; }
    for (u32 slot = 1; slot < MaxThreads; slot++) {
      Thread& t = current->thread[slot];
      if (t.state != ThreadState::UNUSED) { continue; }
      constexpr u32 stackPages = (UserStackBytes + UserStackGuardBytes) / PAGE_SIZE;
      u32 guardPage;
      // TODO(8.7审查)：栈槽窗口直接用常量，不经 space.layout（layout 只记录整个保留窗口）；
      // 布局要按进程变化时，先把工作栈窗口并入 AddressLayout。
      if (!mm::vma_find_gap(current->space.vma_root, USER_MAIN_STACK_TOP / PAGE_SIZE,
                           USER_STACK_END / PAGE_SIZE, stackPages, guardPage)) { return S_LIMIT; }
      const u32 top = (guardPage + stackPages) * PAGE_SIZE;
      int result = alloc_user_stack(current, top);
      if (result != S_OK) { return result; }
      const u32 initial[] = {0, spec.entry, spec.argument};
      result = copy_to_user(current->space.pd, top - sizeof(initial), initial, sizeof(initial));
      int object = -1;
      if (result == S_OK && spec.flags == (u32)ThreadCreateFlags::Joinable) {
#ifdef SINO_SHELL_BRIDGE
        if (mmtest::fail(current->space.pd, mmtest::Stage::ThreadObject)) { object = S_LIMIT; }
        else
#endif
        { object = object_new(ObjType::THREAD, (int)&t); }
        if (object < 0) { result = object; }
      }
      if (result != S_OK) {
        release_user_stack(current, top);
        return result;
      }
      const u32 tid = (threadGeneration.issue() << 3) | (slot + 1);
      identifier_stats.threads++;
      t.initialize(current, slot, spec.trampoline, top, sizeof(initial), tid, (u32)(object + 1));
      return (int)tid;
    }
    return S_LIMIT;
  }
  int joinResult(Thread& caller, Frame& f) {
    const bool blocking = f.edx == THREAD_JOIN_BLOCK_FLAG;
    if (blocking ? f.esi > STREAM_WAIT_MAX : f.edx < sizeof(ThreadResult)) { return S_INVALID; }
    Thread* target = threadTarget(f.ebx);
    if (!target) { return S_BADHANDLE; }
    if (target == &caller || !target->joinObject) { return S_INVALID; }
    if (target->joiner && target->joiner != &caller) { return S_BUSY; }
    if (blocking) {
      target->joiner = &caller;
      caller.joinTarget = target;
    }
    UACCESS_TRY(uaccess_prepare(current->space.pd, f.ecx, sizeof(ThreadResult), UserAccess::WRITE));
    if (target->state != ThreadState::EXITED) { return S_AGAIN; }
    ThreadResult result{sizeof(result), 1, target->tid, target->exitCode};
    UACCESS_TRY(copy_to_user(current->space.pd, f.ecx, &result, sizeof(result)));
    // 结果完整写入后才消费记录；通知或超时都不会提前领取结果。
    caller.releaseJoinClaim();
    target->dropJoinRecord();
    target->tid = 0;
    target->state = ThreadState::UNUSED;
    return S_OK;
  }
  static int detachThread(u32 tid, u32 reserved1, u32 reserved2) {
    if (reserved1 || reserved2) { return S_INVALID; }
    Thread* t = threadTarget(tid);
    if (!t) { return S_BADHANDLE; }
    if (!t->joinObject) { return S_INVALID; }
    if (t->joiner) { return S_BUSY; }
    t->dropJoinRecord();
    if (t->state == ThreadState::EXITED) {
      t->state = ThreadState::UNUSED;
      t->tid = 0;
    }
    return S_OK;
  }
  static void exitThread(Frame* f, int code) {
    Thread& t = current->thread[currentThread];
    t.cancel();
    release_user_stack(current, t.stackTop);
    t.stackTop = 0;
    t.exitCode = code;
    if (t.joinObject) {
      t.state = ThreadState::EXITED;
      notify(t.joinObject, WaitReason::JOIN, true);
    } else {
      t.tid = 0;
    }
    bool live = false;
    for (const auto& thread : current->thread) {
      if (thread.state != ThreadState::UNUSED && thread.state != ThreadState::EXITED) { live = true; }
    }
    if (!live) { current->retire(PROCESS_EXITED, code); }
    leave(f);
  }
  static bool isTerminalWait(WaitReason reason) {
    return reason == WaitReason::TERM_READ || reason == WaitReason::TERM_INPUT ||
           reason == WaitReason::TERM_WRITE || reason == WaitReason::TERM_EDIT_ACK ||
           reason == WaitReason::IX_RESULT;
  }
  static bool waitNeeded(int result) {
    const auto failure = current->thread[currentThread].memory.failure;
    return result == S_AGAIN || (result == S_NOMEM &&
      (failure == UserPageStatus::DataNoMemory || failure == UserPageStatus::TableNoMemory));
  }
  static void blockWait(Frame* frame, u32 object, WaitReason reason, u32 timeout, int result, u32 handle = 0) {
    Thread& thread = current->thread[currentThread];
    thread.block(object, reason, timeout, handle);
    if (result == S_NOMEM && parkMemoryWait(frame)) { return; }
    leave(frame);
  }
  static void blockTerminal(Frame* frame, const Object* client, const TerminalRequest& request,
                            WaitReason reason, u32 timeout, int result) {
    Thread& thread = current->thread[currentThread];
    thread.waitTerminal = request;
    blockWait(frame, (u32)(client - objects) + 1, reason, timeout, result, request.handle);
  }
  static bool validConsoleWait(const ConsoleWaitRequest& request) {
    const u32 interests = request.interests;
    if (!interests || (interests & ~CONSOLE_INTERESTS) ||
        ((interests & CONSOLE_KEY) && (interests & CONSOLE_INPUT_RETRY)) ||
        !request.shell || (!!request.child != !!(interests & CONSOLE_CHILD_DONE))) {
      return false;
    }
    if (!(interests & CONSOLE_INPUT_RETRY)) {
      return !request.input_type && !request.input_value;
    }
    switch (request.input_type) {
      case TERM_TEXT: return request.input_value <= 255;
      case TERM_KEY: return request.input_value != 0;
      case TERM_EOF:
      case TERM_CANCEL: return !request.input_value;
      default: return false;
    }
  }
  static int consoleWaitReady(const Object& control, const ConsoleWaitRequest& request) {
    const Object* root = handle_get(current->handles, request.shell, ObjType::PROCESS, PROCESS_WAIT);
    const Object* child = request.child
      ? handle_get(current->handles, request.child, ObjType::PROCESS, PROCESS_WAIT) : nullptr;
    if (!root || (request.child && !child)) {
      return S_BADHANDLE;
    }
    const auto& shell = completions[root->value];
    u32 completed = shell.complete ? (u32)CONSOLE_SHELL_DONE : 0u;
    u32 childPid = 0;
    if (child) {
      const auto& command = completions[child->value];
      childPid = command.result.pid;
      if (command.complete) {
        completed |= CONSOLE_CHILD_DONE;
      }
    }
    return terminal::consoleReady(control, request, shell.result.pid, childPid, completed);
  }
  int retryWait(Thread* t) {
    if (accessClosed(*t->process)) { parkAccess(*t); return 0; }
    u32 now = ticks;
    int result = S_TIMEOUT;
    // 超时裁决的重审见 expireTimers() 中的 TODO；当前仍保持到期优先。
    if (!t->waitExpired(now)) {
      Frame* f = &t->saved.frame;
      if (t->waitOp == WaitReason::COMPLETION) {
        Object* object = handle_get(current->handles, f->ebx, ObjType::PROCESS, PROCESS_WAIT);
        result = user_completion_result(f, object);
      } else if (t->waitOp == WaitReason::JOIN) {
        result = joinResult(*t, *f);
      } else if (t->waitOp == WaitReason::EVENT) {
        Object* event = handle_get(current->handles, f->ebx, ObjType::EVENT, 1);
        result = !event ? S_BADHANDLE : event->value ? S_OK : S_AGAIN;
      } else if (t->waitOp == WaitReason::CONSOLE) {
        const auto& request = t->waitConsole;
        const Object* control = handle_get(current->handles, request.control, ObjType::TERM_CONTROL, 1);
        if (!current->input_frontend) {
          result = S_DENIED;
        } else if (!control || (u32)(control - objects) + 1 != t->waitObject ||
                   control->generation != t->waitGeneration) {
          result = S_CLOSED;
        } else {
          result = consoleWaitReady(*control, request);
        }
      } else {
        if (isTerminalWait(t->waitOp)) {
          TerminalRequest query{TERM_READY, t->waitTerminal.handle, 0, 0, 0, 0};
          const int ready = t->memory.recheck &&
            (t->waitOp == WaitReason::TERM_READ || t->waitOp == WaitReason::TERM_WRITE)
            ? terminal_call(current->handles, current->pid, current->policy, &query, current->space.pd) : 0;
          // A terminal condition requiring no transfer needs no output page.
          result = ready >= 0 && (ready & STREAM_HANGUP) &&
            (t->waitOp == WaitReason::TERM_WRITE || !(ready & STREAM_READABLE)) ? S_CLOSED :
            terminal_call(current->handles, current->pid, current->policy, &t->waitTerminal, current->space.pd);
        } else {
          int reading = t->waitOp == WaitReason::PIPE_READ;
          Object* endpoint = pipe_handle(f->ebx, reading);
          const int ready = endpoint && t->memory.recheck ? pipe_ready(endpoint) : 0;
          result = !endpoint ? S_BADHANDLE : reading && (ready & STREAM_EOF) ? 0 :
            !reading && (ready & STREAM_HANGUP) ? S_CLOSED :
            transfer_pipe(endpoint, reading, f->ecx, f->edx & ~STREAM_BLOCK_FLAG);
        }
      }
    }
    if (result == S_NOMEM && parkMemoryWait(&t->saved.frame, false)) { return 0; }
    if (result == S_AGAIN) {
      /* Another waiter may have transferred first. Keep the original deadline. */
      t->reblock();
      return 0;
    }
    t->finishWait(result, now);
    return 1;
  }
  /* Allow local mechanisms, public queries and explicitly authorized objects.
  * New calls are denied until reviewed; old ambient paths cannot bypass this. */
  static int strict_call(u32 call) {
    switch (call) {
    case SYS_EXIT: case SYS_YIELD: case SYS_LOG: case SYS_TICKS:
    case SYS_CLOSE: case SYS_DUP:
    case SYS_THREAD_CREATE: case SYS_THREAD_JOIN: case SYS_THREAD_DETACH: case SYS_THREAD_EXIT_CODE:
    case SYS_EVENT_CREATE: case SYS_EVENT_SET: case SYS_EVENT_WAIT: case SYS_EVENT_WAIT_BLOCK:
    case SYS_DIRECTORY_COMMIT: case SYS_TIME: case SYS_CALENDAR: case SYS_UI_LANGUAGE:
    case SYS_SYSTEM_INFO: case SYS_START_INFO:
    case SYS_PROCESS_RESULT: case SYS_PROCESS_CANCEL: case SYS_PROCESS_GROUP:
    case SYS_CLI_INFO: case SYS_STREAM_READ: case SYS_STREAM_WRITE:
    case SYS_RUN_RESULT: case SYS_RUN_READ: case SYS_RUN_LIMITS:
    case SYS_START_DIRECTORY: case SYS_OPEN_AT:
    case SYS_FILE_READ_AT: case SYS_FILE_WRITE_AT: case SYS_FILE_STAT:
    case SYS_DIR_READ: case SYS_REMOVE_AT: case SYS_RENAME_AT:
    case SYS_FILE_STAGE: case SYS_FILE_PUBLISH: case SYS_FILE_COMMIT:
    case SYS_PIPE_CREATE: case SYS_STREAM_READY: case SYS_PIPE_LIMITS:
    case SYS_TERMINAL:
    case SYS_ANON_MAP: case SYS_ANON_UNMAP: case SYS_ANON_UNMAP_RANGE: case SYS_MPROTECT:
    case SYS_ANON_PURGEABLE: case SYS_ANON_LOCK: case SYS_ANON_UNLOCK:
      return 1;
    default: return 0;
    }
  }
  u32 dispatchSyscall(Frame* f) {
    u32 a = f->ebx, b = f->ecx, c = f->edx;
    u32* user_pd = current->space.pd;
    char path[VFS_PATH];
    int n, r;
    Object* o;
    if (current->policy == PROCESS_STRICT && !strict_call(f->eax)) {
      return f->eax >= SYS_EXIT && f->eax < SYS_CALL_END ? S_DENIED : S_INVALID;
    }
    if (f->eax >= SYS_SOCKET && f->eax <= SYS_RECVFROM &&
      !(current->caps & CAP_NETWORK)) {
      return S_DENIED;
    }
    if ((f->eax >= SYS_DIR_GRANT && f->eax <= SYS_FILE_COMMIT && f->eax != SYS_START_DIRECTORY) || f->eax==SYS_DIRECTORY_COMMIT) {
      return filesys_call(current->handles, current->caps, f->eax, a, b, c,
        user_pd);
    }
    switch (f->eax) {
    case SYS_CONSOLE: {
        if (!current->input_frontend) {
          return S_DENIED;
        }
        if (a == (u32)ConsoleOp::ReadKey) {
          return b || c ? S_INVALID : key_read();
        }
        if (a == (u32)ConsoleOp::Wait) {
          ConsoleWaitRequest request;
          if (c != sizeof(request)) {
            return S_INVALID;
          }
          UACCESS_TRY(copy_from_user(user_pd, &request, b, sizeof(request)));
          if (!validConsoleWait(request)) {
            return S_INVALID;
          }
          const Object* control = handle_get(current->handles, request.control, ObjType::TERM_CONTROL, 1);
          if (!control) {
            return S_BADHANDLE;
          }
          const WaitKey key{(u32)(control - objects) + 1, control->generation, WaitReason::CONSOLE};
          if (waitOccupied(key)) {
            return S_BUSY;
          }
          r = consoleWaitReady(*control, request);
          if (r == S_AGAIN) {
            if ((request.interests & CONSOLE_KEY) && !terminal::armConsoleKeyboard(key)) {
              return S_BUSY;
            }
            Thread& thread = current->thread[currentThread];
            thread.waitConsole = request;
            thread.block(key.object, key.reason, 0);
            leave(f);
          }
          return r;
        }
        if (a != (u32)ConsoleOp::Present || c != sizeof(ConsoleFrame)) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, b, c, UserAccess::READ));
        const ConsoleFrame* frame = (const ConsoleFrame*)b;
        if (frame->cursor > CONSOLE_COLUMNS * CONSOLE_ROWS) {
          return S_INVALID;
        }
        console_present(frame->cells, frame->cursor);
        return S_OK;
      }
    case SYS_MPROTECT:
      return startRange(f, mm::TransactionKind::Protect, a, b, c);
    case SYS_ANON_MAP:
      return b || c ? (u32)S_INVALID : anon_map(current, a);
    case SYS_ANON_UNMAP:
      return b || c ? S_INVALID : startRange(f, mm::TransactionKind::UnmapAllocation, a, 0);
    case SYS_ANON_UNMAP_RANGE:
      return c ? S_INVALID : startRange(f, mm::TransactionKind::UnmapRange, a, b);
    case SYS_ANON_PURGEABLE:
      return c ? S_INVALID : anon_purgeable(current, a, (AnonPurgeableOp)b);
    case SYS_ANON_LOCK:
    case SYS_ANON_UNLOCK:
      return b || c ? S_INVALID : anon_lock(current, a, f->eax == SYS_ANON_LOCK);
    case SYS_RECLAIM_PRIORITY:
      if (!current->caps) {
        return S_DENIED;
      }
      if (c) {
        return S_INVALID;
      }
      switch ((ReclaimPriorityOp)a) {
      case ReclaimPriorityOp::Query: {
        const i32 priority = current->reclaim_priority;
        return copy_to_user(user_pd, b, &priority, sizeof(priority));
      }
      case ReclaimPriorityOp::Set:
        if (b > (u32)ReclaimClass::Background) {
          return S_INVALID;
        }
        if ((i32)b < current->reclaim_priority) {
          return S_DENIED;
        }
        if (current->reclaim_priority != (i16)b) {
          current->reclaim_priority = (i16)b;
          requestPoolReclaim();
        }
        return S_OK;
      }
      return S_INVALID;
    case SYS_WORKSPACE:
      if(!current->workspace_frontend || a || b || c){
        return S_DENIED;
      }
      return filesys_workspace(current->handles);
    case SYS_TERMINAL: {
        if (b!=sizeof(TerminalRequest) || c) {
          return S_INVALID;
        }
        TerminalRequest request;
        UACCESS_TRY(copy_from_user(user_pd, &request, a, sizeof(request)));
        WaitReason waitOp = WaitReason::NONE; u32 timeout = request.extra;
        if (request.op == TERM_READ && request.value == TERM_READ_BLOCK) {
          waitOp = WaitReason::TERM_READ;
          request.value = 0;
        } else if (request.op == TERM_WAIT_INPUT) {
          waitOp = WaitReason::TERM_INPUT;
        } else if ((request.op == TERM_EDIT || request.op == TERM_EDIT_STATUS) &&
                   request.extra == TERM_EDIT_BLOCK) {
          waitOp = WaitReason::TERM_EDIT_ACK;
          timeout = 0;
        } else if (request.op == IX_RESULT && (request.extra & IX_RESULT_BLOCK)) {
          waitOp = WaitReason::IX_RESULT;
          timeout &= ~IX_RESULT_BLOCK;
        }
        if (waitOp != WaitReason::NONE) {
          if (timeout > STREAM_WAIT_MAX) {
            return S_INVALID;
          }
          request.extra = 0;
        }
        r = terminal_call(current->handles, current->pid, current->policy, &request, user_pd);
        if (waitOp != WaitReason::NONE && waitNeeded(r)) {
          o = handle_get(current->handles, request.handle, ObjType::TERM_CLIENT, 0);
          if (o) { blockTerminal(f, o, request, waitOp, timeout, r); }
        }
        return r;
      }
    case SYS_PIPE_CREATE: {
        if (c < sizeof(PipePair)) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, b, sizeof(PipePair), UserAccess::WRITE));
        PipePair pair; r = pipe_create(current->handles, a, &pair);
        if (!r) {
          memcpy((void*)b, &pair, sizeof(pair));
        }
        return r;
      }
    case SYS_PIPE_LIMITS: {
        if (c || b < sizeof(PipeLimits)) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, a, sizeof(PipeLimits), UserAccess::WRITE));
        PipeLimits limits; pipe_limits(&limits); memcpy((void*)a, &limits, sizeof(limits)); return 0;
      }
    case SYS_STREAM_READY: {
        if (b || c) {
          return S_INVALID;
        }
        if(handle_get(current->handles,a,ObjType::TERM_CLIENT,0)){
          TerminalRequest q={TERM_READY,a,0,0,0,0};
          return terminal_call(current->handles,current->pid,current->policy,&q,user_pd);
        }
        o = handle_get(current->handles, a, ObjType::PIPE_READ, 1);
        if (!o) {
          o = handle_get(current->handles, a, ObjType::PIPE_WRITE, 2);
        }
        if (o) {
          return pipe_ready(o);
        }
        o = handle_get(current->handles, a, ObjType::STREAM, 0);
        if (!o || current->completion_object != (u32)(o->value / 3) + 1) {
          return S_BADHANDLE;
        }
        u32 role = (u32)o->value % 3;
        if (!handle_get(current->handles, a, ObjType::STREAM, role ? 2 : 1)) {
          return S_BADHANDLE;
        }
        RunData* run = completions[objects[o->value / 3].value].run;
        if (!role) {
          return STREAM_READABLE | (run->input_position == run->input_bytes ? STREAM_EOF : 0);
        }
        return run->length[role - 1] < RUN_BYTES ? STREAM_WRITABLE : STREAM_LIMIT;
      }
    case SYS_START_DIRECTORY: {
        if (a > 1 || b || c) {
          return S_INVALID;
        }
        u32 directory = a ? current->boot_directory : current->directory;
        if (!directory) {
          return S_NOTFOUND;
        }
        return handle_get(current->handles, directory, ObjType::DIRECTORY, 0)
        ? (int)directory : S_BADHANDLE;
      }
    case SYS_RUN_START: {
        if (c || (b != sizeof(RunSpec) && b != sizeof(RunSpecV2) && b != sizeof(RunSpecV3))) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, a, b, UserAccess::READ));
        RunSpec spec; memcpy(&spec, (void*)a, sizeof(spec));
        u32 directory = 0, rights = 0, streams[3] = {0, 0, 0};
        if (b >= sizeof(RunSpecV2)) {
          RunSpecV2 extended; memcpy(&extended, (void*)a, sizeof(extended));
          if (spec.size != b || spec.version != (b == sizeof(RunSpecV2) ? 2u : 3u) ||
            extended.reserved[0] || extended.reserved[1]) {
            return S_INVALID;
          }
          directory = extended.directory; rights = extended.directory_rights;
          spec.size = sizeof(spec); spec.version = 1;
        }
        if (b == sizeof(RunSpecV3)) {
          RunSpecV3 extended; memcpy(&extended, (void*)a, sizeof(extended));
          if (extended.reserved) {
            return S_INVALID;
          }
          streams[0] = extended.in; streams[1] = extended.out; streams[2] = extended.err;
        }
        if (spec.argc > RUN_ARGC || spec.argv_bytes > RUN_ARGS || spec.input_bytes > RUN_BYTES) {
          return S_INVALID;
        }
        UACCESS_TRY(copy_string_from_user(user_pd, path, spec.path, sizeof(path)));
        if (spec.argc) {
          UACCESS_TRY(uaccess_prepare(user_pd, spec.offsets, spec.argc * 4, UserAccess::READ));
        }
        if (spec.argv_bytes) {
          UACCESS_TRY(uaccess_prepare(user_pd, spec.argv, spec.argv_bytes, UserAccess::READ));
        }
        if (spec.input_bytes) {
          UACCESS_TRY(uaccess_prepare(user_pd, spec.input, spec.input_bytes, UserAccess::READ));
        }
        spec.path = (u32)path;
        return runStartBound(current->handles, &spec, directory, rights, streams, current);
      }
    case SYS_RUN_LIMITS: {
        if (c || b < sizeof(RunLimits)) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, a, sizeof(RunLimits), UserAccess::WRITE));
        RunLimits limits; runLimits(&limits); memcpy((void*)a, &limits, sizeof(limits)); return 0;
      }
    case SYS_CLI_INFO: {
        if (c || b < sizeof(CliInfo)) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, a, sizeof(CliInfo), UserAccess::WRITE));
        if (current->interactive) { memcpy((void*)a,current->interactive,sizeof(CliInfo)); return 0; }
        if (!current->completion_object) {
          return S_NOTFOUND;
        }
        RunData* run = completions[objects[current->completion_object - 1].value].run;
        if (!run) {
          return S_NOTFOUND;
        }
        memcpy((void*)a, &run->cli, sizeof(CliInfo)); return 0;
      }
    case SYS_STREAM_READ:
    case SYS_STREAM_WRITE: {
        int reading = f->eax == SYS_STREAM_READ;
        int blocking = (c & STREAM_BLOCK_FLAG) != 0;
        o = handle_get(current->handles, a, ObjType::TERM_CLIENT, 0);
        if (o) {
          if (blocking && f->esi > STREAM_WAIT_MAX) {
            return S_INVALID;
          }
          TerminalRequest request{reading ? TERM_READ : TERM_WRITE, a, b, c & ~STREAM_BLOCK_FLAG, 0, 0};
          r = terminal_call(current->handles, current->pid, current->policy, &request, user_pd);
          if (blocking && waitNeeded(r)) {
            blockTerminal(f, o, request, reading ? WaitReason::TERM_READ : WaitReason::TERM_WRITE, f->esi, r);
          }
          return r;
        }
        o = pipe_handle(a, reading);
        if (o) {
          if (blocking && f->esi > STREAM_WAIT_MAX) {
            return S_INVALID;
          }
          r = transfer_pipe(o, reading, b, c & ~STREAM_BLOCK_FLAG);
          if (blocking && waitNeeded(r)) {
            const u32 peer = pipe_peer(o);
            blockWait(f, peer ? peer : (u32)(o - objects) + 1,
              reading ? WaitReason::PIPE_READ : WaitReason::PIPE_WRITE, f->esi, r, a);
          }
          return r;
        }
        if (blocking) {
          return S_BADHANDLE;
        }
        o = handle_get(current->handles, a, ObjType::STREAM, reading ? 1 : 2);
        if (!o || current->completion_object != (u32)(o->value / 3) + 1) {
          return S_BADHANDLE;
        }
        u32 role = (u32)o->value % 3;
        if ((reading && role != 0) || (!reading && role == 0)) {
          return S_BADHANDLE;
        }
        if (!c) {
          return 0;
        }
        if (c > RUN_IO_MAX) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, b, c, (reading) ? UserAccess::WRITE : UserAccess::READ));
        RunData* run = completions[objects[o->value / 3].value].run;
        u32 bytes;
        if (reading) {
          bytes = run->input_bytes - run->input_position;
          if (bytes > c) {
            bytes = c;
          }
          if (bytes) {
            memcpy((void*)b, run->buffer[0] + run->input_position, bytes);
          }
          run->input_position += bytes;
        } else {
          bytes = RUN_BYTES - run->length[role - 1];
          if (bytes > c) {
            bytes = c;
          }
          if (bytes) {
            memcpy(run->buffer[role] + run->length[role - 1], (void*)b, bytes);
          }
          run->length[role - 1] += bytes;
          if (bytes < c) {
            run->incomplete = 1;
            current->retire(PROCESS_OUTPUT_LIMIT, 0);
            leave(f);
            return bytes ? (int)bytes : S_LIMIT;
          }
        }
        return (int)bytes;
      }
    case SYS_RUN_RESULT:
    case SYS_PROCESS_RESULT: {
        o = handle_get(current->handles, a, ObjType::PROCESS, PROCESS_WAIT);
        r = user_completion_result(f, o);
        if (c == RESULT_BLOCK_FLAG && waitNeeded(r)) {
          blockWait(f, (u32)(o - objects) + 1, WaitReason::COMPLETION, f->esi, r, a);
        }
        return r;
      }
    case SYS_RUN_READ: {
        if (c != sizeof(RunRead)) {
          return S_INVALID;
        }
        RunRead read;
        UACCESS_TRY(copy_from_user(user_pd, &read, b, sizeof(read)));
        if (read.capacity > RUN_IO_MAX) {
          return S_INVALID;
        }
        if (read.capacity) {
          UACCESS_TRY(uaccess_prepare(user_pd, read.buffer, read.capacity, UserAccess::WRITE));
        }
        return runRead(current->handles, a, read.role, read.offset, (void*)read.buffer, read.capacity);
      }
    case SYS_SPAWN_TRACKED: {
        char args[256];
        if (c) {
          return S_INVALID;
        }
        r = homepath(a, path, 0);
        if (r) {
          return r;
        }
        if (b) {
          UACCESS_TRY(copy_string_from_user(user_pd, args, b, sizeof(args)));
        } else {
          args[0] = 0;
        }
        return tracked_launch(current->handles, path, args, 0);
      }
    case SYS_PROCESS_CANCEL:
      o = handle_get(current->handles, a, ObjType::PROCESS, PROCESS_CANCEL);
      if (!o) {
        return S_BADHANDLE;
      }
      if (b || c) {
        return S_INVALID;
      }
      return cancelOwned(current->handles, a);
    case SYS_PROCESS_GROUP:
      return a || b || c ? S_INVALID : (int)current->group_id;
    case SYS_SYSTEM_INFO: {
        if (c || b < sizeof(SystemInfo)) {
          return S_INVALID;
        }
        SystemInfo info = {sizeof(SystemInfo), 1, SYSTEM_FEATURES, 100,
          MaxProcesses, MaxThreads, HANDLES, OBJECTS, MAX_FILE, SNX_V2_IMAGE_BYTES, 16384, 0};
        return copy_to_user(user_pd, a, &info, sizeof(info));
      }
    case SYS_START_INFO: {
        if (c || b < sizeof(StartInfo)) {
          return S_INVALID;
        }
        StartInfo info = {sizeof(StartInfo), 1, current->policy, current->caps,
          SYSTEM_FEATURES, 0};
        return copy_to_user(user_pd, a, &info, sizeof(info));
      }
    case SYS_LEASE: {
        char name[64];
        UACCESS_TRY(copy_string_from_user(user_pd, name, a, sizeof(name)));
        if (!name[0]) {
          return S_INVALID;
        }
        int free = -1;
        for (int i = 0; i < MaxProcesses; i++) {
          if (!leases[i].pid) {
            free = i;
          }
          else {
            if (streq(leases[i].name, name)) {
              if (leases[i].pid != current->pid) {
                return S_BUSY;
              }
              if (b) {
                leases[i].pid = 0;
              }
              return 0;
            }
          }
        }
        if (b) {
          return S_NOTFOUND;
        }
        if (free < 0) {
          return S_LIMIT;
        }
        leases[free].pid = current->pid;
        memcpy(leases[free].name, name, strlen(name) + 1);
        return 0;
      }
    case SYS_SENDTO:
    case SYS_RECVFROM:
      UACCESS_TRY(uaccess_prepare(user_pd, b, sizeof(SockMessage), (f->eax == SYS_RECVFROM) ? UserAccess::WRITE : UserAccess::READ));
      o = handle_get(current->handles, a, ObjType::SOCKET,
        f->eax == SYS_SENDTO ? 2 : 1);
      if (!o) {
        return S_BADHANDLE;
      }
      {
        SockMessage* m = (SockMessage*)b;
        if (m->size > 1024) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, m->buffer, m->size, (f->eax == SYS_RECVFROM) ? UserAccess::WRITE : UserAccess::READ));
        return f->eax == SYS_SENDTO ? net_sendto(o->value, (const u8*)m->buffer,
          m->size, &m->address)
        : net_recvfrom(o->value, (u8*)m->buffer,
          m->size, &m->address);
      }
    case SYS_SOCKET:
      n = net_socket((int)a);
      if (n < 0) {
        return n;
      }
      r = object_new(ObjType::SOCKET, n);
      if (r < 0) {
        net_close(n);
        return r;
      }
      n = handle_open(current->handles, r, 3);
      if (n < 0) {
        net_close(objects[r].value);
        objects[r].refs = 0;
      }
      return n;
    case SYS_BIND:
    case SYS_CONNECT:
      o = handle_get(current->handles, a, ObjType::SOCKET, 2);
      if (!o) {
        return S_BADHANDLE;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, b, sizeof(SockAddress), UserAccess::READ));
      return f->eax == SYS_BIND ? net_bind(o->value, (const SockAddress*)b)
      : net_connect(o->value, (const SockAddress*)b);
    case SYS_LISTEN:
      o = handle_get(current->handles, a, ObjType::SOCKET, 2);
      return o ? net_listen(o->value) : S_BADHANDLE;
    case SYS_ACCEPT:
      o = handle_get(current->handles, a, ObjType::SOCKET, 1);
      if (!o) {
        return S_BADHANDLE;
      }
      n = net_accept(o->value);
      if (n < 0) {
        return n;
      }
      r = object_new(ObjType::SOCKET, n);
      if (r < 0) {
        net_close(n);
        return r;
      }
      n = handle_open(current->handles, r, 3);
      if (n < 0) {
        net_close(objects[r].value);
        objects[r].refs = 0;
      }
      return n;
    case SYS_SEND:
    case SYS_RECV:
      o = handle_get(current->handles, a, ObjType::SOCKET,
        f->eax == SYS_SEND ? 2 : 1);
      if (!o) {
        return S_BADHANDLE;
      }
      if (c > 1024) {
        return S_INVALID;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, b, c, (f->eax == SYS_RECV) ? UserAccess::WRITE : UserAccess::READ));
      return f->eax == SYS_SEND ? net_send(o->value, (const u8*)b, c)
      : net_recv(o->value, (u8*)b, c);
    case SYS_NET_READY:
      o = handle_get(current->handles, a, ObjType::SOCKET, 1);
      return o ? net_ready(o->value) : S_BADHANDLE;
    case SYS_NET_INFO:
      UACCESS_TRY(uaccess_prepare(user_pd, a, sizeof(NetStats), UserAccess::WRITE));
      *(NetStats*)a = net_loop.stats;
      return 0;
    case SYS_PING:
      return net_ping(a, b);
    case SYS_CALENDAR: {
        if (c || b < sizeof(CalendarTime)) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, a, sizeof(CalendarTime), UserAccess::WRITE));
        RtcDateTime date; int result=rtc_read(&date);
        if(!result){CalendarTime out={sizeof(out),1,date.year,date.month,date.day,date.hour,date.minute,date.second};memcpy((void*)a,&out,sizeof(out));}
        return result;
      }
    case SYS_TIME:
      if (b < sizeof(TimeOfDay)) {
        return S_INVALID;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, a, sizeof(TimeOfDay), UserAccess::WRITE));
      {
        TimeOfDay value;
        int result = rtc_time(&value);
        if (!result) {
          *(TimeOfDay*)a = value;
        }
        return result;
      }
    case SYS_OPEN_PATH:
      return S_INVALID;
    case SYS_FILE_CLIP:
      return S_INVALID;
    case SYS_DROP_ZONES:
      return S_INVALID;
    case SYS_WINDOW_SIZE:
      return S_BADHANDLE;
    case SYS_UI_LANGUAGE:
      return settings_language;
    case SYS_WINDOW_TITLE:
      return S_BADHANDLE;
    case SYS_DUP:
      return handle_duplicate(current->handles, a, b);
    case SYS_WINDOW_POLICY:
      return S_BADHANDLE;
    case SYS_MOVE:
      r = homepath(a, path, 1);
      if (r) {
        return r;
      }
      {
        char dest[VFS_PATH];
        r = homepath(b, dest, 1);
        if (r) {
          return r;
        }
        r = vfs_move(path, dest);
        if (r < 0) {
          return r == S_BUSY ? S_BUSY : S_IO;
        }
        return 0;
      }
    case SYS_CLIP_GET:
      return 0;
    case SYS_CLIP_SET:
      return 0;
    case SYS_EXIT:
      current->retire(PROCESS_EXITED, (int)a);
      process_exits++;
      leave(f);
      return 0;
    case SYS_YIELD:
      current->thread[currentThread].sleep(a > 1000 ? 1000 : a);
      leave(f);
      return 0;
    case SYS_TICKS:
      return (int)ticks;
    case SYS_LOG:
      if (c > 1024) {
        return S_INVALID;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, a, c, UserAccess::READ));
      klog_write_bytes((const void*)a, c);
      return (int)c;
    case SYS_WINDOW:
      return S_INVALID;
    case SYS_SCENE:
      return S_BADHANDLE;
    case SYS_EVENT:
      return S_INVALID; /* Reserved GUI event call. */
    case SYS_CLOSE:
      r = handle_close(current->handles, a);
      if (r == S_OK) {
        for (int i = 0; i < MaxThreads; i++) {
          Thread* t = &current->thread[i];
          if (t->waitOp == WaitReason::CONSOLE) {
            if (t->waitConsole.control == a) {
              t->finishWait(S_CLOSED, ticks);
            } else if (t->waitConsole.shell == a || t->waitConsole.child == a) {
              t->finishWait(S_BADHANDLE, ticks);
            }
            continue;
          }
          u32 handle = isTerminalWait(t->waitOp)
          ? t->waitTerminal.handle : t->saved.frame.ebx;
          if (t->waitOp != WaitReason::NONE && handle == a) {
            t->finishWait(S_BADHANDLE, ticks);
          }
        }
      }
      return r;
    case SYS_READ:
      r = homepath(a, path, 0);
      if (r) {
        return r;
      }
      n = vfs_lookup(path);
      if (n < 0) {
        return S_NOTFOUND;
      }
      if (c > MAX_FILE) {
        return S_INVALID;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, b, c, UserAccess::WRITE));
      if (nodes[n].size > c) {
        return S_LIMIT;
      }
      return vfs_read(n, (u8*)b, c) < 0 ? S_IO : (int)nodes[n].size;
    case SYS_WRITE: {
        r = homepath(a, path, 1);
        if (r) {
          return r;
        }
        if (c > MAX_FILE) {
          return S_INVALID;
        }
        UACCESS_TRY(uaccess_prepare(user_pd, b, c, UserAccess::READ));
        n = vfs_lookup(path);
        if (n >= 0 && nodes[n].dir) {
          return S_INVALID;
        }
        int created = n < 0;
        if (created) {
          n = vfs_create(path, 0, 0);
        }
        if (n < 0) {
          return S_IO;
        }
        if (vfs_write(n, (const u8*)b, c, 0) < 0) {
          if (created) {
            vfs_remove(path, 0);
          }
          return S_IO;
        }
        return 0;
      }
    case SYS_MKDIR:
      r = homepath(a, path, 1);
      if (r) {
        return r;
      }
      return vfs_create(path, 1, 1) < 0 ? S_IO : 0;
    case SYS_REMOVE:
      r = homepath(a, path, 1);
      if (r) {
        return r;
      }
      r = vfs_remove(path, (int)b);
      return r < 0 ? (r == S_BUSY ? S_BUSY : S_IO) : 0;
    case SYS_LIST:
      r = homepath(a, path, 0);
      if (r) {
        return r;
      }
      n = vfs_lookup(path);
      if (n < 0 || !nodes[n].dir) {
        return S_NOTFOUND;
      }
      if (c > VFS_NODES) {
        return S_INVALID;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, b, c * sizeof(FileInfo), UserAccess::WRITE));
      {
        u32 count = 0;
        FileInfo* out = (FileInfo*)b;
        for (int i = 1; i < VFS_NODES && count < c; i++) {
          if (nodes[i].used && nodes[i].parent == n) {
            memcpy(out[count].name, nodes[i].name, 32);
            out[count].size = nodes[i].size;
            out[count++].dir = (u32)nodes[i].dir;
          }
        }
        return (int)count;
      }
    case SYS_SPAWN:
      r = homepath(a, path, 0);
      if (r) {
        return r;
      }
      char args[256];
      if (b) {
        UACCESS_TRY(copy_string_from_user(user_pd, args, b, sizeof(args)));
      } else
      {
        args[0] = 0;
      }
      return launchArgs(path, current->caps & CAP_HOME,
        args); /* no implicit network grant */
    case SYS_KILL:
      if (a != current->pid && !(current->caps & CAP_MANAGE)) {
        return S_DENIED;
      }
      return kill(a, (int)b);
    case SYS_PROCESSES:
      if (c > MaxProcesses) {
        return S_INVALID;
      }
      UACCESS_TRY(uaccess_prepare(user_pd, b, c * sizeof(ProcessInfo), UserAccess::WRITE));
      return list((ProcessInfo*)b, c);
    case SYS_SYNC:
      if (storage_sync()) {
        return 0;
      }
      pr_debug("SYS_SYNC failed: ");
      pr_debug(storage_error);
      pr_debug("\n");
      return S_IO;
    case SYS_THREAD_CREATE:
      return createThread(a, b, c);
    case SYS_THREAD_JOIN: {
      Thread& caller = current->thread[currentThread];
      int result = joinResult(caller, *f);
      if (waitNeeded(result) && c == THREAD_JOIN_BLOCK_FLAG) {
        Thread* target = threadTarget(a);
        target->joiner = &caller;
        caller.joinTarget = target;
        blockWait(f, target->joinObject, WaitReason::JOIN, f->esi, result);
      } else { caller.releaseJoinClaim(); }
      return result;
    }
    case SYS_THREAD_DETACH:
      return detachThread(a, b, c);
    case SYS_THREAD_EXIT_CODE:
      if (b || c) { return S_INVALID; }
      exitThread(f, (int)a);
      return S_OK;
    case SYS_EVENT_CREATE:
      n = object_new(ObjType::EVENT, 0);
      if (n < 0) {
        return n;
      }
      r = handle_open(current->handles, n, 3);
      if (r < 0) {
        objects[n].refs = 0;
      }
      return r;
    case SYS_EVENT_SET:
      o = handle_get(current->handles, a, ObjType::EVENT, 2);
      if (!o) {
        return S_BADHANDLE;
      }
      o->value = !!b;
      if (o->value) {
        notify((u32)(o - objects) + 1, WaitReason::EVENT, true);
      }
      return 0;
    case SYS_EVENT_WAIT_BLOCK:
      if (b > STREAM_WAIT_MAX || c) {
        return S_INVALID;
      }
      o = handle_get(current->handles, a, ObjType::EVENT, 1);
      if (!o) {
        return S_BADHANDLE;
      }
      if (o->value) {
        return S_OK;
      }
      current->thread[currentThread].block((u32)(o - objects) + 1, WaitReason::EVENT, b);
      leave(f);
      return S_AGAIN;
    case SYS_EVENT_WAIT:
      o = handle_get(current->handles, a, ObjType::EVENT, 1);
      if (!o) {
        return S_BADHANDLE;
      }
      return o->value ? 0 : S_AGAIN;
    default:
      return S_INVALID;
    }
  }
  void tests(void) {
    pr_debug("PROCESS address spaces initialized (64 processes x 4 threads)\n");
  }

  int list(ProcessInfo* out, u32 cap) {
    u32 count = 0;
    for (int i = 0; i < MaxProcesses && count < cap; i++) {
      if (processes[i].pid) {
        Process* p = &processes[i];
        ProcessInfo* v = &out[count++];
        memset(v, 0, sizeof(*v));
        v->pid = p->pid;
        v->state = p->state;
        v->exit_code = p->code;
        memcpy(v->name, p->name, 32);
        for (int j = 0; j < MaxThreads; j++) {
          if (p->thread[j].state != ThreadState::UNUSED && p->thread[j].state != ThreadState::EXITED) {
            v->threads++;
          }
        }
        v->pages = p->space.pages_used;
      }
    }
    return (int)count;
  }

  int alive(u32 pid) {
    Process* p = findProcess(pid);
    return p && p->state == 1;
  }

  void reapAndExpireRuns() { expireTimers(ticks, &maintenanceBudget); }

  static bool reclaimEligible(const Process& process) {
    if (process.state != 1 || accessClosed(process) || !process.space.pd || process.reclaim_priority < 0) { return false; }
    for (const auto& thread : process.thread) {
      if (thread.memory.active()) { return false; }
    }
    return true;
  }

  ReclaimProgress purgeOneRegion(ReclaimScope scope, u32 request) {
    (void)request;
    Process* p = nullptr; VmaNode* n = nullptr;
    const auto selected = selectPurge(scope, p, n);
    if (selected != ReclaimProgress::Released) { return selected; }
    if (!p || !n || accessClosed(*p)) { return ReclaimProgress::ScanPending; }
    if (!maintenanceBudget.take(mm::MaintenanceWork::Index)) { return ReclaimProgress::ScanPending; }
    auto& tx = p->space.transaction;
    tx = {}; tx.phase = TransactionPhase::Prepare;
    tx.base = tx.validate = tx.pages.address = n->startPage * PAGE_SIZE;
    tx.end = tx.base + n->pageCount * PAGE_SIZE;
    tx.expected = n->resident; tx.identity = n->identity; tx.revision = n->revision;
    tx.lowBefore = page_pool_low().free; tx.highBefore = page_pool_high().free;
    transactionIndex(*p, true); closeAccess(*p);
    pr_debug("MEM transaction prepare pid="); pr_debug_hex(p->pid); pr_debug("\n");
    return ReclaimProgress::ScanPending;
  }
  static void completeTransaction(Process& p) {
    auto& tx = p.space.transaction;
#ifdef SINO_SHELL_BRIDGE
    if (p.space.traceRange && tx.kind != mm::TransactionKind::Purge) {
      pr_debug("MEM range done pid="); pr_debug_hex(p.pid);
      pr_debug(" kind="); pr_debug_hex((u32)tx.kind); pr_debug(" code="); pr_debug_hex((u32)tx.result); pr_debug("\n");
    }
#endif
    if (tx.kind != mm::TransactionKind::Purge && tx.initiator < MaxThreads) { p.thread[tx.initiator].saved.frame.eax = (u32)tx.result; }
    ++memory_maintenance_stats.transactionsDone;
    memory_maintenance_stats.releasedLow += tx.releasedLow; memory_maintenance_stats.releasedHigh += tx.releasedHigh;
    tx = {}; transactionIndex(p, false); openAccess(p); requestPoolReclaim();
  }
  void serviceTransactions() {
    using Work = mm::MaintenanceWork;
    Process* p = nullptr;
    for (u32 scanned = 0; scanned < (MaxProcesses + 31) / 32; ++scanned) {
      if (!maintenanceBudget.take(Work::Owner)) { return; }
      const u32 word = (transactionNext / 32 + scanned) % ((MaxProcesses + 31) / 32);
      u32 bits = transactionOwners[word];
      if (!scanned) { bits &= ~0u << (transactionNext % 32); }
      if (bits) { transactionNext = word * 32 + (u32)__builtin_ctz(bits); p = &processes[transactionNext]; break; }
    }
    if (!p) { transactionNext = 0; return; }
    transactionNext = ((u32)(p - processes) + 1) % MaxProcesses;
    auto& tx = p->space.transaction;
    if (p->state != 1 || tx.phase == TransactionPhase::None) { transactionIndex(*p, false); return; }
    if (tx.kind != mm::TransactionKind::Purge) {
      const mm::RangeHooks hooks{p,
        [](void* owner, VmaNode& node) { forgetReclaim(*static_cast<Process*>(owner), node); },
        [](void* owner, VmaNode& node) { refreshReclaim(*static_cast<Process*>(owner), node); }};
      const bool preparing = tx.phase == TransactionPhase::Prepare;
      const bool metadata = tx.stage == mm::RangeStage::Detach || tx.stage == mm::RangeStage::Insert;
      const bool done = mm::range_step(p->space, maintenanceBudget, hooks);
#ifdef SINO_SHELL_BRIDGE
      if (preparing && tx.phase == TransactionPhase::Commit && p->space.traceRange) {
        pr_debug("MEM range commit pid="); pr_debug_hex(p->pid); pr_debug("\n");
      }
      if (!metadata && (tx.stage == mm::RangeStage::Detach || tx.stage == mm::RangeStage::Insert) && p->space.traceRange) {
        pr_debug("MEM range metadata pid="); pr_debug_hex(p->pid); pr_debug("\n");
      }
#else
      (void)preparing; (void)metadata;
#endif
      if (!done) { return; }
      completeTransaction(*p); return;
    }
    if (!maintenanceBudget.available(36)) { return; }
    u32 visits = 0;
    auto* n = mm::vma_find_exact(p->space.vma_root, tx.base / PAGE_SIZE, &visits);
    if (visits > 32 || !maintenanceBudget.take(Work::Vma, visits)) { panic("Transaction VMA budget", p->pid, visits); }
    if (!n || n->identity != tx.identity || n->revision != tx.revision) {
      if (tx.phase != TransactionPhase::Prepare) { panic("Changed committed transaction", p->pid, tx.base); }
      maintenanceBudget.take(Work::Rollback); tx = {}; transactionIndex(*p, false); openAccess(*p); return;
    }
    // TODO(8.7审查)：Prepare 逐个 PTE 重数驻留页，再和精确维护的 n->resident 比对；identity/revision 已能发现变化，
    // 这次扫描多余，还拉长受害进程的门禁冻结。purge 也仍有自己的一套 prepare/commit，只和范围事务共用 AddressTransaction。
    if (tx.phase == TransactionPhase::Prepare) {
      while (tx.validate < tx.end && maintenanceBudget.available(2)) {
        maintenanceBudget.take(Work::Table);
        if (!paging_user_table_info(p->space.pd, tx.validate).present) {
          const u32 next = (pde_index(tx.validate) + 1) * TABLE_BYTES;
          tx.validate = next < tx.end ? next : tx.end; continue;
        }
        maintenanceBudget.take(Work::Pte);
        const u32 entry = paging_user_entry(p->space.pd, tx.validate);
        if (entry & PAGE_PRESENT) { ++tx.seen; }
        tx.validate += PAGE_SIZE;
      }
      if (tx.validate != tx.end) { return; }
      if (tx.seen != tx.expected || !canPurge(*n)) {
        tx = {}; transactionIndex(*p, false); openAccess(*p); return;
      }
      tx.phase = TransactionPhase::Commit;
      pr_debug("MEM transaction commit pid="); pr_debug_hex(p->pid); pr_debug("\n");
    }
    if (tx.phase == TransactionPhase::Commit) {
      const auto before = tx.pages.freed;
      const u32 low = page_pool_low().free, high = page_pool_high().free;
      const bool done = paging_user_release_step(p->space.pd, tx.pages, tx.end, false, maintenanceBudget);
      const u32 pages = tx.pages.freed.total() - before.total(), lowPages = tx.pages.freed.low - before.low;
      if (pages > p->space.pages_used || pages > n->resident || lowPages > p->space.lowAnonPages || lowPages > p->space.lowUserPages) {
        panic("Transaction resident ownership", p->pid, pages);
      }
      p->space.pages_used -= pages; n->resident -= pages; p->space.lowUserPages -= lowPages; p->space.lowAnonPages -= lowPages;
      tx.releasedLow += page_pool_low().free - low; tx.releasedHigh += page_pool_high().free - high;
      if (!done) { return; }
      tx.phase = TransactionPhase::Complete;
    }
    if (!maintenanceBudget.take(Work::Index, 2)) { return; }
    n->setFlag(VmaNode::Flag::Purged, true); refreshReclaim(*p, *n);
    pr_debug("MEM purge pid="); pr_debug_hex(p->pid); pr_debug(" base="); pr_debug_hex(tx.base);
    pr_debug(" pages="); pr_debug_hex(tx.expected); pr_debug(" pass="); pr_debug_hex(task_schedule_stats.passes);
    pr_debug(" low_before="); pr_debug_hex(tx.lowBefore); pr_debug(" low_after="); pr_debug_hex(tx.lowBefore + tx.releasedLow);
    pr_debug(" high_before="); pr_debug_hex(tx.highBefore); pr_debug(" high_after="); pr_debug_hex(tx.highBefore + tx.releasedHigh); pr_debug("\n");
    completeTransaction(*p);
  }

  ReclaimProgress reclaimLowest(ReclaimScope scope) {
    if (maintenanceCommitted || transactionWork() || cleanupWork() || object_cleanup_work()) { return ReclaimProgress::ScanPending; }
    if (scope == ReclaimScope::High) { return ReclaimProgress::Exhausted; }
    const bool low = scope == ReclaimScope::Low;
    struct VictimScan { u32 slot, pid, pages; i16 priority; };
    static VictimScan scans[2];
    auto& scan = scans[low ? 1 : 0];
    while (scan.slot < MaxProcesses) {
      if (!maintenanceBudget.take(mm::MaintenanceWork::Owner)) { return ReclaimProgress::ScanPending; }
      auto& p = processes[scan.slot++];
      bool eligible = reclaimEligible(p);
#ifdef SINO_SHELL_BRIDGE
      if (low && p.poolProbeProtected) { eligible = false; }
#endif
      if (!eligible) { continue; }
      const u32 pages = low ? p.space.lowUserPages + paging_user_table_count(p.space.pd) + 1 + p.kernelStack.pageCount() : p.space.pages_used;
      if (!scan.pid || p.reclaim_priority > scan.priority ||
          (p.reclaim_priority == scan.priority && pages > scan.pages)) {
        scan.pid = p.pid; scan.pages = pages; scan.priority = p.reclaim_priority;
      }
    }
    if (!maintenanceBudget.take(mm::MaintenanceWork::Validate)) { return ReclaimProgress::ScanPending; }
    Process* victim = findProcess(scan.pid);
    const auto selected = scan; scan = {};
    if (victim && (!reclaimEligible(*victim) ||
        victim->reclaim_priority != selected.priority)) { return ReclaimProgress::ScanPending; }
    if (!victim) { return ReclaimProgress::Exhausted; }
    maintenanceCommitted = true;
    victim->retire(PROCESS_KILLED, 0);
    victim->cleanup.reclaimLog = true;
    victim->cleanup.phase = CleanupPhase::Group;
    victim->cleanup.groupBarrier = victim->pid;
    return ReclaimProgress::ScanPending;

  }

  void setEntryStack(const Process& process) {
    tss[1] = process.kernelStack.top();
  }

}
