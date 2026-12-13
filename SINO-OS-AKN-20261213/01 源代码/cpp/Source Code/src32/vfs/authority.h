#ifndef SINO_VFS_AUTHORITY_H
#define SINO_VFS_AUTHORITY_H
#include "vfs.h"

namespace vfs {
namespace detail { struct AuthorityAccess; struct OpenFileAccess; }
// The directory Object owns this value. Paths and maximum rights are immutable
// until logical close. No ancestor chain or separate Object pool is introduced.
class DirectoryAuthority {
  PathRef directory_;
  u32 maximum_ = 0;
  friend struct detail::AuthorityAccess;
  friend struct detail::OpenFileAccess;
};
// A synchronous borrowed view: the adapter must first validate the real handle
// cookie/type/generation and keep its Object alive. Never save across replay.
class AuthorityContext {
  const DirectoryAuthority* object_ = nullptr;
  u32 rights_ = 0;
  friend struct detail::AuthorityAccess;
public:
  u32 rights() const { return rights_; }
  bool shares_directory(const AuthorityContext& other) const {
    return object_ && object_ == other.object_;
  }
};
// Masks are the existing api.h FS_* bits. Shape errors are Invalid; missing
// handle/delegation rights are BadHandle, preserving the current handle ABI.
Status directory_rights(u32 requested);
Status delegation_rights(u32 held, u32 requested);
// Kernel configuration only: location is a trusted resolved directory, not a
// user-supplied path/NodeRef. Rights ceilings are not ambient capabilities.
Status bind_directory_authority(const PathRef& location, u32 maximum, DirectoryAuthority&);
// Result preparation uses empty storage, then transfers an already owned path.
// Adoption validates invariants but does not allocate or retain after create.
bool directory_authority_empty(const DirectoryAuthority&);
Status adopt_directory_authority(PathRef& owned_location, u32 maximum, DirectoryAuthority&);
Status authority_node(const AuthorityContext&, Operation, const NodeRef*& borrowed);
Status grant_workspace_root(const PathRef& configured_root, u32 process_caps,
                            u32 requested, DirectoryAuthority&);
Status authority_context(const DirectoryAuthority&, u32 current_handle_rights, AuthorityContext&);
Status attenuate_authority(const AuthorityContext&, u32 requested, AuthorityContext&);
Status delegate_authority(const AuthorityContext&, u32 requested, AuthorityContext&);
Status authorize(const AuthorityContext&, Operation);
Status authorize_rename(const AuthorityContext& source, const AuthorityContext& destination);
Status file_authority(u32 held_file_rights, Operation);
Status authority_resolve(const AuthorityContext&, PathView, u32 requested, PathRef&);
Status authority_parent(const AuthorityContext&, PathView, Operation, ParentPath&);
Status open_directory_authority(const AuthorityContext&, PathView, u32 requested, DirectoryAuthority&);
void release(DirectoryAuthority&);

// Only the trusted bootstrap caller receives this object. Ordinary directory
// opens, duplication, CAP_HOME and metadata never create a SystemSource.
class SystemSource {
  DirectoryAuthority directory_;
  NodeRef console_;
  u64 console_change_ = 0;
  friend struct detail::AuthorityAccess;
};
enum class SystemProgram : u32 { Program, ConsoleHost };
Status configure_system_source(const PathRef& configured_directory, PathView console_program, SystemSource&);
Status resolve_system_program(const SystemSource&, PathView, SystemProgram, PathRef&);
void release(SystemSource&);
}
#endif
