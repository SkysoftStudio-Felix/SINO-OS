#ifndef SINO_TASK_INTERNAL_H
#define SINO_TASK_INTERNAL_H
#include "task.h"
#include "../mm/paging.h"
#include "kernel_stack.h"
#include "schedule.h"
#include "collections.h"
#include "wait.h"
#include "../terminal.h"
#include "../mm/maintenance.h"
#include "../mm/address_space.h"

namespace mm { struct VmaNode; }

// 仅 task 实现使用；其他子系统通过 task.h 的窄接口访问。
namespace task {
inline constexpr int MaxProcesses = 64;
inline constexpr int MaxThreads = 4;
static_assert(MaxThreads < 8, "TID ABI reserves three low bits for slot + 1");
inline constexpr u32 UserStackBytes = 16384u;
inline constexpr u32 UserStackGuardBytes = 16384u;
static_assert((MaxThreads - 1) * (UserStackBytes + UserStackGuardBytes) <=
              USER_STACK_END - USER_MAIN_STACK_TOP, "worker stacks must fit their window");

struct UserFrame {
  Frame frame;
  u32 useresp, ss;
};
static_assert(sizeof(UserFrame) == 60, "user_enter frame size");
static_assert(__builtin_offsetof(UserFrame, useresp) == 52, "iret user ESP offset");
static_assert(__builtin_offsetof(Frame, cs) == 44, "interrupt_common CS offset");

enum class ThreadState : int { UNUSED, READY, RUNNING, SLEEPING, BLOCKED, EXITED };
struct Process;
using UserPageStatus = mm::UserPageStatus;
enum class MemoryKind : u8 { None, Fault, Syscall, Wait };
// Only Low/Data have recovery queues. Non-page failures never enter reclaim.
enum class MemoryDomain : u8 { Low, Data, Address, Quota, Metadata, Admission };
struct MemoryRequest : mm::PageReservation {
  MemoryKind kind;
  MemoryDomain domain;
  UserPageStatus failure;
  bool write, failed, recovering, recheck;
  u32 page, pid;
  mm::AddressSpace* space;
  u64 lifetime;
  u32 attempts, work, lowEpoch, highEpoch;
  bool active() const { return kind != MemoryKind::None; }
};

struct Thread;
// Observation links do not schedule a thread or retain an object reference.
struct MemoryWatch {
  QueueLink<MemoryWatch> link;
  Thread* thread;
  QueueLink<MemoryWatch>& queueLink() { return link; }
};
struct Thread {
  ThreadState state;
  u32 wake;
  u32 waitObject;
  u32 waitGeneration;
  bool waitNotified;
  WaitReason waitOp;
  u32 waitDeadline;
  u32 waitHandle;
  int waitTimed;
  union {
    TerminalRequest waitTerminal;
    ConsoleWaitRequest waitConsole;
  };
  UserFrame saved;
  MemoryRequest memory;
  MemoryWatch memoryWatch, handleWatch;
  QueueLink<Thread> schedLink;
  TimerNode timer;
  Process* process;
  u32 index;
  u32 stackTop;
  u32 tid, joinObject;
  int exitCode;
  Thread* joiner;
  Thread* joinTarget;

