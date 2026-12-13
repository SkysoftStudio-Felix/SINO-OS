#ifndef SINO_VFS_REQUEST_H
#define SINO_VFS_REQUEST_H
#include "authority.h"

namespace vfs {
// Internal decoded operations, not syscall numbers or a wire layout.
enum class RequestKind : u32 { Open, Read, Write, Stat, DirectoryRead, Remove, Rename, Stage, Publish, Commit };
enum class RequestFlag : u32 { Create = 1, Exclusive = 2, Truncate = 4, Directory = 8, Append = 16, Absent = 32 };
enum class UserAccess : u32 { Read, Write, ReadWrite };
enum class BindingKind : u32 { Directory, File, Stage };
enum class RetryPoint : u32 { None, UserPreparation };
struct UserRegion { u32 address = 0, bytes = 0; };
struct RequestInput {
  RequestKind kind;
  u32 handle;
  UserRegion header;
  u32 arguments[3]; // Register-only inputs; codec interprets these, never user memory.
};
struct RequestSpec {
  u32 source_handle = 0; // Rename's primary handle is carried in its copied header.
  u32 second_handle = 0, observed_handle = 0;
  u32 path = 0, second_path = 0, rights = 0, flags = 0;
  UserRegion data, output;
  u64 offset = 0, expected_change = 0, cursor = 0;
};
struct DirectoryProgress { u64 cursor = 0; u32 used = 0, count = 0; bool done = false; };
struct RequestOutcome {
  Status status = Status::Invalid;
  RetryPoint retry = RetryPoint::None;
  bool execution_started = false;
  u32 opened_handle = 0, bytes = 0;
  BindingKind binding_kind = BindingKind::File;
  NodeStat metadata{};
  DirectoryProgress directory;
  StageInfo publication{};
};
// A successful acquire validates the actual handle identity and pins its Object.
// No allocation, backend access or user preparation; drop cannot block/allocate.
struct RequestBinding {
  BindingKind kind = BindingKind::File;
  u32 rights = 0;
  const DirectoryAuthority* directory = nullptr;
  const NodeRef* file = nullptr;
  Stage* staging = nullptr;
  void* lease = nullptr;
};
// Storage belongs to the existing Object/Handle adapter, not another VFS pool.
// reserve supplies empty typed storage and an unpublished positive handle.
// publish consumes the reservation without failure, allocation or user access.
struct ReservedOpen {
  void* token = nullptr;
  u32 handle = 0;
  NodeRef* file = nullptr;
  DirectoryAuthority* directory = nullptr;
  Stage* staging = nullptr;
};
constexpr u32 RequestHeaderMax = 128;
struct RequestAdapter {
  void* context;
  // All preparation precedes any lease/reservation/backend state. Success maps
  // the whole span for this synchronous execution; failure holds no resources.
  Status (*prepare)(void*, UserRegion, UserAccess, void*& mapped);
  // Copy through the first NUL, preparing only encountered user bytes/pages.
  // NoMemory here/prepare alone admits whole-call replay, after unwinding.
  Status (*copy_path)(void*, u32 address, char* output, u32 capacity, u32& length);
  // Pure codec over the copied header (or registers); checks size/version and
  // output capacity. encode cannot fail or re-access user addresses.
  Status (*decode)(void*, const RequestInput&, const void* copied_header, RequestSpec&);
  void (*encode)(void*, RequestKind, const RequestOutcome&, void* prepared_output, u32 bytes);
  Status (*acquire)(void*, u32 handle, RequestBinding&);
  void (*drop)(void*, RequestBinding&);
  Status (*reserve)(void*, BindingKind, u32 rights, ReservedOpen&);
  void (*cancel)(void*, ReservedOpen&);
  void (*publish)(void*, ReservedOpen&);
};
// Every return destroys the per-call PreparedRequest. Retry is an instruction
// to unwind and invoke afresh, not an internal loop or a saved user pointer.
RequestOutcome execute_request(const RequestInput&, const RequestAdapter&);
}
#endif
