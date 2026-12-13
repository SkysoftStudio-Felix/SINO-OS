#ifndef SINO_MM_ADDRESS_SPACE_H
#define SINO_MM_ADDRESS_SPACE_H
#include "../api.h"
#include "paging.h"
#include "vma.h"
namespace mm {
enum class UserPageStatus : u8 {
  Ok, Invalid, DataNoMemory, TableNoMemory, AddressLimit, QuotaLimit, MetadataNoMemory, Admission,
  Blocked, WriteProtected
};
enum class PageAction : u8 { Ready, ZeroAnonymous, PermissionDenied, MissingMapping, WriteProtected, Blocked };
struct PageResolution { PageAction action; VmaNode* region; };
struct PageReservation { phys_t data; u32* table; };
struct UserPageAllocation { phys_t page; UserPageStatus status; };
struct AddressSpace;
struct VmAllocation {
  AddressSpace* owner;
  u64 identity;
  u32 basePage, endPage, reservedPages, fragments;
  VmAllocation *previous, *next, *collectNext;
  bool collecting;
};
// TODO(8.7审查)：正式路径只用 initialize() 里的默认策略，非默认值没有调用者，预留/驻留两项独立限额也没有用例
// （只供专项使用的 range-policy 旋钮已删除）。接入真实调用者（例如按进程的内存上限）时一并补测。
struct AddressPolicy { u32 allocations, fragments, reservedPages, residentPages; };
enum class MappingAccess : u8 { Ordinary, Transaction };
enum class TransactionKind : u8 { Purge, Protect, UnmapRange, UnmapAllocation };
enum class RangeStage : u8 { Lookup, Left, Validate, Input, Piece, Count, Advance, Pages, Detach, Insert, Collect, Rollback };
struct RangeInput { VmaNode* node; RangeInput* next; };
struct RangeRequest {
  TransactionKind kind;
  u32 base, end;
  bool write, singleAllocation, keepBase;
};
enum class TransactionPhase : u8 { None, Prepare, Commit, Complete };
struct AddressTransaction {
  TransactionPhase phase;
  TransactionKind kind;
  RangeStage stage;
  RangeRequest request;
  u32 initiator;
  int result;
  VmAllocation* allocation;
  VmAllocation* collected;
  RangeInput *inputs, *inputTail, *input;
  VmaNode *outputs, *outputTail, *node, *first, *last;
  u32 piece, countPage, pieceEnd, sourceSeen, inputsCount, outputsCount;
  u32 coverage;
  bool includeRight, validated, changed;
  u32 inputAnon, outputAnon;
  u32 base, end, validate, expected, seen;
  u64 identity, revision;
  PagingReleaseCursor pages;
  u32 lowBefore, highBefore;
  u32 releasedLow, releasedHigh;
};
struct AddressLayout {
  u32 begin, end, preferred, reservedBegin, reservedEnd;
  static constexpr AddressLayout native() { return {USER_BASE, USER_END, USER_STACK_END, USER_ARGUMENTS, USER_STACK_END}; }
  bool anonymousRange(u32 base, u32 bytes) const;
  u32 anonymousPages() const { return (reservedBegin - begin + end - reservedEnd) / PAGE_SIZE; }
};
struct AddressSpace {
  u32* pd;
  VmaNode* vma_root;
  AddressLayout layout;
  u64 identity;
  bool closing;
#ifdef SINO_SHELL_BRIDGE
  bool traceRange;
#endif
  AddressTransaction transaction;
  u32 pages_used, lowUserPages, lowAnonPages;
  VmaNode* purgeFirst;
  VmaNode* purgeLast;
  u32 purgeCount;
  AddressPolicy policy;
  VmAllocation* allocations;
  u32 allocationCount, anonFragments, reservedPages;
  bool initialize();
  bool insert(VmaNode* node, MappingAccess access = MappingAccess::Ordinary);
  bool remove(VmaNode* node, MappingAccess access = MappingAccess::Ordinary);
  VmAllocation* createAllocation(u32 basePage, u32 pages);
  void releaseAllocation(VmAllocation* allocation);
  bool closed() const { return closing || transaction.phase != TransactionPhase::None; }
  bool findAnonymous(u32 pages, u32& basePage, u32 alignment = 1) const;
  struct Capacity { u32 totalPages, largestPages; };
  Capacity capacity() const;
  PageResolution inspect(u32 page, bool write, u32* visits = nullptr) const;
  UserPageAllocation allocate(u32 va, bool write, bool anonymous = false, PageReservation* reservation = nullptr);
  UserPageStatus prepare(u32 page, bool write, bool populate, PageReservation* reservation = nullptr);
};
static_assert(__is_trivially_copyable(AddressSpace), "address spaces require explicit initialization and destruction");
void address_space_selftest();
}
#endif