  QueueLink<Thread>& queueLink() { return schedLink; }
  WaitKey waitKey() const { return {waitObject, waitGeneration, waitOp}; }
  void initialize(Process* owner, u32 slot, u32 entry, u32 top, u32 initialBytes = 0, u32 token = 0, u32 record = 0);
  void releaseJoinClaim();
  void dropJoinRecord();
  void block(u32 object, WaitReason op, u32 timeout, u32 handle = 0);
  void reblock();
  void sleep(u32 delay);
  void cancel(bool pass = true);
  void finishWait(int result, u32 now);
  int waitExpired(u32 now) const;
};
static_assert(__is_trivially_copyable(Thread), "thread state needs no runtime construction");

enum class ReclaimClass : i16 {
  System = -1000, Service = -800, Foreground = 0, InteractiveBackground = 200,
  Background = 400
};
enum class ProcessLife : u8 { Empty, Building, Live, Cleaning };
enum class CleanupPhase : u8 { None, Group, Transaction, Threads, Handles, Interactive, Vmas, Allocations, Paging, Stack, Leases, Objects, Publish, Final };
using TransactionPhase = mm::TransactionPhase;
struct DeferredReservation { phys_t data; u32* table; };
struct CleanupCursor {
  CleanupPhase phase;
  u32 slot, expectedLow, initialPages, groupBarrier;
  mm::VmaNode* node;
  PagingReleaseCursor pages;
  DeferredReservation reservations[MaxThreads];
  ObjectCleanup objects;
  bool reclaimLog;
  u32 lowBefore, highBefore, freeBefore;
  u32 releasedLow, releasedHigh;
};
struct Process {
  terminal::ControlIdentity consoleCompletion;
  u32 pid, state, caps;
  ProcessLife life;
  CleanupCursor cleanup;
  mm::AddressSpace space;
  IntrusiveQueue<Thread> gated;
  u32 group_id;
  int code;
  KernelStack kernelStack;
  Thread thread[MaxThreads];
  Handle handles[HANDLES];
  char name[32];
  u32 policy, workspace_frontend, input_frontend;
  u32 completion_object;
  u32 reason, fault_vector;
  CliInfo* interactive;
  u32 directory;
  u32 boot_directory;
  u32 desktop_owner;
  i16 reclaim_priority;
  bool reclaimPeer;
#ifdef SINO_SHELL_BRIDGE
  bool poolProbeProtected;
#endif
  QueueLink<Process> reapLink;
  TimerNode timer;
  QueueLink<Process>& queueLink() { return reapLink; }
  void retire(u32 why, int result, u32 vector = 0);
};
static_assert(__is_trivially_copyable(Process), "released process slots can be zeroed");

extern Process processes[MaxProcesses];
extern Process* current;
extern int currentThread;
void reapAndExpireRuns();
void serviceCleanup();
void serviceTransactions();
bool transactionWork();
void abandonProcess(Process& process);
void queueReap(Process& process);
void closeAccess(Process& process);
void openAccess(Process& process);
void parkAccess(Thread& thread);
bool accessClosed(const Process& process);
void revokeReclaim(Process& process);
enum class ReclaimScope : u8 { Global, Low, High };
enum class ReclaimProgress : u8 { Exhausted, ScanPending, Released };
ReclaimProgress reclaimLowest(ReclaimScope scope);
ReclaimProgress purgeOneRegion(ReclaimScope scope, u32 request = 0);
extern mm::MaintenanceBudget maintenanceBudget;
extern bool maintenanceCommitted;
Process* findProcess(u32 pid);
bool canPurge(const mm::VmaNode& region);
void refreshReclaim(Process& process, mm::VmaNode& region);
void forgetReclaim(Process& process, mm::VmaNode& region);
void refreshLowReclaim(Process& process);
ReclaimProgress selectPurge(ReclaimScope scope, Process*& process, mm::VmaNode*& region);
Process* lowReclaimFirst();
u32 lowReclaimCount();
u32 lowReclaimEpoch();
void rotateLowReclaim(Process& process);
void requestReclaim(bool urgent = false);
void requestPoolReclaim();
void initScheduler();
void waitSelfTest();
void enqueueReady(Thread& thread);
Thread* takeReady();
u32 readyCount();
void armTimer(TimerNode& timer, u32 deadline, TimerKind kind, void* target);
void disarmTimer(TimerNode& timer);
void expireTimers(u32 now, mm::MaintenanceBudget* budget = nullptr);
bool queuedWork(u32 now);
bool cleanupWork();
Process* takeReap();
void detachProcess(Process& process);
void setEntryStack(const Process& process);
void leave(Frame* frame);
int retryWait(Thread* thread);
void cancelMemory(Thread& thread);
void noteMemoryFailure(u32 page, bool write, UserPageStatus status);
bool parkMemoryFault(Frame* frame, u32 page, bool write, UserPageStatus status, bool fromUser = true);
bool parkMemorySyscall(Frame* frame, u32 result, bool fromUser = true);
bool parkMemoryWait(Frame* frame, bool fromUser = true);
void observeMemoryWait(Thread& thread);
void forgetMemoryWait(Thread& thread);
void recheckMemoryWait(Thread& thread);
bool resumeMemory(Thread& thread);
void serviceMemory();
bool memoryHasWork();
ReclaimProgress recoverMemoryResource(MemoryDomain domain);
u32 dispatchSyscall(Frame* frame);
int joinResult(Thread& caller, Frame& frame);
extern "C" void user_enter(UserFrame*);

// 仅供薄 C ABI 桥接与 task 内部调用。
void init();
int launchConsole();
int launch(const char * a0, u32 a1);
int launchArgs(const char * a0, u32 a1, const char * a2);
int launchStrict(const char * a0, const char * a1);
int workspaceFrontend(u32 a0);
int desktopRun(u32 a0, u32 a1, const DesktopRun* a2);
void completionRelease(int a0);
void streamRelease(int a0);
void pipeWake(const Object* a0);
int runStart(Handle * a0, const RunSpec * a1);
int runStartDirectory(Handle * a0, const RunSpec * a1, u32 a2, u32 a3);
int runStartBound(Handle* owner, const RunSpec* spec, u32 directory, u32 rights,
                  const u32* streams, const Process* parent = nullptr);
int runResult(Handle * a0, u32 a1, RunResult * a2);
int runRead(Handle * a0, u32 a1, u32 a2, u32 a3, void * a4, u32 a5);
int cancelOwned(Handle * a0, u32 a1);
Process* terminalTarget(Handle* owner, u32 handle);
Handle* interactiveHandles(u32 a0);
int terminalCancel(u32 a0);
int interactiveResult(Handle* a0, u32 a1, ProcessCompletion* a2);
void runLimits(RunLimits * a0);
int list(ProcessInfo * a0, u32 a1);
int alive(u32 a0);
int kill(u32 a0, i32 a1);
int interrupt(Frame * a0);
UserPageStatus resolveUserPage(Process& process, u32 page, bool write, bool populate = true);
void tests();
}
#endif
