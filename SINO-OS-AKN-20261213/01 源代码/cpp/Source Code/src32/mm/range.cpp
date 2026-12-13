#include "range.h"
#include "kmalloc.h"
#include "page.h"
#include "test_fault.h"
#include "../panic.h"
#include "../klog.h"
namespace mm {
namespace {
using Work = MaintenanceWork;
u32 stop(const VmaNode& n) { return n.startPage + n.pageCount; }
u32 clamp(u32 value, const VmaNode& n) { return value < n.startPage ? n.startPage : value > stop(n) ? stop(n) : value; }
u8 protection(u8 flags, bool write) {
  return write ? flags | (u8)VmaNode::Flag::Write : flags & ~(u8)VmaNode::Flag::Write;
}
bool ordinary(const VmaNode& n) {
  return !n.lock_count && !n.hasFlag(VmaNode::Flag::Purgeable) && !n.hasFlag(VmaNode::Flag::Purged);
}
bool compatible(const VmaNode& a, const VmaNode& b, u8 flags) {
  return a.type == b.type && a.allocation == b.allocation && a.sharing == b.sharing &&
    a.flags == flags && a.lock_count == b.lock_count;
}
void fail(AddressTransaction& tx, int error) { tx.result = error; tx.stage = RangeStage::Rollback; }
bool next(AddressSpace& as, MaintenanceBudget& budget) {
  auto& tx = as.transaction;
  const u32 cost = 2 * (as.vma_root ? as.vma_root->height : 0) + 2;
  if (!budget.take(Work::Vma, cost)) { return false; }
  auto* n = vma_next(tx.node);
  if (tx.validated) {
    if (tx.node == tx.last) {
      if (as.anonFragments - tx.inputAnon + tx.outputAnon > as.policy.fragments && tx.outputAnon > tx.inputAnon) { fail(tx, S_LIMIT); return true; }
      tx.phase = TransactionPhase::Commit; tx.stage = RangeStage::Pages;
      tx.input = tx.inputs; tx.pages = {};
      if (tx.kind == TransactionKind::UnmapAllocation) { tx.node = tx.first; }
      return true;
    }
    tx.node = n; tx.stage = RangeStage::Input; return true;
  }
  bool done = false;
  if (tx.kind == TransactionKind::UnmapAllocation) {
    done = !n || n->startPage >= tx.request.end / PAGE_SIZE;
  } else if (stop(*tx.node) >= tx.request.end / PAGE_SIZE) {
    if (!tx.includeRight && tx.kind == TransactionKind::Protect && stop(*tx.node) == tx.request.end / PAGE_SIZE &&
        n && n->startPage == stop(*tx.node) && ordinary(*n) &&
        compatible(*n, *tx.node, protection(tx.node->flags, tx.request.write))) {
      tx.includeRight = true;
    } else { done = true; }
  } else if (!n || n->startPage > tx.coverage) { fail(tx, S_INVALID); return true; }
  if (done) {
    if (tx.kind == TransactionKind::Protect && !tx.changed) { tx.phase = TransactionPhase::Complete; return true; }
    tx.validated = true; tx.node = tx.first; tx.stage = RangeStage::Input;
  } else { tx.node = n; tx.stage = RangeStage::Validate; }
  return true;
}
void released(AddressTransaction& tx, u32 low, u32 high) {
  tx.releasedLow += page_pool_low().free - low; tx.releasedHigh += page_pool_high().free - high;
}
bool rollback(AddressTransaction& tx, MaintenanceBudget& budget) {
  while (budget.available(2)) {
    const u32 low = page_pool_low().free, high = page_pool_high().free;
    if (tx.outputs) {
      budget.take(Work::Rollback); budget.take(Work::Unmap);
      auto* n = tx.outputs; tx.outputs = n->planNext; kfree(n);
    } else if (tx.inputs) {
      budget.take(Work::Rollback); budget.take(Work::Unmap);
      auto* input = tx.inputs; tx.inputs = input->next; kfree(input);
    } else { tx.outputTail = nullptr; tx.inputTail = tx.input = nullptr; return true; }
    released(tx, low, high);
  }
  return false;
}
}
void begin_range(AddressSpace& space, RangeRequest request, u32 initiator) {
  if (space.closed()) { panic("Concurrent address transaction", initiator, 0); }
  auto& tx = space.transaction; tx = {};
  tx.phase = TransactionPhase::Prepare; tx.kind = request.kind;
  tx.request = request; tx.base = request.base; tx.end = request.end;
  tx.initiator = initiator; tx.stage = RangeStage::Lookup;
  tx.lowBefore = page_pool_low().free; tx.highBefore = page_pool_high().free;
  const bool whole = request.kind == TransactionKind::UnmapAllocation;
  if (request.kind == TransactionKind::Purge || !page_aligned(request.base | request.end) ||
      request.base < space.layout.begin || request.base >= space.layout.end || request.end > space.layout.end ||
      (!whole && request.end <= request.base) || (whole && !request.singleAllocation)) { fail(tx, S_INVALID); }
}
bool range_abort_step(AddressSpace& space, MaintenanceBudget& budget) {
  auto& tx = space.transaction;
  if (!rollback(tx, budget)) { return false; }
  // Collected allocation records still belong to AddressSpace until teardown.
  tx = {}; return true;
}
bool range_step(AddressSpace& as, MaintenanceBudget& budget, const RangeHooks& hooks) {
  auto& tx = as.transaction;
  while (budget.available(2)) {
    switch (tx.stage) {
      case RangeStage::Lookup: {
        if (!budget.available(33)) { return false; }
        u32 visits = 0;
        auto* n = vma_at_or_after(as.vma_root, tx.request.base / PAGE_SIZE, &visits);
        budget.take(Work::Vma, visits);
        if (!n || n->startPage > tx.request.base / PAGE_SIZE) { fail(tx, S_INVALID); break; }
        if (tx.request.singleAllocation) {
          if (n->type != VmaType::Anonymous || !n->allocation) { fail(tx, S_INVALID); break; }
          tx.allocation = n->allocation;
        }
        if (tx.kind == TransactionKind::UnmapAllocation) {
          if (!tx.allocation || tx.allocation->basePage != tx.request.base / PAGE_SIZE) { fail(tx, S_INVALID); break; }
          tx.request.end = tx.end = tx.allocation->endPage * PAGE_SIZE;
        }
        tx.node = tx.first = n; tx.coverage = tx.request.base / PAGE_SIZE; tx.stage = RangeStage::Left; break;
      }
      case RangeStage::Left: {
        if (!budget.available(33)) { return false; }
        if (tx.kind == TransactionKind::Protect && tx.node->startPage == tx.request.base / PAGE_SIZE && tx.node->startPage) {
          u32 visits = 0; auto* previous = vma_at_or_after(as.vma_root, tx.node->startPage - 1, &visits);
          budget.take(Work::Vma, visits);
          if (previous && stop(*previous) == tx.node->startPage && ordinary(*previous) &&
              compatible(*previous, *tx.node, protection(tx.node->flags, tx.request.write))) { tx.node = tx.first = previous; }
        }
        tx.stage = RangeStage::Validate; break;
      }
      case RangeStage::Validate: {
        budget.take(Work::Validate);
        auto* n = tx.node;
        if (tx.kind == TransactionKind::UnmapAllocation && n->allocation != tx.allocation) { tx.stage = RangeStage::Advance; break; }
        if (n->type == VmaType::Guard || (tx.request.singleAllocation && n->allocation != tx.allocation)) { fail(tx, S_INVALID); break; }
        if (tx.kind == TransactionKind::UnmapAllocation) {
          if (n->lock_count) { fail(tx, S_BUSY); break; }
        } else if (!ordinary(*n) || (tx.request.keepBase && n->allocation &&
                   n->allocation->basePage >= tx.request.base / PAGE_SIZE && n->allocation->basePage < tx.request.end / PAGE_SIZE)) {
          fail(tx, S_INVALID); break;
        }
        const u32 first = tx.request.base / PAGE_SIZE, end = tx.request.end / PAGE_SIZE;
        if (tx.kind != TransactionKind::UnmapAllocation && n->startPage > tx.coverage && tx.coverage < end) { fail(tx, S_INVALID); break; }
        if (stop(*n) > tx.coverage) { tx.coverage = stop(*n) < end ? stop(*n) : end; }
        if (n->startPage < end && stop(*n) > first && n->hasFlag(VmaNode::Flag::Write) != tx.request.write) { tx.changed = true; }
        tx.last = n; tx.stage = RangeStage::Advance; break;
      }
      case RangeStage::Input: {
        if (tx.kind == TransactionKind::UnmapAllocation && tx.node->allocation != tx.allocation) { tx.stage = RangeStage::Advance; break; }
        if (tx.kind == TransactionKind::UnmapAllocation) {
          budget.take(Work::Validate); ++tx.inputsCount; ++tx.inputAnon; tx.piece = tx.sourceSeen = 0; tx.stage = RangeStage::Piece; break;
        }
        // TODO(8.7审查)：每个输入片段 kmalloc 一个 RangeInput，未合并的输出片段再各新建一个 VmaNode。
        // 旧的同步实现原地复用输入节点，只为两端拆分新建最多 2 个。片段多时低内存下更容易 S_LIMIT。
        if (!budget.take(Work::Reserve)) { return false; }
        auto* input = static_cast<RangeInput*>(kmalloc(sizeof(RangeInput)));
        if (!input) { fail(tx, S_LIMIT); break; }
        *input = {tx.node, nullptr};
        if (tx.inputTail) { tx.inputTail->next = input; } else { tx.inputs = input; }
        tx.inputTail = input; ++tx.inputsCount; if (tx.node->allocation) { ++tx.inputAnon; }
        tx.piece = tx.sourceSeen = 0; tx.stage = RangeStage::Piece; break;
      }
      case RangeStage::Piece: {
        if (tx.piece == 3) {
          if (tx.node->type == VmaType::Anonymous && tx.sourceSeen != tx.node->resident) { panic("Range resident validation", tx.sourceSeen, tx.node->resident); }
          tx.stage = RangeStage::Advance; break;
        }
        auto& n = *tx.node;
        const u32 boundaries[] = {n.startPage, clamp(tx.request.base / PAGE_SIZE, n), clamp(tx.request.end / PAGE_SIZE, n), stop(n)};
        tx.countPage = boundaries[tx.piece]; tx.pieceEnd = boundaries[tx.piece + 1];
        if (tx.countPage == tx.pieceEnd) { ++tx.piece; break; }
        const bool include = tx.piece != 1 || tx.kind == TransactionKind::Protect;
        if (include) {
          const u8 flags = tx.piece == 1 ? protection(n.flags, tx.request.write) : n.flags;
          if (tx.outputTail && stop(*tx.outputTail) == tx.countPage && compatible(*tx.outputTail, n, flags)) {
            tx.outputTail->pageCount += tx.pieceEnd - tx.countPage;
          } else {
            if (!budget.take(Work::Reserve)) { return false; }
            VmaNode* out = nullptr;
#ifdef SINO_SHELL_BRIDGE
            if (!mmtest::fail(as.pd, mmtest::Stage::Fragment))
#endif
            { out = static_cast<VmaNode*>(kmalloc(sizeof(VmaNode))); }
            if (!out) { fail(tx, S_LIMIT); break; }
            *out = VmaNode{tx.countPage, tx.pieceEnd - tx.countPage, 0, n.lock_count, flags, n.type};
            if (!vma_prepare_identity(*out)) { kfree(out); fail(tx, S_LIMIT); break; }
            out->allocation = n.allocation; out->sharing = n.sharing;
            if (tx.outputTail) { tx.outputTail->planNext = out; } else { tx.outputs = out; }
            tx.outputTail = out; ++tx.outputsCount; if (out->allocation) { ++tx.outputAnon; }
          }
        }
        tx.stage = RangeStage::Count; break;
      }
      case RangeStage::Count: {
        auto& n = *tx.node;
        const bool include = tx.piece != 1 || tx.kind == TransactionKind::Protect;
        if (n.type == VmaType::Anonymous && !n.resident) { tx.countPage = tx.pieceEnd; }
        while (tx.countPage < tx.pieceEnd && budget.available(2)) {
          budget.take(Work::Table);
          const auto info = paging_user_table_info(as.pd, tx.countPage * PAGE_SIZE);
          const u32 end = ((tx.countPage / 1024) + 1) * 1024;
          u32 count = 0;
          if (!info.present) { tx.countPage = end < tx.pieceEnd ? end : tx.pieceEnd; }
          else if (!(tx.countPage % 1024) && end <= tx.pieceEnd) { count = info.present; tx.countPage = end; }
          else { budget.take(Work::Pte); count = !!(paging_user_entry(as.pd, tx.countPage * PAGE_SIZE) & PAGE_PRESENT); ++tx.countPage; }
          tx.sourceSeen += count; if (include) { tx.outputTail->resident += count; }
        }
        if (tx.countPage != tx.pieceEnd) { return false; }
        ++tx.piece; tx.stage = RangeStage::Piece; break;
      }
      case RangeStage::Advance:
        if (!next(as, budget)) { return false; } break;
      case RangeStage::Pages: {
        const bool whole = tx.kind == TransactionKind::UnmapAllocation;
        auto* n = whole ? tx.node : tx.input ? tx.input->node : nullptr;
        if (!n) { tx.stage = whole ? RangeStage::Collect : RangeStage::Detach; break; }
        if (whole && n->allocation != tx.allocation) {
          const u32 cost = 2 * (as.vma_root ? as.vma_root->height : 0) + 2;
          if (!budget.take(Work::Vma, cost)) { return false; }
          tx.node = vma_next(n); break;
        }
        const u32 begin = clamp(tx.request.base / PAGE_SIZE, *n) * PAGE_SIZE, end = clamp(tx.request.end / PAGE_SIZE, *n) * PAGE_SIZE;
        if (!tx.pages.address) { tx.pages = {begin, {}}; }
        const auto before = tx.pages.freed;
        const u32 low = page_pool_low().free, high = page_pool_high().free;
        bool done;
        if (tx.kind == TransactionKind::Protect) {
          done = paging_user_protect_step(as.pd, tx.pages.address, end, tx.request.write, budget);
        } else {
          done = paging_user_release_step(as.pd, tx.pages, end, false, budget);
          const u32 count = tx.pages.freed.total() - before.total(), lowCount = tx.pages.freed.low - before.low;
          if (lowCount > as.lowUserPages || (n->allocation && (count > n->resident || count > as.pages_used || lowCount > as.lowAnonPages))) { panic("Range resident ownership", count, lowCount); }
          if (n->allocation) { n->resident -= count; }
          if (n->allocation) { as.pages_used -= count; as.lowAnonPages -= lowCount; }
          as.lowUserPages -= lowCount;
        }
        tx.releasedLow += page_pool_low().free - low; tx.releasedHigh += page_pool_high().free - high;
        if (!done) { return false; }
        if (whole) { tx.stage = RangeStage::Detach; } else { tx.input = tx.input->next; }
        tx.pages = {}; break;
      }
      case RangeStage::Detach: {
        const bool whole = tx.kind == TransactionKind::UnmapAllocation;
        if (!whole && !tx.inputs) { tx.stage = RangeStage::Insert; break; }
        if (!budget.tree(as.vma_root ? as.vma_root->height : 0)) { return false; }
        auto* input = whole ? nullptr : tx.inputs;
        auto* n = whole ? tx.node : input->node;
        auto* following = whole && n != tx.last ? vma_next(n) : nullptr;
        if (!whole) { tx.inputs = input->next; }
        if (hooks.detaching) { hooks.detaching(hooks.owner, *n); }
        if (!as.remove(n, MappingAccess::Transaction)) { panic("Range detach", n->startPage, 0); }
        if (auto* allocation = n->allocation; allocation && !allocation->fragments && !allocation->collecting) {
          allocation->collecting = true; allocation->collectNext = tx.collected; tx.collected = allocation;
        }
        const u32 low = page_pool_low().free, high = page_pool_high().free;
        kfree(n); kfree(input); released(tx, low, high);
        if (whole) { tx.node = following; tx.stage = RangeStage::Pages; }
        return false;
      }
      case RangeStage::Insert: {
        if (!tx.outputs) { tx.stage = RangeStage::Collect; break; }
        if (!budget.tree(as.vma_root ? as.vma_root->height : 0)) { return false; }
        auto* n = tx.outputs; auto* following = n->planNext;
        if (!as.insert(n, MappingAccess::Transaction)) { panic("Range insert", n->startPage, 0); }
        tx.outputs = following; n->planNext = nullptr;
        if (hooks.attached) { hooks.attached(hooks.owner, *n); }
        return false;
      }
      case RangeStage::Collect: {
        if (!tx.collected) { tx.phase = TransactionPhase::Complete; return true; }
        budget.take(Work::Unmap);
        auto* record = tx.collected; tx.collected = record->collectNext;
        record->collectNext = nullptr; record->collecting = false;
        if (!record->fragments) {
          const u32 low = page_pool_low().free, high = page_pool_high().free;
          as.releaseAllocation(record); released(tx, low, high);
        }
        break;
      }
      case RangeStage::Rollback:
        if (!rollback(tx, budget)) { return false; }
        tx.phase = TransactionPhase::Complete; return true;
    }
    if (tx.phase == TransactionPhase::Complete) { return true; }
  }
  return false;
}
namespace {
int drive(AddressSpace& space, RangeRequest request) {
  begin_range(space, request, ~0u);
  MaintenanceStats stats{}; MaintenanceBudget budget{};
  for (u32 rounds = 0; rounds < 4096; ++rounds) {
    budget.begin(stats); budget.turn();
    if (range_step(space, budget, {})) {
      const int result = space.transaction.result; space.transaction = {}; return result;
    }
    budget.finish();
    if (budget.used > MaintenanceBudget::Limit) { panic("Range selftest budget", budget.used, 0); }
  }
  panic("Range selftest progress", 0, 0); return S_INVALID;
}
}
void range_selftest() {
  const u32 before = free_pages;
  AddressSpace space{};
  if (!space.initialize() || !(space.pd = paging_user_create())) { panic("Range selftest space", 0, 0); }
  auto* a = space.createAllocation(USER_BASE / PAGE_SIZE, 2);
  auto* b = space.createAllocation(USER_BASE / PAGE_SIZE + 2, 2);
  for (u32 index = 0; index < 2; ++index) {
    auto* node = static_cast<VmaNode*>(kmalloc(sizeof(VmaNode)));
    if (!node || !a || !b) { panic("Range selftest allocation", index, 0); }
    *node = VmaNode{USER_BASE / PAGE_SIZE + index * 2, 2};
    node->allocation = index ? b : a;
    node->setFlag(VmaNode::Flag::Read, true); node->setFlag(VmaNode::Flag::Write, true);
    if (!space.insert(node) || space.prepare(node->startPage * PAGE_SIZE, true, true) != UserPageStatus::Ok) { panic("Range selftest populate", index, 0); }
  }
  const RangeRequest protect{TransactionKind::Protect, USER_BASE, USER_BASE + 4 * PAGE_SIZE, false, false, false};
  if (drive(space, protect) != S_OK || space.allocationCount != 2 || space.anonFragments != 2 ||
      (paging_user_flags(space.pd, USER_BASE) & PAGE_WRITE) || (paging_user_flags(space.pd, USER_BASE + 2 * PAGE_SIZE) & PAGE_WRITE) ||
      !vma_check(space.vma_root)) { panic("Range generic adjacent mappings", 0, 0); }
  auto restricted = protect; restricted.singleAllocation = true; restricted.write = true;
  if (drive(space, restricted) != S_INVALID || (paging_user_flags(space.pd, USER_BASE) & PAGE_WRITE)) { panic("Range syscall allocation boundary", 0, 0); }
  const RangeRequest unmap{TransactionKind::UnmapRange, USER_BASE, USER_BASE + 4 * PAGE_SIZE, false, false, false};
  if (drive(space, unmap) != S_OK || space.vma_root || space.allocations || space.allocationCount ||
      space.reservedPages || space.pages_used || space.lowUserPages || space.lowAnonPages) { panic("Range generic allocation accounting", 0, 0); }
  paging_user_destroy(space.pd);
  if (free_pages != before) { panic("Range generic resource return", free_pages, before); }
  pr_debug("RANGE transaction ownership self-check passed\n");
}

}
