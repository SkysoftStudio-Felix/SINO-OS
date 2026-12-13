#include "internal.h"
#include "../klog.h"
#include "../net.h"
#include "../panic.h"
#include "../sync/irq.h"
#include "../lib/kstring.h"
#include "../mm/page.h"
#include "../mm/vma.h"

extern "C" {
  task::ScheduleStats task_schedule_stats;
  mm::MaintenanceStats memory_maintenance_stats;
}


namespace task {
  mm::MaintenanceBudget maintenanceBudget;
  bool maintenanceCommitted;
  namespace {
    u32 quantum_end;
    phys_t kernelDirectory;
    PageWatermark observedWatermark, observedLowWatermark, observedHighWatermark;
    bool reclaimPending;
    bool urgentReclaim;
    bool lowReclaimPending, highReclaimPending, lowTerminate;
    u32 poolRequests;
    u32 maintenanceLane;
    enum class MigrationState : u8 { Idle, Scanning, Exhausted, DestinationFailed };
    MigrationState migrationState;
    struct MigrationCursor { u32 pid, page; };
    MigrationCursor migrationCursor;
    u32 migrationFailedAt;
    u32 migrationRemaining, migrationEpoch;

    void requireUnbound(bool interrupts) {
      if (current || currentThread != -1 || read_cr3() != kernelDirectory ||
          !!(sync::readState() & sync::InterruptEnabled) != interrupts) {
        panic("Scheduler context/CR3/IF contract", read_cr3(), (u32)currentThread);
      }
    }

    bool observePoolWatermark(const char* pool, PagePoolStats stats, PageWatermark& observed) {
      if (stats.watermark == observed) { return false; }
      pr_debug("MEM watermark ");
      pr_debug(pool);
      pr_debug(" from=");
      pr_debug_hex((u32)observed);
      pr_debug(" to=");
      pr_debug_hex((u32)stats.watermark);
      pr_debug(" free=");
      pr_debug_hex(stats.free);
      pr_debug("\n");
      observed = stats.watermark;
      return true;
    }

    void observeWatermark() {
      const auto watermark = page_watermark();
      if (watermark != observedWatermark) {
        pr_debug("MEM watermark from=");
        pr_debug_hex((u32)observedWatermark);
        pr_debug(" to=");
        pr_debug_hex((u32)watermark);
        pr_debug(" free=");
        pr_debug_hex(free_pages);
        pr_debug("\n");
        observedWatermark = watermark;
        reclaimPending = watermark != PageWatermark::Normal;
      }
      if (observePoolWatermark("low", page_pool_low(), observedLowWatermark)) {
        lowReclaimPending = observedLowWatermark != PageWatermark::Normal;
        lowTerminate = false;
        ++poolRequests;
      }
      if (observePoolWatermark("high", page_pool_high(), observedHighWatermark)) {
        highReclaimPending = observedHighWatermark != PageWatermark::Normal;
        ++poolRequests;
      }
    }

    bool migrationAllowed(bool requested = false) {
      return (requested || page_watermark_low() == PageWatermark::Critical) && mm::migrationHasHeadroom();
    }

