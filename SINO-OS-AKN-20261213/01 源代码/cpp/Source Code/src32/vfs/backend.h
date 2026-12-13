#ifndef SINO_VFS_BACKEND_H
#define SINO_VFS_BACKEND_H
#include "vfs.h"

// Backend implementers only. Loaders and the object/ABI layer use vfs.h.
namespace vfs {
struct BackendStat {
  NodeKind kind;
  u64 size;
  u32 uid, gid, mode, links;
  u64 access_time, modify_time, change_time;
  u64 allocated_bytes; // Actual backend allocation, independent of logical size.
};
struct BackendEntry {
  u64 object_key, next_cookie;
  NodeKind kind;
  u32 name_length;
  char name[NameMax];
};
enum class DirectoryStep : u32 { Entry, Skip, End, Yield };
constexpr u32 DirectoryScanLimit = 4096;
struct DirectoryScanBudget {
  u32 remaining = DirectoryScanLimit;
  bool take(u32 units = 1) {
    if (!units || units > remaining) { return false; }
    remaining -= units; return true;
  }
};
// Errors and effects are independent. In particular an I/O error after a
// visible mutation must not pretend the old RAM state was restored.
struct MutationResult { Status status; bool changed; };
// changed also covers effects before an error with zero delivered bytes (for
// example a partially completed metadata update). It is not inferred from EOF.
struct WriteResult { Status status; u32 bytes; bool changed; };
struct CommitResult { Status status; u64 sequence; };
// Success transfers one backend pin, equivalent to load(), without another
// allocation/read. Failure transfers no pin. A fresh key cannot alias a live
// inode, and forget() must already have storage for any deferred cleanup.
struct CreatedNode { u64 key; BackendStat stat; };
struct BackendOps {
  // Keys are volume-local, nonzero, and never names or memory addresses.
  Status (*root)(void*, u64& key);
  // load runs once per live node, may allocate/read, and rolls back on failure.
  // A successful load pins the backing inode/key even after its last unlink.
  Status (*load)(void*, u64 key, BackendStat&);
  // Paired with load. MUST NOT allocate, block, or access a device. If disk
  // cleanup is needed, load/mutation must already supply an intrusive task.
  void (*forget)(void*, u64 key);
  Status (*stat)(void*, u64 key, BackendStat&);
  // lookup returns a borrowed key; VFS acquires/shares the live node.
  Status (*lookup)(void*, u64 parent, Name, u64& key);
  // Each examined record/hole/block consumes scan units. Entry/Skip must return
  // a strictly forward next_cookie; Skip carries only that safe continuation.
  // End is EOF. Yield is a spent scan budget with next_cookie == input cookie:
  // the already encoded prefix is safe, but this unfinished step emits nothing.
  // Mutation recovery is backend-local; unsafe recovery is Again.
  Status (*iterate)(void*, u64 directory, u64 cookie, BackendEntry&, DirectoryStep&, DirectoryScanBudget&);
  IoResult (*read_at)(void*, u64 key, u64 offset, void*, u32 bytes);

  // Provisional backend shapes, not a wire ABI. All names have resolved parents.
  // Caller reserves output objects and change tickets before any side effect.
  // create is exclusive; rename never overwrites. remove's kind is explicit.
  MutationResult (*create)(void*, u64 parent, Name, NodeKind, CreatedNode&);
  MutationResult (*remove)(void*, u64 parent, Name, NodeKind);
  MutationResult (*rename)(void*, u64 source_parent, Name, u64 target_parent, Name);
  WriteResult (*write_at)(void*, u64 key, u64 offset, const void*, u32 bytes);
  MutationResult (*truncate)(void*, u64 key, u64 length);
  // observed_key=0 means absent. Check unsupported extended metadata through
  // this key before creating an empty unlinked inode with the supplied attrs.
  Status (*stage)(void*, u64 parent, u64 observed_key, const BackendStat& attrs, CreatedNode&);
  // VFS rechecks the observation immediately before this synchronous call.
  // Replace the name with the staged inode; retain old inodes for links/readers.
  // changed=true means the staged inode IS now bound to the name, even if a
  // subsequent I/O error is reported. It never means an indeterminate binding.
  MutationResult (*publish)(void*, u64 parent, Name, u64 private_key);
  // Publication is namespace visibility. Commit separately confirms durability
  // of the requested key/change and must never silently succeed if unsupported.
  // Success supplies the backend's nonzero durable confirmation sequence.
  CommitResult (*commit)(void*, u64 key, u64 change);
  // Actual directory parent in this volume, not VFS mount traversal. Directory
  // hard links are unsupported. Never reparse a full path to obtain this key.
  Status (*parent)(void*, u64 directory, u64& parent_key);
};
constexpr u32 MountCapacity = 16;
// Operations/context must outlive registration; a mount owns the registry ref.
// No dynamic unmount syscall. unregister_backend is for unattached boot rollback
// and isolated backend tests, and rejects every other live reference.
Status register_backend(const BackendOps&, void* context, bool readonly, MountRef&);
Status unregister_backend(MountRef&);
Status attach_root(const MountRef&);
Status attach_mount(const MountRef&, const PathRef& covered_directory);
// Boot rollback only: no live paths, nodes or child mounts may remain.
Status detach_mount(const MountRef&);
}
#endif
