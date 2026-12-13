#ifndef SINO_SDK_H
#define SINO_SDK_H
#include "../src32/api.h"
#include "directory_v2.h"
#include "file_v2.h"
#ifdef __cplusplus
extern "C" {
#endif
void *memcpy(void *, const void *, u32);
void *memset(void *, int, u32);
u32 strlen(const char *);
int streq(const char *, const char *);
void number(u32, char *);
void *malloc(u32 bytes);
void free(void *pointer);
void *calloc(u32 count, u32 bytes);
void *realloc(void *pointer, u32 bytes);
u32 malloc_size(const void *pointer);
static inline u32 api_raw(u32 n, u32 a, u32 b, u32 c) {
  __asm__ volatile("int $0x80"
                   : "+a"(n)
                   : "b"(a), "c"(b), "d"(c)
                   : "memory", "cc");
  return n;
}
static inline int api(u32 n, u32 a, u32 b, u32 c) {
  return (int)api_raw(n, a, b, c);
}
/* Console device access belongs exclusively to the kernel-started conhost. */
static inline int ConsoleReadKey(void) { return api(SYS_CONSOLE, 0, 0, 0); }
static inline int ConsolePresent(const ConsoleFrame* frame) {
  return api(SYS_CONSOLE, 1, (u32)frame, sizeof(*frame));
}
static inline int ConsoleWait(const ConsoleWaitRequest* request) {
  return api(SYS_CONSOLE, (u32)ConsoleOp::Wait, (u32)request, sizeof(*request));
}
static inline int api_wait(u32 call, int handle, const void* buffer, u32 selector, u32 timeout) {
  __asm__ volatile("int $0x80" : "+a"(call)
                   : "b"(handle), "c"(buffer), "d"(selector), "S"(timeout)
                   : "memory", "cc");
  return (int)call;
}
static inline void Exit(int n) {
  api(SYS_EXIT, (u32)n, 0, 0);
  for (;;) {
  }
}
static inline void Yield(u32 ticks) {
  api(SYS_YIELD, ticks, 0, 0);
}
/* Query output is unchanged on failure; older kernels return S_INVALID. */
static inline int QuerySystemInfo(SystemInfo *out) {
  return api(SYS_SYSTEM_INFO, (u32)out, sizeof(*out), 0);
}
static inline int QueryStartInfo(StartInfo *out) {
  return api(SYS_START_INFO, (u32)out, sizeof(*out), 0);
}
static inline int QueryReclaimPriority(i32* out) {
  return api(SYS_RECLAIM_PRIORITY, (u32)ReclaimPriorityOp::Query, (u32)out, 0);
}
static inline int SetReclaimPriority(i32 priority) {
  return api(SYS_RECLAIM_PRIORITY, (u32)ReclaimPriorityOp::Set, (u32)priority, 0);
}
static inline int ProcessGroup(void) { return api(SYS_PROCESS_GROUP, 0, 0, 0); }
static inline int AnonSetPurgeable(void* base, bool enabled) {
  return api(SYS_ANON_PURGEABLE, (u32)base, (u32)(enabled ? AnonPurgeableOp::Mark : AnonPurgeableOp::Clear), 0);
}
static inline int AnonQuery(const void* base) {
  return api(SYS_ANON_PURGEABLE, (u32)base, (u32)AnonPurgeableOp::Query, 0);
}
static inline int AnonLock(void* base) { return api(SYS_ANON_LOCK, (u32)base, 0, 0); }
static inline int AnonUnlock(void* base) { return api(SYS_ANON_UNLOCK, (u32)base, 0, 0); }
/* Map returns a raw EAX value. Decode it before using it as an address. */
static inline u32 AnonMap(u32 bytes) {
  return api_raw(SYS_ANON_MAP, bytes, 0, 0);
}
static constexpr int AnonMapStatus(u32 result) {
  /* Only the complement of a reserved error is converted to a signed value. */
  return result >= ANON_MAP_ERROR_BASE ? -1 - (int)(~result) : S_OK;
}
static inline int AnonUnmap(void *base) {
  return api(SYS_ANON_UNMAP, (u32)base, 0, 0);
}
static inline int AnonUnmapRange(void *base, u32 bytes) {
  return api(SYS_ANON_UNMAP_RANGE, (u32)base, bytes, 0);
}
/* The child is strict; this call returns an owned observation/cancel handle. */
static inline int SpawnTracked(const char *path, const char *args) {
  return api(SYS_SPAWN_TRACKED, (u32)path, (u32)args, 0);
}
static inline int GetProcessResult(int handle, ProcessCompletion *out) {
  return api(SYS_PROCESS_RESULT, (u32)handle, (u32)out, sizeof(*out));
}
/* Explicit blocking calls use zero for an indefinite wait. */
static inline int WaitProcess(int handle, ProcessCompletion* out, u32 timeout) {
  return api_wait(SYS_PROCESS_RESULT, handle, out, RESULT_BLOCK_FLAG, timeout);
}
static inline int CancelProcess(int handle) {
  return api(SYS_PROCESS_CANCEL, (u32)handle, 0, 0);
}
static inline int StartRun(const RunSpec *spec) {
  return api(SYS_RUN_START, (u32)spec, sizeof(*spec), 0);
}
static inline int StartRunWithDirectory(const RunSpecV2 *spec) {
  return api(SYS_RUN_START, (u32)spec, sizeof(*spec), 0);
}
static inline int StartRunWithStreams(const RunSpecV3 *spec) {
  return api(SYS_RUN_START, (u32)spec, sizeof(*spec), 0);
}
static inline int PipeCreate(u32 capacity, PipePair *out) {
  return api(SYS_PIPE_CREATE, capacity, (u32)out, sizeof(*out));
}
static inline int StreamReady(int handle) {
  return api(SYS_STREAM_READY, (u32)handle, 0, 0);
}
static inline int QueryPipeLimits(PipeLimits *out) {
  return api(SYS_PIPE_LIMITS, (u32)out, sizeof(*out), 0);
}
static inline int TerminalCall(u32 op,int handle,void* buffer,u32 bytes,u32 value,u32 extra) {
  TerminalRequest r={op,(u32)handle,(u32)buffer,bytes,value,extra};
  return api(SYS_TERMINAL,(u32)&r,sizeof(r),0);
}
static inline int TerminalEditSend(int t, const TerminalEdit* edit) {
  return TerminalCall(TERM_EDIT, t, (void*)edit, sizeof(*edit), 0, TERM_EDIT_BLOCK);
}
static inline int TerminalEditWait(int t) {
  return TerminalCall(TERM_EDIT_STATUS, t, 0, 0, 0, TERM_EDIT_BLOCK);
}
static inline int TerminalCreate(u32 w,u32 h){return TerminalCall(TERM_CREATE,0,0,0,w,h);}
static inline int TerminalCurrent(void){return TerminalCall(TERM_CURRENT,0,0,0,0,0);}
static inline int TerminalForeground(int t,int task){return TerminalCall(TERM_FOREGROUND,t,0,0,(u32)task,0);}
static inline int TerminalGetInfo(int t,TerminalInfo* out){return TerminalCall(TERM_INFO,t,out,sizeof(*out),0,0);}
static inline int TerminalMode(int t,u32 flags){return TerminalCall(TERM_MODE,t,0,0,flags,0);}
static inline int TerminalRead(int t,void* b,u32 n){return TerminalCall(TERM_READ,t,b,n,0,0);}
static inline int TerminalReadBlocking(int t, void* out, u32 bytes, u32 timeout) {
  return TerminalCall(TERM_READ, t, out, bytes, TERM_READ_BLOCK, timeout);
}
static inline int TerminalWaitInput(int t, u32 timeout) {
  return TerminalCall(TERM_WAIT_INPUT, t, 0, 0, 0, timeout);
}
static inline int TerminalWrite(int t,const void* b,u32 n){return TerminalCall(TERM_WRITE,t,(void*)b,n,0,0);}
static inline int TerminalDrain(int t,void* b,u32 n){return TerminalCall(TERM_DRAIN,t,b,n,0,0);}
static inline int TerminalNextEvent(int t,TerminalEvent* e){return TerminalCall(TERM_EVENT,t,e,sizeof(*e),0,0);}
static inline int TerminalFeed(int t,u32 type,const void* b,u32 n,u32 value){return TerminalCall(TERM_FEED,t,(void*)b,n,type,value);}
/* Compatibility launchers acquire grants; strict children use only handed-in
   directory handles. Close/Dup retain their existing ownership rules. */
static inline int GrantDirectory(const char *path, u32 rights) {
  return api(SYS_DIR_GRANT, (u32)path, rights, 0);
}
static inline int WorkspaceDirectory(void){return api(SYS_WORKSPACE,0,0,0);}
static inline int DirectoryCommit(int directory,CommitInfo *out){return api(SYS_DIRECTORY_COMMIT,directory,(u32)out,sizeof(*out));}
static inline int StartDirectory(void) {
  return api(SYS_START_DIRECTORY, 0, 0, 0);
}
static inline int StartBootDirectory(void) {
  return api(SYS_START_DIRECTORY, 1, 0, 0);
}
static inline int OpenAt(int directory, const char *path, u32 rights, u32 flags) {
  OpenRequest request = {(u32)path, rights, flags};
  return api(SYS_OPEN_AT, (u32)directory, (u32)&request, sizeof(request));
}
static inline int FileReadAt(int file, u32 offset, void *buffer, u32 bytes) {
  FileIo io = {offset, (u32)buffer, bytes};
  return api(SYS_FILE_READ_AT, (u32)file, (u32)&io, sizeof(io));
}
static inline int FileWriteAt(int file, u32 offset, const void *data, u32 bytes) {
  FileIo io = {offset, (u32)data, bytes};
  return api(SYS_FILE_WRITE_AT, (u32)file, (u32)&io, sizeof(io));
}
static inline int FileGetStat(int file, FileStat *out) {
  return api(SYS_FILE_STAT, (u32)file, (u32)out, sizeof(*out));
}
static inline int DirectoryRead(int directory, DirPage *page) {
  return api(SYS_DIR_READ, (u32)directory, (u32)page, sizeof(*page));
}
static inline int RemoveAt(int directory, const char *path, int is_directory) {
  return api(SYS_REMOVE_AT, (u32)directory, (u32)path, (u32)is_directory);
}
static inline int RenameAt(int source_dir, const char *source, int target_dir, const char *target) {
  RenameSpec spec = {(u32)source_dir, (u32)source, (u32)target_dir, (u32)target};
  return api(SYS_RENAME_AT, (u32)&spec, sizeof(spec), 0);
}
static inline int FileStage(int directory, const char *path, u32 expected_revision) {
  StageSpec spec = {(u32)path, expected_revision};
  return api(SYS_FILE_STAGE, (u32)directory, (u32)&spec, sizeof(spec));
}
/* Once the stage handle is valid, result is filled even on publish/commit
   failure. Always inspect published/durable as well as the return code. */
static inline int FilePublish(int stage, CommitInfo *result) {
  return api(SYS_FILE_PUBLISH, (u32)stage, (u32)result, sizeof(*result));
}
static inline int FileCommit(int stage, CommitInfo *result) {
  return api(SYS_FILE_COMMIT, (u32)stage, (u32)result, sizeof(*result));
}
static inline int QueryCliInfo(CliInfo *out) {
  return api(SYS_CLI_INFO, (u32)out, sizeof(*out), 0);
}
static inline int StreamRead(int handle, void *out, u32 capacity) {
  if (capacity & STREAM_BLOCK_FLAG) return S_INVALID;
  return api(SYS_STREAM_READ, (u32)handle, (u32)out, capacity);
}
static inline int StreamWrite(int handle, const void *data, u32 bytes) {
  if (bytes & STREAM_BLOCK_FLAG) return S_INVALID;
  return api(SYS_STREAM_WRITE, (u32)handle, (u32)data, bytes);
}
/* The flagged stream ABI accepts pipe endpoints and terminal clients. */
static inline int StreamReadBlocking(int handle, void* out, u32 bytes, u32 timeout) {
  if (bytes > RUN_IO_MAX) return S_INVALID;
  return api_wait(SYS_STREAM_READ, handle, out, STREAM_BLOCK_FLAG | bytes, timeout);
}
static inline int StreamWriteBlocking(int handle, const void* data, u32 bytes, u32 timeout) {
  if (bytes > RUN_IO_MAX) return S_INVALID;
  return api_wait(SYS_STREAM_WRITE, handle, data, STREAM_BLOCK_FLAG | bytes, timeout);
}
static inline int GetRunResult(int handle, RunResult *out) {
  return api(SYS_RUN_RESULT, (u32)handle, (u32)out, sizeof(*out));
}
static inline int WaitRun(int handle, RunResult* out, u32 timeout) {
  return api_wait(SYS_RUN_RESULT, handle, out, RESULT_BLOCK_FLAG, timeout);
}
static inline int ReadRunOutput(int handle, const RunRead *request) {
  return api(SYS_RUN_READ, (u32)handle, (u32)request, sizeof(*request));
}
static inline int QueryRunLimits(RunLimits *out) {
  return api(SYS_RUN_LIMITS, (u32)out, sizeof(*out), 0);
}
/* The caller owns info/argv storage; pointers remain valid while info does. */
static inline int CliArguments(CliInfo *info, char **argv, u32 capacity) {
  if (!info || !argv) return S_INVALID;
  int result = QueryCliInfo(info);
  if (result < 0) return result;
  if (info->size != sizeof(*info) || info->version != 1 || info->argc > RUN_ARGC ||
      info->argv_bytes > RUN_ARGS) return S_INVALID;
  if (capacity <= info->argc) return S_LIMIT;
  for (u32 i = 0; i < info->argc; i++) {
    if (info->offsets[i] >= info->argv_bytes) return S_INVALID;
    argv[i] = info->bytes + info->offsets[i];
  }
  argv[info->argc] = 0;
  return (int)info->argc;
}
static inline int CliWriteAll(int handle, const void *data, u32 bytes) {
  if (!bytes) return StreamWrite(handle, data, 0);
  const u8 *p = (const u8*)data; u32 written = 0;
  while (written < bytes) {
    int count = StreamWrite(handle, p + written, bytes - written);
    if (count <= 0) return count ? count : S_IO;
    written += (u32)count;
  }
  return (int)written;
}
static inline int Read(const char *p, void *b, u32 n) {
  return api(SYS_READ, (u32)p, (u32)b, n);
}
static inline int Write(const char *p, const void *b, u32 n) {
  return api(SYS_WRITE, (u32)p, (u32)b, n);
}
static inline int Mkdir(const char *p) {
  return api(SYS_MKDIR, (u32)p, 0, 0);
}
static inline int Remove(const char *p, int dir) {
  return api(SYS_REMOVE, (u32)p, (u32)dir, 0);
}
static inline int List(const char *p, FileInfo *b, u32 n) {
  return api(SYS_LIST, (u32)p, (u32)b, n);
}
static inline int Spawn(const char *p) {
  return api(SYS_SPAWN, (u32)p, 0, 0);
}
static inline int SpawnArgs(const char *p, const char *args) {
  return api(SYS_SPAWN, (u32)p, (u32)args, 0);
}
static inline const char *Executable(void) {
  return (const char *)(USER_ARGUMENTS + 256);
}
static inline const char *Arguments(void) {
  return (const char *)USER_ARGUMENTS;
}
/* A failed snapshot leaves the previous committed bank intact. Retry transient
   device completion failures, never acknowledge until SYS_SYNC confirms. */
static inline int Sync(void) {
  int r = S_IO;
  for (int i = 0; i < 3; i++) {
    r = api(SYS_SYNC, 0, 0, 0);
    if (r != S_IO)
      return r;
    if (i < 2)
      Yield(1);
  }
  return r;
}
static inline int Calendar(CalendarTime *value) {
  return api(SYS_CALENDAR, (u32)value, sizeof(*value), 0);
}
static inline int Time(TimeOfDay *value) {
  return api(SYS_TIME, (u32)value, sizeof(*value), 0);
}
static inline int UiLanguage(void) {
  return api(SYS_UI_LANGUAGE, 0, 0, 0);
}
static inline int Close(int h) {
  return api(SYS_CLOSE, (u32)h, 0, 0);
}
static inline int OpenPath(const char *p) { return api(SYS_OPEN_PATH,(u32)p,0,0); }
void copy(char *, const char *);
void Log(const char *);
__attribute__((cdecl,noreturn)) void sino_thread_start(int (*entry)(void*), void* argument);
#ifdef __cplusplus
}
namespace sino {
namespace file_v2 {
struct NativeTransport {
  u32 address(const void* pointer, u32) { return (u32)pointer; }
  int call(u32 syscall, u32 a, u32 b, u32 c) { return api(syscall, a, b, c); }
};
}
static inline int mprotect(void* base, u32 bytes, MemoryProtection protection) {
  return api(SYS_MPROTECT, (u32)base, bytes, (u32)protection);
}
}