    void migrateLowPages(bool requested = false) {
      using Work = mm::MaintenanceWork;
      if (!migrationAllowed(requested)) { migrationState = MigrationState::Idle; return; }
      if (migrationState == MigrationState::Idle ||
          (migrationState == MigrationState::Exhausted && migrationEpoch != lowReclaimEpoch()) ||
          (migrationState == MigrationState::DestinationFailed && migrationFailedAt != mm::highReleaseEpoch())) {
        migrationState = MigrationState::Scanning; migrationRemaining = lowReclaimCount();
        migrationEpoch = lowReclaimEpoch(); migrationCursor = {};
      }
      if (migrationState != MigrationState::Scanning) { return; }
      if (!lowReclaimCount()) { migrationRemaining = 0; }
      if (migrationRemaining > lowReclaimCount()) { migrationRemaining = lowReclaimCount(); }
      while (migrationRemaining && maintenanceBudget.available(36)) {
        Process* p = lowReclaimFirst();
        if (!p) { return; }
        if (accessClosed(*p)) { rotateLowReclaim(*p); --migrationRemaining; migrationCursor = {}; continue; }
        auto& cursor = migrationCursor;
        if (cursor.pid != p->pid) { cursor.pid = p->pid; cursor.page = p->space.layout.begin / PAGE_SIZE; }
        u32 visits = 0;
        auto* vma = mm::vma_at_or_after(p->space.vma_root, cursor.page, &visits);
        if (visits > 32 || !maintenanceBudget.take(Work::Vma, visits)) { panic("Migration lookup budget", visits, p->pid); }
        if (!vma) {
          rotateLowReclaim(*p); --migrationRemaining; cursor = {}; continue;
        }
        const u32 end = vma->startPage + vma->pageCount;
        if (vma->type != mm::VmaType::Anonymous || !vma->resident) { cursor.page = end; continue; }
        if (cursor.page < vma->startPage) { cursor.page = vma->startPage; }
        const u32 va = cursor.page * PAGE_SIZE;
        maintenanceBudget.take(Work::Table);
        if (!paging_user_table_info(p->space.pd, va).low) {
          const u32 next = (pde_index(va) + 1) * (TABLE_BYTES / PAGE_SIZE);
          cursor.page = next < end ? next : end; continue;
        }
        maintenanceBudget.take(Work::Pte);
        const u32 entry = paging_user_entry(p->space.pd, va);
        if ((entry & (PAGE_PRESENT | PAGE_USER)) != (PAGE_PRESENT | PAGE_USER) || entry_address(entry) >= direct_map_end) { ++cursor.page; continue; }
        if (!maintenanceBudget.available(34)) { return; }
        maintenanceBudget.take(Work::Reserve);
        const auto result = paging_user_migrate_low(p->space.pd, va);
        if (result == UserMigrationResult::NoDestination) {
          migrationFailedAt = mm::highReleaseEpoch(); migrationState = MigrationState::DestinationFailed; return;
        }
        ++cursor.page;
        if (result == UserMigrationResult::RolledBack) {
          maintenanceBudget.take(Work::Copy); maintenanceBudget.take(Work::Rollback);
        }
        if (result == UserMigrationResult::Moved) {
          maintenanceBudget.take(Work::Copy);
          maintenanceBudget.take(Work::Index, 2);
          if (!p->space.lowUserPages || !p->space.lowAnonPages) { panic("Migrated low anonymous count", p->pid, va); }
          --p->space.lowUserPages; --p->space.lowAnonPages; refreshLowReclaim(*p); refreshReclaim(*p, *vma);
          ++memory_maintenance_stats.releasedLow;
          if (!p->space.lowAnonPages) { --migrationRemaining; cursor = {}; }
          if (!migrationAllowed(requested)) { migrationState = MigrationState::Idle; break; }
        }
      }
      if (!migrationRemaining) { migrationState = MigrationState::Exhausted; }
    }

    bool reclaimGlobal() {
      reclaimPending = urgentReclaim = false;
      if (observedWatermark == PageWatermark::Normal) { return false; }
      auto progress = purgeOneRegion(ReclaimScope::Global);
      if (progress == ReclaimProgress::Exhausted && observedWatermark == PageWatermark::Critical) {
        progress = reclaimLowest(ReclaimScope::Global);
        if (progress == ReclaimProgress::Exhausted) { pr_debug("MEM reclaim no eligible process\n"); }
      }
      reclaimPending = progress != ReclaimProgress::Exhausted;
      return reclaimPending;
    }

    void reclaimLow() {
      if (!lowReclaimPending) { return; }
      ++memory_maintenance_stats.lowTurns;
      if (!lowTerminate) {
        if (purgeOneRegion(ReclaimScope::Low, poolRequests) != ReclaimProgress::Exhausted) { return; }
        lowTerminate = observedLowWatermark == PageWatermark::Critical && migrationState != MigrationState::Scanning;
        if (lowTerminate) { return; }
      } else {
        const auto progress = reclaimLowest(ReclaimScope::Low);
        if (progress != ReclaimProgress::Exhausted) { return; }
        lowTerminate = false;
      }
      lowReclaimPending = false;
    }

    void containFault(u32 vector) {
      process_faults++;
      current->retire(PROCESS_FAULTED, -(int)vector, vector);
      pr_debug("USER fault contained pid=");
      pr_debug_hex(current->pid);
      pr_debug(" vector=");
      pr_debug_hex(vector);
      pr_debug("\n");
    }

    void logAnonOom(UserPageStatus status, u32 address) {
      if (status != UserPageStatus::DataNoMemory && status != UserPageStatus::TableNoMemory) { return; }
      pr_debug(status == UserPageStatus::TableNoMemory ? "USER anonymous page table OOM address="
                                                       : "USER anonymous data page OOM address=");
      pr_debug_hex(address);
      pr_debug("\n");
    }

  }

