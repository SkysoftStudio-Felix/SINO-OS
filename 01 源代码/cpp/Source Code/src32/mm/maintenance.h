#ifndef SINO_MM_MAINTENANCE_H
#define SINO_MM_MAINTENANCE_H
#include "../types.h"
namespace mm {
enum class MaintenanceWork : u32 { Owner, Vma, Table, Pte, Copy, Reserve, Index, Validate, Rollback, Unmap, Reference, Count };
struct MaintenanceStats {
  u32 rounds, lastUnits, maxUnits, deferred;
  u32 last[(u32)MaintenanceWork::Count], total[(u32)MaintenanceWork::Count];
  u32 invalidated, lowTurns, highTurns, globalTurns;
  u32 transactionsDone, cleanupRounds, destroyedPages;
  u32 releasedLow, releasedHigh;
  u32 highWhileLow;
  u32 gateBlocks, cleanupFinished, cleanupAborted, maxWorkStreak, workStreak;
};
static_assert(sizeof(MaintenanceStats) == 164, "host maintenance inspection layout");
// Visits cost one unit; copying/zeroing a page costs 16. A turn borrows from
// this same round allowance. It never creates or refills a private quota.
// TODO(8.7审查)：维护吞吐受调度节拍限制。每个 step 每条工作线最多借 64 单位，释放一页约 3 单位，
// 一个 step 约推进 20 页；有 CPU 密集线程时 step 间隔 10–20 ms，大区解除或进程退出约 4 MiB/s，
// 1 GiB 要几分钟。以后可在有积压时按 tick 追加额度，或让发起者用自己的时间片分批推进
// （参考 Linux 解除映射路径里的 cond_resched）。
struct MaintenanceBudget {
  static constexpr u32 Limit = 256, Turn = 64;
  u32 used, stop;
  MaintenanceStats* stats;
  void begin(MaintenanceStats& value) {
    used = 0; stop = Limit; stats = &value; ++value.rounds;
    for (auto& count : value.last) { count = 0; }
  }
  void turn() { stop = used + Turn < Limit ? used + Turn : Limit; }
  bool take(MaintenanceWork kind, u32 count = 1) {
    const u32 cost = kind == MaintenanceWork::Copy || kind == MaintenanceWork::Reserve ? 16 : 1;
    if (count > (stop - used) / cost) { ++stats->deferred; return false; }
    used += count * cost;
    stats->last[(u32)kind] += count; stats->total[(u32)kind] += count;
    return true;
  }
  // One allocation-free AVL mutation is indivisible. Reserve its bounded O(height)
  // cost from the same global allowance, then yield this lane immediately.
  bool tree(u32 height) {
    const u32 units = 8 * height + 16;
    if (units > Limit - used) { ++stats->deferred; return false; }
    stop = used + units; take(MaintenanceWork::Index, units); stop = used; return true;
  }
  bool available(u32 units = 1) const { return units <= stop - used; }
  void finish() {
    stats->lastUnits = used;
    if (used > stats->maxUnits) { stats->maxUnits = used; }
    stats->workStreak = used ? stats->workStreak + 1 : 0;
    if (stats->workStreak > stats->maxWorkStreak) { stats->maxWorkStreak = stats->workStreak; }
  }
};
}
extern "C" mm::MaintenanceStats memory_maintenance_stats;
#endif
