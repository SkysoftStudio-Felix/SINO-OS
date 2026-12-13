#ifndef SINO_VFS_OPEN_FILE_H
#define SINO_VFS_OPEN_FILE_H
#include "request.h"
#include "../mm/maintenance.h"

namespace vfs {
namespace detail { struct OpenFileAccess; }
enum class OpenPhase : u32 { Reserved, Live, Closing };
struct CleanupProgress {
  Status status;
  bool done;
  // Only for yielding without progress: next indivisible work does not fit.
  // Must be nonzero, <= Turn-1, and greater than the remaining allowance.
  u32 needed = 0;
};
struct OpenCleanup {
  void* context = nullptr;
  // All state is owned kernel storage reserved BEFORE visible creation. Step
  // charges actual work to this budget and advances the caller-owned cursor.
  CleanupProgress (*step)(void*, u32& cursor, mm::MaintenanceBudget&) = nullptr;
  // Fixed-size, allocation-free final disposal, no device access.
  void (*finish)(void*) = nullptr;
  // First error only: transfer the remainder to a PREALLOCATED backend repair
  // record, no allocation/device access. That record already owns independent
  // node/mount pins needed after this open's references are returned.
  void (*failed)(void*, Status) = nullptr;
};
struct CloseNotice {
  void* context = nullptr;
  void (*notify)(void*) = nullptr; // No allocation/block/device access; at most once.
};
// This is the payload of the existing Object, never a second Object pool/refcount.
// Only the owning Object/cleanup job can close/release it. Borrowed bindings must
// be protected by that Object's reference and cannot survive its last close.
class OpenFile {
  OpenFile() = default;
  BindingKind kind_;
  OpenPhase phase_;
  u32 maximum_;
  u64 observed_change_;
  NodeRef file_;
  DirectoryAuthority directory_;
  Stage stage_;
  OpenCleanup cleanup_;
  CloseNotice notice_;
  Status error_;
  u32 release_phase_, reference_cursor_;
  friend struct detail::OpenFileAccess;
public:
  OpenFile(const OpenFile&) = delete;
  OpenFile& operator=(const OpenFile&) = delete;
  OpenPhase phase() const { return phase_; }
  u64 observed_change() const { return observed_change_; }
};
// Success consumes owned_cleanup; failure leaves it with its caller. The output
// must be null. This allocation and all backend cleanup storage precede effects.
Status allocate_open_file(BindingKind, u32 maximum, OpenCleanup& owned_cleanup, CloseNotice, OpenFile*&);
Status open_file_reservation(OpenFile&, u32 reserved_handle, ReservedOpen& empty_output);
// Cannot fail for a ready, uncancelled reservation. False rejects late publish
// after logical close or a broken adapter supplying uninitialized contents.
bool publish_open_file(OpenFile&);
Status open_file_binding(OpenFile&, u32 current_handle_rights, void* object_lease, RequestBinding& empty_output);
Status observe_open_file(OpenFile&, u32 current_handle_rights, const NodeRef*& borrowed_node, u64& change);
void close_open_file(OpenFile*);
// Same close/step boundary as filesys_close / filesys_release_step. No private
// scheduler. Clears the owning pointer on completion; null is an idempotent no-op.
// error is copied before disposal and remains available after completion.
bool release_open_file_step(OpenFile*& owned, u32& cursor, mm::MaintenanceBudget&, Status& error);
}
#endif