  ReclaimProgress recoverMemoryResource(MemoryDomain domain) {

    const bool low = domain == MemoryDomain::Low ||
      (!page_pool_high().free && page_watermark_low() == PageWatermark::Critical);
    if (low) {
      const u32 epoch = mm::lowReleaseEpoch();
      migrateLowPages(true);
      if (mm::lowReleaseEpoch() != epoch) { return ReclaimProgress::Released; }
      if (migrationState == MigrationState::Scanning) { return ReclaimProgress::ScanPending; }
    }
    const auto scope = low ? ReclaimScope::Low : ReclaimScope::Global;
    const auto purge = purgeOneRegion(scope, poolRequests);
    if (purge != ReclaimProgress::Exhausted) { return purge; }
    const auto result = reclaimLowest(scope);
    if (result == ReclaimProgress::Exhausted) { pr_debug("MEM reclaim no eligible process\n"); }
    return result;
  }

  void requestReclaim(bool urgent) {
    reclaimPending = true;
    urgentReclaim = urgentReclaim || urgent;
  }
  void requestPoolReclaim() {
    const bool low = page_watermark_low() != PageWatermark::Normal;
    const bool high = page_watermark_high() != PageWatermark::Normal;
    if (low) {
      lowReclaimPending = true;
      lowTerminate = false;
    }
    if (high) { highReclaimPending = true; }
    if (low || high) { ++poolRequests; }
  }
  bool hasWork(u32 now) {
    return reclaimPending || lowReclaimPending || highReclaimPending ||
           migrationState == MigrationState::Scanning || memoryHasWork() || transactionWork() || object_cleanup_work() || queuedWork(now);
  }

  void initScheduler() {
    kernelDirectory = read_cr3();
    Process& p = processes[0];
    Thread& t = p.thread[0];
    const u32 now = ticks;
    if (hasWork(now)) { panic("Scheduler initial work", 0, 0); }
    p.state = 1;
    t.process = &p;
    t.state = ThreadState::RUNNING;
    t.sleep(32);
    if (hasWork(now) || !hasWork(now + 32)) {
      panic("Scheduler sleep deadline", 0, 0);
    }
    expireTimers(now + 32);
    if (takeReady() != &t || t.state != ThreadState::RUNNING) {
      panic("Scheduler sleep wake", 0, 0);
    }
    t.cancel();
    armTimer(p.timer, now + 64, TimerKind::Run, &p);
    expireTimers(now + 64);
    if (takeReap() != &p || p.state != 2 || hasWork(now + 64)) {
      panic("Scheduler run/reap queue", 0, 0);
    }
    memset((void*)&p, 0, sizeof(p));
    waitSelfTest();
    pr_debug("TASK scheduler state self-check passed\n");
  }

  void continued() {
    requireUnbound(false);
    task_schedule_stats.continued++;
  }

