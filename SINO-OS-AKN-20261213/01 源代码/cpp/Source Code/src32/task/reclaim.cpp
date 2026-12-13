#include "internal.h"
#include "../mm/vma.h"
#include "../panic.h"
namespace task {
namespace {
using mm::VmaNode;
using Work = mm::MaintenanceWork;
constexpr u32 OwnerWords = (MaxProcesses + 31) / 32;
u32 purgeOwners[OwnerWords], lowOwners[OwnerWords], lowCursor, lowEpoch;
u64 candidateEpoch;
void indexOwner(Process& p) {
  const u32 slot = (u32)(&p - processes), bit = 1u << (slot % 32);
  const bool live = p.state == 1 && p.pid;
  purgeOwners[slot / 32] = (purgeOwners[slot / 32] & ~bit) | (live && p.space.purgeCount ? bit : 0);
  lowOwners[slot / 32] = (lowOwners[slot / 32] & ~bit) | (live && p.space.lowAnonPages ? bit : 0);
}
bool linked(const Process& p, const VmaNode& n) { return p.space.purgeFirst == &n || n.purgePrevious || n.purgeNext; }
void append(Process& p, VmaNode& n) {
  n.purgePrevious = p.space.purgeLast; n.purgeNext = nullptr;
  if (p.space.purgeLast) { p.space.purgeLast->purgeNext = &n; } else { p.space.purgeFirst = &n; }
  p.space.purgeLast = &n; ++p.space.purgeCount;
}
struct Key {
  u32 pid, base, end, pages;
  u64 identity, revision;
  i16 priority;
};
struct Sample { u32 address; u16 inside; bool table; };
constexpr u32 MaxTables = (USER_END - USER_BASE) / TABLE_BYTES;
Sample samples[3][2][MaxTables];
struct Scan {
  u32 slot, pid, remaining, nextBase, address, tableEnd, sampleCount, validate;
  u32 currentBuffer, bestBuffer, bestSamples;
  bool owner, estimating, selecting, started;
  u64 epoch;
  Key candidate, best;
};
Scan scans[3];
Key deferredCandidates[3];
bool lookupDeferred;
VmaNode* lookup(Process& p, u32 base) {
  // An AVL with <= 65535 anonymous fragments plus fixed image/stack nodes
  // has height below 32. Reserve that bound, charge only the actual visits.
  if (!maintenanceBudget.available(32)) { lookupDeferred = true; return nullptr; }
  u32 visits = 0;
  auto* n = mm::vma_find_exact(p.space.vma_root, base, &visits);
  if (visits > 32 || !maintenanceBudget.take(Work::Vma, visits)) { panic("VMA lookup budget bound", visits, p.pid); }
  return n;
}
VmaNode* resolve(const Key& key, Process*& p) {
  p = findProcess(key.pid);
  if (!p || p->state != 1 || accessClosed(*p) || !p->space.pd || p->reclaim_priority != key.priority) { return nullptr; }
  auto* n = lookup(*p, key.base / PAGE_SIZE);
  return n && canPurge(*n) && n->identity == key.identity && n->revision == key.revision &&
    (n->startPage + n->pageCount) * PAGE_SIZE == key.end ? n : nullptr;
}
bool better(const Key& a, const Key& b) {
  return a.pages && (!b.pid || a.priority > b.priority || (a.priority == b.priority &&
    (a.pages > b.pages || (a.pages == b.pages && (a.pid < b.pid || (a.pid == b.pid && a.base < b.base))))));
}
void advance(Scan& s, Process* p, VmaNode* n) {
  if (p && n && linked(*p, *n)) { forgetReclaim(*p, *n); append(*p, *n); indexOwner(*p); }
  if (s.remaining) { --s.remaining; }
  if (!s.remaining) { ++s.slot; s.owner = false; }
  s.candidate = {}; s.estimating = false; s.sampleCount = s.validate = s.tableEnd = 0;
}
bool validateSample(ReclaimScope scope, const Key& key, Sample& sample, u32& pages) {
  Process* p = findProcess(key.pid);
  if (!p || !maintenanceBudget.take(Work::Table)) { return false; }
  const auto info = paging_user_table_info(p->space.pd, sample.address);
  const bool table = sample.inside && sample.inside == info.present;
  if (scope == ReclaimScope::Low && table != sample.table) { pages = table ? pages + 1 : pages - 1; }
  sample.table = table;
  return true;
}
}
bool canPurge(const mm::VmaNode& n) {
  return n.type == mm::VmaType::Anonymous && n.hasFlag(VmaNode::Flag::Purgeable) && !n.lock_count && n.resident;
}
void forgetReclaim(Process& p, mm::VmaNode& n) {
  if (!linked(p, n)) { return; }
  if (n.purgePrevious) { n.purgePrevious->purgeNext = n.purgeNext; } else { p.space.purgeFirst = n.purgeNext; }
  if (n.purgeNext) { n.purgeNext->purgePrevious = n.purgePrevious; } else { p.space.purgeLast = n.purgePrevious; }
  n.purgePrevious = n.purgeNext = nullptr;
  if (!p.space.purgeCount) { panic("Purge index underflow", p.pid, n.startPage); }
  --p.space.purgeCount; indexOwner(p);
}
void refreshReclaim(Process& p, mm::VmaNode& n) {
  // Revoking a locked candidate is an invalidation even if a scanner has not
  // reached it yet. Count the index event as well as stale-snapshot rejection.
  if (n.lock_count && linked(p, n)) { ++memory_maintenance_stats.invalidated; }
  if (canPurge(n) || linked(p, n)) { ++candidateEpoch; }
  ++n.revision;
  if (canPurge(n) && n.linked && p.state == 1) {
    if (!linked(p, n)) { append(p, n); }
  } else { forgetReclaim(p, n); }
  indexOwner(p);
}
void refreshLowReclaim(Process& p) { ++lowEpoch; indexOwner(p); }
void revokeReclaim(Process& p) { indexOwner(p); }
u32 lowReclaimEpoch() { return lowEpoch; }
u32 lowReclaimCount() {
  u32 count = 0;
  for (u32 word : lowOwners) {
    word -= (word >> 1) & 0x55555555u;
    word = (word & 0x33333333u) + ((word >> 2) & 0x33333333u);
    word = (word + (word >> 4)) & 0x0f0f0f0fu;
    count += (word * 0x01010101u) >> 24;
  }
  return count;
}
Process* lowReclaimFirst() {
  for (u32 offset = 0; offset < OwnerWords; ++offset) {
    if (!maintenanceBudget.take(Work::Owner)) { return nullptr; }
    const u32 word = ((lowCursor / 32) + offset) % OwnerWords;
    u32 bits = lowOwners[word];
    if (!offset) { bits &= ~0u << (lowCursor % 32); }
    if (bits) { lowCursor = word * 32 + (u32)__builtin_ctz(bits); return &processes[lowCursor]; }
  }
  // The suffix was empty. Wrap on the next visit rather than scan owners.
  lowCursor = 0;
  return nullptr;
}
void rotateLowReclaim(Process& p) { lowCursor = ((u32)(&p - processes) + 1) % MaxProcesses; }

ReclaimProgress selectPurge(ReclaimScope scope, Process*& owner, mm::VmaNode*& region) {
  lookupDeferred = false;
  auto& s = scans[(u32)scope];
  auto& deferred = deferredCandidates[(u32)scope];
  if (!s.started) { s.started = true; s.epoch = candidateEpoch; }
  auto* buffers = samples[(u32)scope];
  if (!s.estimating && !s.selecting && !s.best.pid) { s.bestBuffer = 1; }
  while (maintenanceBudget.available(8)) {
    if (s.selecting) {
      if (!maintenanceBudget.take(Work::Validate, 2)) { break; }
      auto* n = resolve(s.best, owner);
      if (lookupDeferred) { break; }
      if (!n) {
        ++memory_maintenance_stats.invalidated; deferred = s.best;
        s = {}; return ReclaimProgress::ScanPending;
      }
      if (scope != ReclaimScope::Global && s.validate < s.bestSamples) {
        if (!maintenanceBudget.available()) { break; }
        const u32 before = s.best.pages;
        validateSample(scope, s.best, buffers[s.bestBuffer][s.validate++], s.best.pages);
        if (before != s.best.pages) {
          ++memory_maintenance_stats.invalidated; deferred = s.best;
          s = {}; return ReclaimProgress::ScanPending;
        }
        continue;
      }
      region = n; s = {}; deferred = {}; return ReclaimProgress::Released;
    }
    if (s.slot == MaxProcesses) {
      if (!s.best.pid) {
        const bool changed = s.epoch != candidateEpoch || deferred.pid;
        s = {}; deferred = {}; return changed ? ReclaimProgress::ScanPending : ReclaimProgress::Exhausted;
      }
      s.selecting = true; s.validate = 0; continue;
    }
    if (!s.owner) {
      if (!maintenanceBudget.take(Work::Owner)) { break; }
      const u32 word = s.slot / 32;
      const u32 bits = purgeOwners[word] & (~0u << (s.slot % 32));
      if (!bits) { s.slot = (word + 1) * 32 < MaxProcesses ? (word + 1) * 32 : MaxProcesses; continue; }
      s.slot = word * 32 + (u32)__builtin_ctz(bits);
      auto& p = processes[s.slot];
      s.pid = p.pid; s.remaining = p.space.purgeCount; s.nextBase = p.space.purgeFirst->startPage;
      s.owner = true;
    }
    Process& p = processes[s.slot];
    if (p.state != 1 || accessClosed(p) || p.pid != s.pid || !p.space.purgeCount || !s.remaining) {
      ++s.slot; s.owner = false; s.candidate = {}; s.estimating = false; continue;
    }
    if (!s.estimating) {
      auto* n = lookup(p, s.nextBase);
      if (lookupDeferred) { break; }
      if (!n || !canPurge(*n)) { n = p.space.purgeFirst; }
      s.nextBase = n->purgeNext ? n->purgeNext->startPage : p.space.purgeFirst->startPage;
      s.candidate = {p.pid, n->startPage * PAGE_SIZE, (n->startPage + n->pageCount) * PAGE_SIZE,
        scope == ReclaimScope::Global ? n->resident : 0, n->identity, n->revision, p.reclaim_priority};
      s.estimating = true; s.address = s.candidate.base; s.sampleCount = s.validate = s.tableEnd = 0;
      // A winner invalidated after the pass must not immediately beat all
      // stable alternatives again. Its queue turn resumes after this pass.
      if (deferred.pid == p.pid && deferred.identity == n->identity) {
        if (!maintenanceBudget.take(Work::Index, 2)) { break; }
        advance(s, &p, n); continue;
      }
    }
    Process* check;
    auto* n = resolve(s.candidate, check);
    if (lookupDeferred) { break; }
    if (!n) {
      ++memory_maintenance_stats.invalidated;
      if (!maintenanceBudget.take(Work::Index, 2)) { break; }
      auto* changed = lookup(p, s.candidate.base / PAGE_SIZE);
      if (lookupDeferred) { break; }
      advance(s, &p, changed); continue;
    }
    if (scope != ReclaimScope::Global && s.address < s.candidate.end) {
      if (!s.tableEnd) {
        if (!maintenanceBudget.take(Work::Table)) { break; }
        const u32 boundary = (pde_index(s.address) + 1) * TABLE_BYTES;
        s.tableEnd = boundary < s.candidate.end ? boundary : s.candidate.end;
        if (!paging_user_table_info(p.space.pd, s.address).present) { s.address = s.tableEnd; s.tableEnd = 0; continue; }
        buffers[s.currentBuffer][s.sampleCount] = {s.address, 0, false};
      }
      if (!maintenanceBudget.available(2)) { break; }
      if (!maintenanceBudget.take(Work::Pte)) { break; }
      const u32 entry = paging_user_entry(p.space.pd, s.address);
      if (entry & PAGE_PRESENT) {
        ++buffers[s.currentBuffer][s.sampleCount].inside;
        const bool low = entry_address(entry) < direct_map_end;
        if (low == (scope == ReclaimScope::Low)) { ++s.candidate.pages; }
      }
      s.address += PAGE_SIZE;
      if (s.address == s.tableEnd) {
        auto& sample = buffers[s.currentBuffer][s.sampleCount++];
        validateSample(scope, s.candidate, sample, s.candidate.pages);
        s.tableEnd = 0;
      }
      continue;
    }
    if (!maintenanceBudget.take(Work::Index, 2)) { break; }
    if (better(s.candidate, s.best)) {
      s.best = s.candidate; s.bestSamples = s.sampleCount;
      s.bestBuffer = s.currentBuffer; s.currentBuffer ^= 1;
    }
    advance(s, &p, n);
  }
  return ReclaimProgress::ScanPending;
}
}
