#include "internal.h"
#include "../mm/page.h"
#include "../mm/vma.h"
#include "../sync/irq.h"
#include "../klog.h"
#include "../panic.h"

namespace task {
namespace {
IntrusiveQueue<Thread> waiting[2];
u32 nextDomain;
constexpr u32 RetryLimit = 4;
// A slice is now smaller than a table. Keep a finite guard without mistaking
// a valid dense/sparse scan of all indexed address spaces for exhaustion.
// TODO(8.7审查)：这个上限约 2×10^8 次服务访问，实际碰不到；请求能结束靠 RetryLimit 和候选穷尽。
// 要成为有效的有限保护，改为按连续无进展的服务轮数计。
constexpr u32 RecoveryWorkLimit = MaxProcesses *
  (2u * ((USER_END - USER_BASE) / PAGE_SIZE)) * 2u;

void releaseReservation(MemoryRequest& request) {
  if (request.data) {
    if (!page_free(request.data)) { panic("Memory reservation data ownership", request.data, request.pid); }
    request.data = 0;
  }
  if (request.table) {
    if (!kpage_free(request.table)) { panic("Memory reservation table ownership", request.pid, 0); }
    request.table = nullptr;
  }
}

// These calls prepare every potentially faulting user buffer before publishing
// an object or consuming external data. Other calls keep their S_NOMEM contract.
bool restartable(const Frame& frame) {
  if (frame.eax >= SYS_DIR_GRANT && frame.eax <= SYS_FILE_COMMIT) { return true; }
  switch (frame.eax) {
    case SYS_LOG: case SYS_SYSTEM_INFO: case SYS_START_INFO:
    case SYS_CLI_INFO: case SYS_RUN_LIMITS: case SYS_RUN_READ:
    case SYS_PIPE_CREATE: case SYS_PIPE_LIMITS: case SYS_FILE_STAT: case SYS_NET_INFO:
    case SYS_CALENDAR: case SYS_TIME: case SYS_DIRECTORY_COMMIT:
      return true;
    case SYS_STREAM_READ: case SYS_STREAM_WRITE:
      return !(frame.edx & STREAM_BLOCK_FLAG);
    default: return false;
  }
}

bool park(Frame* frame, MemoryKind kind, bool fromUser) {
  Thread& thread = current->thread[currentThread];
  auto& request = thread.memory;
  const auto status = request.failure;
  if (status != UserPageStatus::DataNoMemory && status != UserPageStatus::TableNoMemory) { return false; }
  if (!request.active()) {
    request.kind = kind;
    request.pid = current->pid;
    request.space = &current->space;
    request.lifetime = current->space.identity;
  }
  releaseReservation(request);
  request.domain = status == UserPageStatus::TableNoMemory ? MemoryDomain::Low : MemoryDomain::Data;
  // TODO(8.7审查)：同一 syscall 重放时 attempts 跨页累计，推进到新页也不清零；持续低内存下，
  // 大缓冲推进 4 页就以 S_NOMEM 失败。计划要求重试次数跟随进度，可在失败页前进时清零（需另记上次的页）。
  request.failed = request.attempts >= RetryLimit;
  request.recovering = request.domain == MemoryDomain::Data && page_watermark() == PageWatermark::Critical;
  request.lowEpoch = mm::lowReleaseEpoch();
  request.highEpoch = mm::highReleaseEpoch();
  pr_debug("MEM request pid="); pr_debug_hex(request.pid);
  pr_debug(" domain="); pr_debug_hex(static_cast<u32>(request.domain));
  pr_debug(" page="); pr_debug_hex(request.page); pr_debug("\n");
  if (fromUser) { leave(frame); }
  else {
    // We are already on the scheduler stack. Setting user_switch_out here
    // would let a later IRQ jump through a stale user_enter assembly frame.
    paging_activate_kernel();
  }
  thread.state = ThreadState::BLOCKED;
  if (!waiting[static_cast<u32>(request.domain)].push(thread)) {
    panic("Memory request already queued", request.pid, thread.index);
  }
  return true;
}

void wake(Thread& thread, UserPageStatus failure = UserPageStatus::Ok) {
  if (failure != UserPageStatus::Ok) {
    const auto& r = thread.memory;
    pr_debug("MEM request finished pid="); pr_debug_hex(r.pid);
    pr_debug(" attempts="); pr_debug_hex(r.attempts);
    pr_debug(" work="); pr_debug_hex(r.work);
    pr_debug(failure == UserPageStatus::Invalid ? " reason=invalid\n" :
      r.attempts >= RetryLimit ? " reason=retry-limit\n" :
      r.work > RecoveryWorkLimit ? " reason=work-limit\n" : " reason=exhausted\n");
  }
  thread.memory.failed = failure != UserPageStatus::Ok;
  thread.memory.failure = failure;
  enqueueReady(thread);
}

bool validPage(const Thread& thread, u32* visits = nullptr, mm::PageResolution* result = nullptr) {
  const auto& r = thread.memory;
  const auto& p = *thread.process;
  if (p.pid != r.pid || &p.space != r.space || p.space.identity != r.lifetime || p.state != 1) { return false; }
  const auto resolution = p.space.inspect(r.page, r.write, visits);
  if (result) { *result = resolution; }
  return resolution.region && resolution.region->type == mm::VmaType::Anonymous &&
    (resolution.action == mm::PageAction::Ready || resolution.action == mm::PageAction::ZeroAnonymous);
}

bool reserve(MemoryRequest& r) {
  const u32 cost = (!(r.space->pd[pde_index(r.page)] & PAGE_PRESENT) && !r.table ? 16 : 0) + (!r.data ? 16 : 0);
  if (!maintenanceBudget.available(cost)) { return false; }
  // Reserve the low-only resource first. A data page must never consume the
  // single remaining low page that this request needs for its page table.
  if (!(r.space->pd[pde_index(r.page)] & PAGE_PRESENT) && !r.table) {
    maintenanceBudget.take(mm::MaintenanceWork::Reserve);
    r.table = paging_user_reserve_table(r.space->pd);
    if (!r.table) { r.domain = MemoryDomain::Low; r.failure = UserPageStatus::TableNoMemory; return false; }
  }
  if (!r.data) { maintenanceBudget.take(mm::MaintenanceWork::Reserve); r.data = page_alloc(); }
  if (!r.data) { r.domain = MemoryDomain::Data; r.failure = UserPageStatus::DataNoMemory; return false; }
  return true;
}
}

void cancelMemory(Thread& thread) {
  forgetMemoryWait(thread);
  auto& r = thread.memory;
  if (thread.schedLink.owner == &waiting[0] || thread.schedLink.owner == &waiting[1]) {
    thread.schedLink.owner->erase(thread);
  }
  if (thread.process && thread.process->life == ProcessLife::Cleaning && (r.data || r.table)) {
    auto& deferred = thread.process->cleanup.reservations[thread.index];
    if (deferred.data || deferred.table) { panic("Duplicate cleanup reservation", thread.index, 0); }
    deferred = {r.data, r.table}; r.data = 0; r.table = nullptr;
  }
  releaseReservation(r);
  r = {};
}

void noteMemoryFailure(u32 page, bool write, UserPageStatus status) {
  if (!current || currentThread < 0 || status == UserPageStatus::Ok) { return; }
  auto& request = current->thread[currentThread].memory;
  request.page = page;
  request.write = write;
  request.failure = status;
  switch (status) {
    case UserPageStatus::TableNoMemory: request.domain = MemoryDomain::Low; break;
    case UserPageStatus::AddressLimit: request.domain = MemoryDomain::Address; break;
    case UserPageStatus::QuotaLimit: request.domain = MemoryDomain::Quota; break;
    case UserPageStatus::MetadataNoMemory: request.domain = MemoryDomain::Metadata; break;
    case UserPageStatus::Admission: request.domain = MemoryDomain::Admission; break;
    default: request.domain = MemoryDomain::Data; break;
  }
}

bool parkMemoryFault(Frame* frame, u32 page, bool write, UserPageStatus status, bool fromUser) {
  noteMemoryFailure(page, write, status);
  return park(frame, MemoryKind::Fault, fromUser);
}

bool parkMemorySyscall(Frame* frame, u32 result, bool fromUser) {
  Thread& thread = current->thread[currentThread];
  return result == static_cast<u32>(S_NOMEM) && !user_switch_out &&
    thread.waitOp == WaitReason::NONE && restartable(*frame) && park(frame, MemoryKind::Syscall, fromUser);
}
bool parkMemoryWait(Frame* frame, bool fromUser) {
  Thread& thread = current->thread[currentThread];
  const auto failure = thread.memory.failure;
  if (thread.waitOp == WaitReason::NONE ||
      (failure != UserPageStatus::DataNoMemory && failure != UserPageStatus::TableNoMemory)) { return false; }
  observeMemoryWait(thread);
  thread.memory.recheck = false;
  park(frame, MemoryKind::Wait, fromUser);
  return true;
}
void recheckMemoryWait(Thread& thread) {
  if (thread.memory.kind != MemoryKind::Wait) { panic("Invalid memory wait observer", thread.index, 0); }
  thread.memory.recheck = true;
  if (thread.state == ThreadState::BLOCKED) {
    if (thread.schedLink.owner != &waiting[0] && thread.schedLink.owner != &waiting[1]) {
      panic("Memory wait scheduling ownership", thread.index, 0);
    }
    thread.schedLink.owner->erase(thread);
    enqueueReady(thread);
  }
}

bool memoryHasWork() { return !waiting[0].empty() || !waiting[1].empty(); }

void serviceMemory() {
  // Queue visits, validation and reservations borrow from the same allowance
  // as candidate scans and migration. Continuations remain inside the thread.
  const u32 firstDomain = nextDomain++ % 2;
  for (u32 count = 0; count < 2; ++count) {
    if (!maintenanceBudget.available(36)) { return; }
    maintenanceBudget.take(mm::MaintenanceWork::Owner);
    const u32 domain = (firstDomain + count) % 2;
    Thread* thread = waiting[domain].pop();
    if (!thread) { continue; }
    if (accessClosed(*thread->process)) {
      waiting[domain].push(*thread); continue;
    }
    maintenanceBudget.take(mm::MaintenanceWork::Pte);
    auto& r = thread->memory;
    u32 visits = 0;
    mm::PageResolution resolution{};
    const bool valid = validPage(*thread, &visits, &resolution);
    if (visits > 32 || !maintenanceBudget.take(mm::MaintenanceWork::Vma, visits)) { panic("Memory lookup budget", visits, r.pid); }
    if (!valid) { releaseReservation(r); wake(*thread, UserPageStatus::Invalid); continue; }
    if (resolution.action == mm::PageAction::Ready) { releaseReservation(r); wake(*thread); continue; }
    if (r.failed || ++r.work > RecoveryWorkLimit) {
      releaseReservation(r); wake(*thread, r.failure); continue;
    }
    // An actual release makes a previously failed reservation eligible again.
    if (r.lowEpoch != mm::lowReleaseEpoch() ||
        (r.domain == MemoryDomain::Data && r.highEpoch != mm::highReleaseEpoch())) { r.recovering = false; }
    if (!r.recovering && reserve(r)) { ++r.attempts; wake(*thread); continue; }
    r.lowEpoch = mm::lowReleaseEpoch(); r.highEpoch = mm::highReleaseEpoch();
    r.recovering = true;
    const auto progress = recoverMemoryResource(r.domain);
    if (!maintenanceBudget.available(32)) {
      if (!waiting[static_cast<u32>(r.domain)].push(*thread)) { panic("Memory budget rotation", r.pid, 0); }
      continue;
    }
    if (progress == ReclaimProgress::Exhausted) {
      // Recheck the allocator after candidate processing; exhaustion of victim
      // selection is not itself proof that the resource is still unavailable.
      if (reserve(r)) { ++r.attempts; wake(*thread); continue; }
      releaseReservation(r); wake(*thread, r.failure); continue;
    }
    if (progress == ReclaimProgress::Released) {
      r.recovering = false;
      // Claim the released resource before another user thread can spend it.
      if (reserve(r)) { ++r.attempts; wake(*thread); continue; }
    }
    if (!waiting[static_cast<u32>(r.domain)].push(*thread)) { panic("Memory request rotation", r.pid, 0); }
  }
}

bool resumeMemory(Thread& thread) {
  if (accessClosed(*thread.process)) { parkAccess(thread); return false; }
  auto& r = thread.memory;
  if (r.kind == MemoryKind::Wait) {
    if (!r.recheck && (r.failed || !validPage(thread))) {
      const int result = validPage(thread) ? S_NOMEM : S_INVALID;
      thread.finishWait(thread.waitExpired(ticks) ? S_TIMEOUT : result, ticks);
      return true;
    }
    r.failure = UserPageStatus::Ok;
    return retryWait(&thread);
  }
  const bool fault = r.kind == MemoryKind::Fault;
  if (r.failed || !validPage(thread)) {
    const auto failure = validPage(thread) ? r.failure : UserPageStatus::Invalid;
    cancelMemory(thread);
    if (fault) {
      process_faults++;
      current->retire(PROCESS_FAULTED, -14, 14);
      pr_debug("USER fault contained pid="); pr_debug_hex(current->pid);
      pr_debug(" vector=0x0000000e\n");
      return false;
    }
    thread.saved.frame.eax = failure == UserPageStatus::Invalid ? S_INVALID : S_NOMEM;
    return true;
  }
  r.failure = UserPageStatus::Ok;
  if (fault) {
    const u32 page = r.page;
    const bool write = r.write;
    const auto status = resolveUserPage(*current, page, write);
    if (status == UserPageStatus::Ok) { cancelMemory(thread); return true; }
    if (parkMemoryFault(&thread.saved.frame, page, write, status, false)) { return false; }
    r.failed = true; r.failure = status;
    return resumeMemory(thread);
  }
  const u32 result = dispatchSyscall(&thread.saved.frame);
  if (current->state != 1) { return false; }
  if (parkMemorySyscall(&thread.saved.frame, result, false)) { return false; }
  const bool switched = user_switch_out != 0;
  cancelMemory(thread);
  if (!switched) { thread.saved.frame.eax = result; }
  return !switched;
}
}