  void beforeIdle() {
    requireUnbound(false);
    // 在实际 HLT 边界独立记录违规，避免只观察宿主耗时来验证空闲策略。
    if (hasWork(ticks)) {
      task_schedule_stats.idleWithWork++;
      panic("Scheduler idle with work", ticks, task_schedule_stats.idleWithWork);
    }
    task_schedule_stats.idleHalts++;
  }
  /* 【简化实现：抢占边界】仅处理 Ring 3 的切出，用户态到期可被抢占，内核态
  * 系统调用必须执行完或显式挂起后才调度；长磁盘操作仍会拖延其他进程。
  * 替换方向：先限制内核长路径并引入可阻塞 I/O；若进一步支持内核抢占，
  * 必须配套线程内核上下文、临界区和共享状态同步，不能直接放开中断切换。 */
  int interrupt(Frame* f) {
    if ((f->cs & 3) != 3) {
      return 0;
    }
    if (!current) {
      panic("Orphan user frame", f->eip, 0);
    }
    if (f->vector < 32) {
      if (f->vector == 14 && (f->error & ~3u) == 4u) {
        u32 address = read_cr2();
        const u32 page = page_floor(address);
        const auto status = resolveUserPage(*current, page, (f->error & 2u) != 0, true);
        if (status == UserPageStatus::Ok) {
          return 1;
        }
        logAnonOom(status, address);
        if (parkMemoryFault(f, page, (f->error & 2u) != 0, status)) {
          return 1;
        }
      }
      containFault(f->vector);
      leave(f);
      return 1;
    }
    if (f->vector == 0x80) {
      cancelMemory(current->thread[currentThread]);
      if (current->caps & CAP_NETWORK) {
        net_poll();
      }
      const u32 result = dispatchSyscall(f);
      if (parkMemorySyscall(f, result)) { return 1; }
      if (!current->thread[currentThread].memory.active()) { cancelMemory(current->thread[currentThread]); }
      if (current->state == 2 && !user_switch_out) { leave(f); }
      f->eax = result;
      if (user_switch_out) {
        Thread* t = &current->thread[currentThread];
        /* A parked syscall keeps its number for the retry. */
        if (t->state != ThreadState::BLOCKED) {
          t->saved.frame.eax = result;
        }
      }
      return 1;
    }
    if (f->vector == 32 && (i32)(ticks - quantum_end) >= 0) {
      leave(f);
    }
    return 0;
  }
  // FIFO 就绪队列；候选预算取本轮队列快照，重试失败后不会在本轮无限重访。
  StepResult step() {
    requireUnbound(true);
    task_schedule_stats.passes++;
    maintenanceBudget.begin(memory_maintenance_stats);
    maintenanceBudget.turn();
    reapAndExpireRuns();
    maintenanceCommitted = false;
    observeWatermark();
    const u32 firstLane = maintenanceLane++ % 8;
    for (u32 count = 0; count < 8; ++count) {
      maintenanceBudget.turn();
      switch ((firstLane + count) % 8) {
        case 0: serviceCleanup(); break;
        case 1: object_cleanup_step(maintenanceBudget); break;
        case 2: serviceTransactions(); break;
        case 3: serviceMemory(); break;
        case 4: migrateLowPages(); break;
        case 5: reclaimLow(); break;
        case 6:
          if (reclaimPending || urgentReclaim) { ++memory_maintenance_stats.globalTurns; reclaimGlobal(); }
          break;
        case 7:
          if (highReclaimPending) {
            const u32 before = maintenanceBudget.used;
            const bool lowActive = lowReclaimPending || migrationState == MigrationState::Scanning;
            ++memory_maintenance_stats.highTurns;
            highReclaimPending = purgeOneRegion(ReclaimScope::High, poolRequests) != ReclaimProgress::Exhausted;
            if (lowActive && maintenanceBudget.used != before) { ++memory_maintenance_stats.highWhileLow; }
          }
          break;
      }
      observeWatermark();
    }
    observeWatermark();
    maintenanceBudget.finish();
    const u32 budget = readyCount();
    StepResult result = StepResult::NoDispatch;
    u32 attempts = 0;
    while (attempts < budget) {
      cli();
      Thread* t = takeReady();
      if (!t) { sti(); break; }
      attempts++;
      Process* p = t->process;
      if (p->state != 1) { panic("Retired process in ready queue", p->pid, 0); }
      if (accessClosed(*p)) { parkAccess(*t); sti(); continue; }
      current = p;
      currentThread = (int)t->index;
      user_switch_out = 0;
      paging_activate(p->space.pd);
      bool ready = true;
      if (t->memory.active()) {
        ready = resumeMemory(*t);
      } else if (t->waitOp != WaitReason::NONE) {
        ready = retryWait(t);
        if (!ready) { task_schedule_stats.retriesBlocked++; }
      }
      if (ready) {
        if (accessClosed(*p)) { panic("Closed address space at user entry", p->pid, t->index); }
        quantum_end = ticks + 2;
        setEntryStack(*p);
        process_switches++;
        user_enter(&t->saved);
        task_schedule_stats.dispatches++;
        result = StepResult::Ran;
      }
      paging_activate_kernel();
      current = nullptr;
      currentThread = -1;
      if (p->state == 1 && t->state == ThreadState::RUNNING) { enqueueReady(*t); }
      requireUnbound(false);
      task_schedule_stats.cleanups++;
      sti();
      if (ready) { break; }
    }
    task_schedule_stats.candidates += attempts;
    if (attempts > task_schedule_stats.maxCandidates) {
      task_schedule_stats.maxCandidates = attempts;
    }
    if (result == StepResult::NoDispatch) { task_schedule_stats.noDispatch++; }
    requireUnbound(true);
    return result;
  }
}