static inline int OpenAtV2(int directory, const char* path, u32 rights, u32 flags = 0) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).open(directory, path, rights, flags);
}
static inline int FileReadAtV2(int file, u64 offset, void* buffer, u32 bytes) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).read(file, offset, buffer, bytes);
}
static inline int FileWriteAtV2(int file, u64 offset, const void* buffer, u32 bytes, u32 flags = 0) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).write(file, offset, buffer, bytes, flags);
}
static inline int FileAppendV2(int file, const void* buffer, u32 bytes) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).append(file, buffer, bytes);
}
static inline int FileGetStatV2(int file, FileStatV2* output) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).stat(file, output);
}
static inline int DirectoryReadV2(int directory, DirPageV2* page) {
  if (!page) { return S_INVALID; }
  sino::file_v2::NativeTransport transport;
  return sino::file_v2::Client(transport).directory(directory, *page, (void*)page->buffer, page->capacity);
}
static inline int FileStageV2(int directory, const char* path, int expected_file, u64 expected_change, u32 flags = 0) {
  sino::file_v2::NativeTransport transport;
  return sino::file_v2::Client(transport).stage(directory, path, expected_file, expected_change, flags);
}
static inline int FilePublishV2(int stage, CommitInfoV2* output) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).publish(stage, output);
}
static inline int FileCommitV2(int stage, CommitInfoV2* output) {
  sino::file_v2::NativeTransport transport; return sino::file_v2::Client(transport).commit(stage, output);
}

namespace sino::event {
inline int create() { return api(SYS_EVENT_CREATE, 0, 0, 0); }
inline int set(int handle, bool signaled) {
  return api(SYS_EVENT_SET, (u32)handle, signaled ? 1u : 0u, 0);
}
// 保持旧查询语义；未置位为 S_AGAIN，不挂起线程。
inline int query(int handle) { return api(SYS_EVENT_WAIT, (u32)handle, 0, 0); }
// 手动复位事件；零为无限等待，有限等待最多 STREAM_WAIT_MAX 个 tick。
inline int wait(int handle, u32 timeout = 0) {
  return api(SYS_EVENT_WAIT_BLOCK, (u32)handle, timeout, 0);
}
inline bool available() {
  SystemInfo info;
  return QuerySystemInfo(&info) == S_OK && (info.features & FEATURE_EVENT_WAIT) != 0;
}
}
namespace sino::thread {
using Entry = int (*)(void*);
inline bool available() {
  SystemInfo info;
  return QuerySystemInfo(&info) == S_OK && (info.features & FEATURE_THREAD_JOIN) != 0;
}
inline int create(Entry entry, void* argument = nullptr,
                  ThreadCreateFlags flags = ThreadCreateFlags::Joinable) {
  ThreadCreateSpec spec{sizeof(spec), 1, (u32)entry, (u32)argument,
                        (u32)sino_thread_start, (u32)flags};
  return api(SYS_THREAD_CREATE, (u32)&spec, sizeof(spec), 0);
}
inline int query(int tid, ThreadResult* out) {
  return api(SYS_THREAD_JOIN, (u32)tid, (u32)out, sizeof(*out));
}
inline int join(int tid, ThreadResult* out, u32 timeout = 0) {
  return api_wait(SYS_THREAD_JOIN, tid, out, THREAD_JOIN_BLOCK_FLAG, timeout);
}
inline int detach(int tid) { return api(SYS_THREAD_DETACH, (u32)tid, 0, 0); }
[[noreturn]] inline void exit(int code) {
  api(SYS_THREAD_EXIT_CODE, (u32)code, 0, 0);
  Exit(S_INVALID); // 错误内核若意外返回，终止进程，禁止返回伪栈帧。
  for (;;) {}
}
}
#endif
#endif
